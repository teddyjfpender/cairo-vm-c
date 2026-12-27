//! Safe scoped bindings for Cairo VM C ABI 1.
//!
//! A class borrows its engine. A worker borrows its class. A receipt or
//! witness holds the worker until its last use.
//!
//! ```compile_fail
//! use cairo_vm_c::{Class, Engine};
//! fn dangling() -> Class<'static> {
//!     let engine = Engine::new(false).unwrap();
//!     engine.compile(&[], &[], &[]).unwrap()
//! }
//! ```
//! ```compile_fail
//! use cairo_vm_c::{Class, Kind, Limits, Profile, Worker};
//! fn dangling(class: Class<'static>) -> Worker<'static> {
//!     class.worker(Kind::External, 1.into(), Profile::Leaf, Limits::default()).unwrap()
//! }
//! ```
//! ```compile_fail
//! use cairo_vm_c::{Worker, Request};
//! fn stale(worker: &mut Worker<'_>, req: Request<'_>) {
//!     let receipt = worker.execute(req).unwrap();
//!     worker.reset();
//!     println!("{:?}", receipt.writes);
//! }
//! ```
//! ```compile_fail
//! use cairo_vm_c::{Worker, Request};
//! fn stale(worker: &mut Worker<'_>, req: Request<'_>) {
//!     let witness = worker.witness().unwrap();
//!     let _ = worker.execute(req);
//!     println!("{:?}", witness.trace);
//! }
//! ```
#![deny(unsafe_op_in_unsafe_fn)]

use std::{ffi::c_void, fmt, mem::size_of, ptr, slice};
mod ffi;
mod types;
pub use types::*;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Error {
    /// CvmError from include/cvm.h. Zero is reserved for success.
    pub code: i32,
    /// Completed instructions before failure. Zero for setup errors.
    pub steps: usize,
}

impl Error {
    pub const LIMIT: Self = Self { code: 9, steps: 0 };
    const ABI: Self = Self { code: 8, steps: 0 };
}
impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "Cairo VM error {} after {} steps", self.code, self.steps)
    }
}
impl std::error::Error for Error {}

fn check(code: i32, steps: usize) -> Result<(), Error> {
    if code == 0 {
        Ok(())
    } else {
        Err(Error { code, steps })
    }
}

pub struct Engine(ffi::Handle);
pub struct Class<'e> {
    raw: ffi::Handle,
    _engine: &'e Engine,
}
pub struct Worker<'c> {
    raw: ffi::Handle,
    _class: &'c Class<'c>,
    limits: Limits,
}

// SAFETY: ABI 1 promises immutable engines and classes. Only the owning
// Drop methods free them. Each worker has its own mutable VM and cache.
unsafe impl Sync for Engine {}
unsafe impl Sync for Class<'_> {}

impl Engine {
    pub fn new(precompute_tables: bool) -> Result<Self, Error> {
        let mut raw = ptr::null_mut();
        // SAFETY: the ABI check precedes all layout-sensitive calls.
        unsafe {
            if ffi::cvm_abi_version() != 1 {
                return Err(Error::ABI);
            }
            check(
                ffi::cvm_engine_create(1, precompute_tables.into(), &mut raw),
                0,
            )?;
        }
        Ok(Self(raw))
    }

    /// Supply the original CASM words, without an extra RET or costs pointer.
    pub fn compile(
        &self,
        words: &[Felt],
        hints: &[Hint],
        entries: &[Entry],
    ) -> Result<Class<'_>, Error> {
        let mut raw = ptr::null_mut();
        // SAFETY: all lengths come from live slices. C copies each array
        // before returning and keeps only the engine pointer.
        unsafe {
            check(
                ffi::cvm_class_compile(
                    self.0,
                    words.as_ptr(),
                    words.len(),
                    hints.as_ptr(),
                    hints.len(),
                    entries.as_ptr(),
                    entries.len(),
                    &mut raw,
                ),
                0,
            )?;
        }
        Ok(Class { raw, _engine: self })
    }
}

impl Class<'_> {
    pub fn worker(
        &self,
        kind: Kind,
        selector: Felt,
        profile: Profile,
        limits: Limits,
    ) -> Result<Worker<'_>, Error> {
        let mut raw = ptr::null_mut();
        // SAFETY: the worker borrows this class. C copies the limits.
        unsafe {
            check(
                ffi::cvm_worker_create(self.raw, kind, &selector, profile, &limits, &mut raw),
                0,
            )?;
        }
        Ok(Worker {
            raw,
            _class: self,
            limits,
        })
    }
}

// SAFETY: creation functions transfer unique ownership to these handles.
// No handle is Clone and each live child holds a borrow of its parent.
impl Drop for Engine {
    fn drop(&mut self) {
        unsafe { ffi::cvm_engine_destroy(self.0) }
    }
}
impl Drop for Class<'_> {
    fn drop(&mut self) {
        unsafe { ffi::cvm_class_destroy(self.raw) }
    }
}
impl Drop for Worker<'_> {
    fn drop(&mut self) {
        unsafe { ffi::cvm_worker_destroy(self.raw) }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Outcome {
    Return,
    Panic,
}

/// A valid return or contract panic. Effects are provisional. Callers
/// decide if they should commit. On panic the journal is always empty.
#[must_use]
pub struct Receipt<'w> {
    pub outcome: Outcome,
    pub steps: usize,
    pub syscalls: usize,
    pub gas_left: u64,
    pub result: Span,
    pub writes: &'w [Slot],
    pub events: &'w [Event],
    worker: &'w Worker<'w>,
}

impl Receipt<'_> {
    /// Fetch a return or panic word with the C engine's bounds check.
    pub fn word(&self, index: usize) -> Result<Felt, Error> {
        let mut word = Felt::default();
        // SAFETY: the receipt prevents reuse of this worker.
        unsafe {
            check(ffi::cvm_result_word(self.worker.raw, index, &mut word), 0)?;
        }
        Ok(word)
    }

    pub fn witness(&self) -> Result<Witness<'_>, Error> {
        self.worker.witness()
    }
}

/// Memory can contain provisional effects from a failed call. Trace rows
/// are pre-step registers and are empty unless Limits::TRACE was set.
pub struct Witness<'w> {
    pub trace: &'w [Registers],
    pub segments: usize,
    pub steps: usize,
    pub final_regs: Registers,
    pub error: Option<Error>,
    pub panicked: bool,
    memory: *const c_void,
}

impl Witness<'_> {
    /// Returns None for a hole or an address outside assigned memory.
    pub fn read(&self, address: Address) -> Option<Value> {
        // SAFETY: the witness borrows the worker. C checks the address
        // and initializes only the active member of the value union.
        unsafe {
            let cell = ffi::cvm_read(self.memory, address);
            match cell.kind {
                1 => Some(Value::Felt(cell.data.felt)),
                2 => Some(Value::Pointer(cell.data.ptr)),
                _ => None,
            }
        }
    }
    pub fn segment_len(&self, segment: i64) -> usize {
        // SAFETY: the memory borrow remains valid for the witness lifetime.
        unsafe { ffi::cvm_size(self.memory, segment) }
    }
}

impl Worker<'_> {
    /// Invalidate the previous witness and clear cross-call cache entries.
    pub fn reset(&mut self) {
        // SAFETY: exclusive access precludes live receipts and witnesses.
        unsafe { ffi::cvm_worker_reset(self.raw) }
    }

    // SAFETY: the caller must pass a worker-owned array of n initialized
    // elements whose contents stay valid until the next mutable operation.
    unsafe fn view<T>(&self, p: *const T, n: usize, cap: usize) -> Result<&[T], Error> {
        if n == 0 {
            return Ok(&[]);
        }
        if n > cap || n > isize::MAX as usize / size_of::<T>() || p.is_null() || !p.is_aligned() {
            return Err(Error::ABI);
        }
        // SAFETY: C supplied the initialized array, checked as above.
        Ok(unsafe { slice::from_raw_parts(p, n) })
    }

    /// Request lengths are derived from slices. ABI 1 validates budgets,
    /// capacities, state ordering and points before running the frame.
    pub fn execute(&mut self, r: Request<'_>) -> Result<Receipt<'_>, Error> {
        let input = ffi::Request {
            caller: r.caller,
            contract: r.contract,
            gas: r.gas,
            steps: r.steps,
            args: r.args.as_ptr(),
            count: r.args.len(),
            state: r.state.as_ptr(),
            slots: r.state.len(),
            points: r.points.as_ptr().cast(),
            pairs: r.points.len(),
        };
        let mut out = ffi::Receipt::default();
        // SAFETY: all arrays live across the synchronous call. [Felt; 2]
        // is a contiguous pair. The engine detaches witnesses on return.
        let code = unsafe { ffi::cvm_execute_call(self.raw, &input, &mut out) };
        check(code, out.steps)?;
        let outcome = match out.panicked {
            0 => Outcome::Return,
            1 if out.written == 0 && out.emitted == 0 => Outcome::Panic,
            _ => return Err(Error::ABI),
        };
        // SAFETY: successful receipts expose the initialized journal until
        // execute, reset or destruction. The returned borrow prevents all three.
        let writes = unsafe { self.view(out.writes, out.written, self.limits.writes)? };
        let events = unsafe { self.view(out.events, out.emitted, self.limits.events)? };
        Ok(Receipt {
            outcome,
            steps: out.steps,
            syscalls: out.syscalls,
            gas_left: out.gas_left,
            result: out.result,
            writes,
            events,
            worker: self,
        })
    }

    /// Also available after an execution error with a completed prefix.
    pub fn witness(&self) -> Result<Witness<'_>, Error> {
        // No Rust user code or allocations run across the C callback.
        unsafe extern "C" fn save(ctx: *mut c_void, src: *const ffi::Witness) -> i32 {
            // SAFETY: synchronous callback with the stack slot supplied below.
            unsafe { ctx.cast::<ffi::Witness>().write(*src) }
            0
        }
        let mut out = ffi::Witness::default();
        // SAFETY: the callback copies metadata before returning. Trace and
        // memory remain owned by this worker until the next mutable operation.
        let code =
            unsafe { ffi::cvm_witness_export(self.raw, save, ptr::from_mut(&mut out).cast()) };
        check(code, 0)?;
        if out.memory.is_null() || out.steps > self.limits.steps || out.rows > out.steps {
            return Err(Error::ABI);
        }
        // SAFETY: only initialized pre-step rows are exposed by ABI 1.
        let trace = unsafe { self.view(out.trace, out.rows, self.limits.steps)? };
        Ok(Witness {
            trace,
            segments: out.segments,
            steps: out.steps,
            final_regs: out.final_regs,
            error: check(out.error, out.steps).err(),
            panicked: out.panicked != 0,
            memory: out.memory,
        })
    }
}

#[cfg(feature = "blockifier")]
#[path = "../../../blockifier/rust.rs"]
pub mod blockifier;
