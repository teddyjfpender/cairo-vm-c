//! In-process Cairo CPU and serial shadow execution for trusted SN_MAIN 0.14.4 batches.
//!
//! For chain replay supply an authenticated image prepared by `blood/stack/modern/chain.py`.
//! Each call starts from the image's parent. Only scratch storage is reused.
//! Compare the candidate against the authoritative engine before committing.
//! The caller owns admission, authentication, resource limits and persistence.
pub mod cpu;

use serde::Deserialize;
use std::{error, fmt};

extern "C" {
    fn cairo_blood_rt_thread_enter() -> i32;
    fn cairo_blood_rt_thread_leave();
    fn cairo_blood_rt_last_trap_code() -> i32;
    fn cairo_blood_chain_v1(
        image: *const u8,
        image_len: usize,
        entropy: *const u8,
        entropy_len: usize,
        fast: u32,
        dst: *mut u8,
        dst_len: usize,
    ) -> i64;
}

#[derive(Clone, Copy, Debug, Default)]
pub enum Mode {
    Reference,
    #[default]
    Fast,
}

#[derive(Debug)]
pub enum Error {
    Entropy(getrandom::Error),
    Runtime(i32),
    /// The positive fault code from Blood's Fault.code().
    Rejected(u64),
    /// Required bytes. No partial receipts were written.
    Capacity(usize),
    InvalidOutput(serde_json::Error),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Entropy(e) => write!(f, "could not obtain random seeds ({e})"),
            Self::Runtime(code) => write!(f, "Blood runtime error {code}"),
            Self::Rejected(code) => write!(f, "Blood rejected this batch with fault {code}"),
            Self::Capacity(n) => write!(f, "receipt buffer needs {n} bytes"),
            Self::InvalidOutput(e) => write!(f, "invalid Blood receipt ({e})"),
        }
    }
}
impl error::Error for Error {}

/// Addresses, selectors and felt values retain their canonical hex encoding.
#[derive(Debug, Deserialize, PartialEq, Eq)]
#[serde(deny_unknown_fields)]
pub struct Receipt {
    pub height: u64,
    pub hash: String,
    pub nonce: u64,
    pub fee: u64,
    pub l2: u64,
    pub data: u64,
    pub steps: u64,
    pub ec_op: u64,
    pub holes: u64,
    pub syscalls: u64,
    pub reverted: bool,
    pub events: Vec<(String, Vec<String>, Vec<String>)>,
    pub calls: Vec<(String, String, Vec<String>)>,
    pub writes: Vec<(String, String, String)>,
    pub deployed: Vec<(String, String)>,
    pub failure: Vec<(String, String, String, Vec<String>)>,
    /// Only the final transaction in each block carries the block's alias edits.
    pub aliases: Option<Vec<(String, String)>>,
}

fn invoke(call: impl FnOnce() -> i64) -> Result<usize, Error> {
    // SAFETY: Register, call, inspect the trap record and leave synchronously
    // on this thread. Only the two non-panicking FFI stubs call this helper.
    let (result, trap) = unsafe {
        let status = cairo_blood_rt_thread_enter();
        if status != 0 {
            return Err(Error::Runtime(status));
        }
        let result = call();
        let trap = cairo_blood_rt_last_trap_code();
        cairo_blood_rt_thread_leave();
        (result, trap)
    };
    if trap != 0 || result == 0 {
        return Err(Error::Runtime(trap));
    }
    if result < 0 {
        return Err(Error::Rejected(result.unsigned_abs()));
    }
    Ok(result as usize)
}

/// Execute without allocating the receipt buffer. Success returns the JSONL
/// prefix written to `dst`. Discard the buffer on any runtime trap.
pub fn replay_into<'a>(image: &[u8], mode: Mode, dst: &'a mut [u8]) -> Result<&'a [u8], Error> {
    let mut seeds = [0u8; 32 * 1024];
    getrandom::fill(&mut seeds).map_err(Error::Entropy)?;
    // SAFETY: The generated header takes byte slices with size_t lengths.
    // Rust keeps both immutable inputs and the disjoint, exclusive output
    // alive for the entire synchronous call. The library retains no pointers.
    let n = invoke(|| unsafe {
        cairo_blood_chain_v1(
            image.as_ptr(),
            image.len(),
            seeds.as_ptr(),
            seeds.len(),
            u32::from(matches!(mode, Mode::Fast)),
            dst.as_mut_ptr(),
            dst.len(),
        )
    })?;
    dst.get(..n).ok_or(Error::Capacity(n))
}

/// One reusable output buffer per worker. Grow once and retry a short
/// buffer against the original parent. Reject a second size mismatch.
#[derive(Default)]
pub struct Executor {
    mode: Mode,
    output: Vec<u8>,
}

impl Executor {
    pub fn new(mode: Mode) -> Self {
        Self {
            mode,
            output: Vec::new(),
        }
    }

    pub fn execute_jsonl(&mut self, image: &[u8]) -> Result<&[u8], Error> {
        if self.output.is_empty() {
            self.output.resize(2 * 1024 * 1024, 0);
        }
        match replay_into(image, self.mode, &mut self.output) {
            Err(Error::Capacity(n)) if n <= 128 * 1024 * 1024 => self.output.resize(n, 0),
            result => {
                let n = result?.len();
                return Ok(&self.output[..n]);
            }
        }
        replay_into(image, self.mode, &mut self.output)
    }

    /// Return blocks in height order and receipts in transaction order.
    pub fn execute(&mut self, image: &[u8]) -> Result<Vec<Vec<Receipt>>, Error> {
        serde_json::Deserializer::from_slice(self.execute_jsonl(image)?)
            .into_iter()
            .collect::<Result<_, _>>()
            .map_err(Error::InvalidOutput)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn no_partial_result_or_stale_status() {
        let mut dst = [0xa5; 64];
        for mode in [Mode::Fast, Mode::Reference] {
            for (image, code) in [
                (&b""[..], 4),
                (b"bad", 2),
                (b"0x534e5637\n", 4),
                (b"\xff", 2),
            ] {
                assert!(
                    matches!(replay_into(image, mode, &mut dst), Err(Error::Rejected(c)) if c == code)
                );
                assert_eq!(dst, [0xa5; 64]);
            }
        }
    }

    #[test]
    fn independent_callers() {
        let handles: Vec<_> = (0..4)
            .map(|_| std::thread::spawn(no_partial_result_or_stale_status))
            .collect();
        for handle in handles {
            handle.join().unwrap();
        }
    }
}
