use crate::raw;
use std::{ffi::CString, fmt, str::FromStr};

/// A number below Starknet's field prime, 2^251 + 17 * 2^192 + 1.
///
/// Every value of this type is below the prime, so nothing that you pass to the
/// library can be out of range.
#[derive(Clone, Copy, Default, PartialEq, Eq, Hash)]
#[repr(transparent)]
pub struct Felt([u64; 4]); // as raw::Felt

impl Felt {
    pub const ZERO: Felt = Felt::small(0);
    pub const ONE: Felt = Felt::small(1);

    const fn small(x: u128) -> Felt {
        Felt([x as u64, (x >> 64) as u64, 0, 0])
    }

    /// Four limbs of 64 bits, the least significant first. `None` if the number
    /// is not below the prime.
    pub fn from_limbs(limb: [u64; 4]) -> Option<Felt> {
        let x = raw::Felt { limb };
        // SAFETY: a pointer to a whole felt, only read.
        (unsafe { raw::felt_valid(&x) } != 0).then_some(Felt(limb))
    }

    /// Four limbs of 64 bits, the least significant first.
    pub const fn limbs(self) -> [u64; 4] {
        self.0
    }

    /// 32 bytes, the most significant first. `None` if the number is not below
    /// the prime.
    pub fn from_bytes_be(bytes: &[u8; 32]) -> Option<Felt> {
        let mut limb = [0; 4];
        for (out, bytes) in limb.iter_mut().zip(bytes.rchunks_exact(8)) {
            *out = u64::from_be_bytes(bytes.try_into().unwrap());
        }
        Felt::from_limbs(limb)
    }

    /// 32 bytes, the most significant first.
    pub fn to_bytes_be(self) -> [u8; 32] {
        let mut out = [0; 32];
        for (bytes, limb) in out.rchunks_exact_mut(8).zip(self.limbs()) {
            bytes.copy_from_slice(&limb.to_be_bytes());
        }
        out
    }

    /// The number if it fits into 128 bits, such as half a `u256`.
    pub fn to_u128(self) -> Option<u128> {
        let [a, b, c, d] = self.limbs();
        (c == 0 && d == 0).then_some(u128::from(b) << 64 | u128::from(a))
    }

    /// The text of a literal as Cairo packs `'text'`, such as a chain id.
    ///
    /// # Panics
    /// If it has more than 31 bytes or is not ASCII. In a `const` that is an error
    /// of the compiler.
    pub const fn short_string(text: &str) -> Felt {
        let text = text.as_bytes();
        assert!(text.len() <= 31, "a short string has at most 31 letters");
        let (mut limb, mut i) = ([0; 4], 0);
        while i < text.len() {
            assert!(text[i].is_ascii(), "a short string is ASCII");
            let bit = 8 * (text.len() - 1 - i);
            limb[bit / 64] |= (text[i] as u64) << (bit % 64);
            i += 1;
        }
        Felt(limb)
    }

    /// The letters if this is a short string of printable ASCII, as contracts give
    /// for the reason of a failure.
    pub fn as_text(self) -> Option<String> {
        let bytes = self.to_bytes_be();
        let start = bytes.iter().position(|&b| b != 0)?;
        let text = &bytes[start..];
        text.iter()
            .all(|b| (b' '..=b'~').contains(b))
            .then(|| text.iter().map(|&b| char::from(b)).collect())
    }

    /// The selector of an entry point or event: the Keccak-256 hash of its name,
    /// the lowest 250 bits of it.
    pub fn selector(name: &str) -> Felt {
        const RATE: usize = 136;
        let mut input = name.as_bytes().to_vec();
        input.push(1);
        input.resize(input.len().next_multiple_of(RATE), 0);
        *input.last_mut().unwrap() |= 0x80;
        // The state is 200 bytes, in eight words of 25.
        let mut state = [0_u8; 200];
        for block in input.chunks_exact(RATE) {
            for (x, y) in state.iter_mut().zip(block) {
                *x ^= y;
            }
            let mut words = [raw::Felt::default(); 8];
            for (word, bytes) in words.iter_mut().zip(state.chunks_exact(25)) {
                for (i, b) in bytes.iter().enumerate() {
                    word.limb[i / 8] |= u64::from(*b) << (8 * (i % 8));
                }
            }
            let mut out = words;
            // SAFETY: eight words in and out, each below 2^200 by construction.
            let done = unsafe { raw::cvm_keccak(out.as_mut_ptr(), words.as_ptr()) };
            debug_assert_eq!(done, 1);
            for (word, bytes) in out.iter().zip(state.chunks_exact_mut(25)) {
                for (i, b) in bytes.iter_mut().enumerate() {
                    *b = (word.limb[i / 8] >> (8 * (i % 8))) as u8;
                }
            }
        }
        let mut hash: [u8; 32] = state[..32].try_into().unwrap();
        hash[0] &= 3;
        Felt::from_bytes_be(&hash).expect("250 bits are below the prime")
    }

    /// The Pedersen hash of two felts. The slot of `map[key]` in a contract is
    /// `pedersen(Felt::selector("map"), key)`.
    pub fn pedersen(a: Felt, b: Felt) -> Felt {
        let (two, mut out) = ([a.raw(), b.raw()], a.raw());
        // SAFETY: two felts in, one out. It fails only for a number that is no
        // felt, and this type has none.
        let done = unsafe { raw::cvm_pedersen(&mut out, two.as_ptr()) };
        debug_assert_eq!(done, 1);
        Felt(out.limb)
    }

    pub(crate) const fn raw(self) -> raw::Felt {
        raw::Felt { limb: self.0 }
    }

    /// A felt that the library gave, which are all below the prime.
    pub(crate) fn wrap(x: raw::Felt) -> Felt {
        debug_assert!(Felt::from_limbs(x.limb).is_some());
        Felt(x.limb)
    }

    pub(crate) fn pointer(list: &[Felt]) -> *const raw::Felt {
        list.as_ptr().cast() // the same layout: repr(transparent)
    }
}

impl PartialOrd for Felt {
    fn partial_cmp(&self, other: &Self) -> Option<std::cmp::Ordering> {
        Some(self.cmp(other))
    }
}

impl Ord for Felt {
    fn cmp(&self, other: &Self) -> std::cmp::Ordering {
        self.0.iter().rev().cmp(other.0.iter().rev())
    }
}

macro_rules! from_small {
    ($($ty:ty)*) => {
        $(impl From<$ty> for Felt {
            fn from(x: $ty) -> Felt {
                Felt::small(x.into())
            }
        })*
    };
}

from_small!(bool u8 u16 u32 u64 u128);

/// So that `Felt::from(42)` works. As in Cairo, `-1` is the prime minus one.
impl From<i32> for Felt {
    fn from(x: i32) -> Felt {
        const HIGH: u64 = 0x0800_0000_0000_0011; // the prime is [1, 0, 0, HIGH]
        let size = u64::from(x.unsigned_abs());
        match x {
            0.. => Felt::from(size),
            -1 => Felt([0, 0, 0, HIGH]),
            _ => Felt([1_u64.wrapping_sub(size), u64::MAX, u64::MAX, HIGH - 1]),
        }
    }
}

/// The text is not a number below the prime.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ParseFeltError;

impl fmt::Display for ParseFeltError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("not a felt: write a decimal or 0x number below Starknet's prime")
    }
}

impl std::error::Error for ParseFeltError {}

/// Decimal, or hexadecimal with `0x`.
impl FromStr for Felt {
    type Err = ParseFeltError;

    fn from_str(text: &str) -> Result<Felt, ParseFeltError> {
        let text = CString::new(text).map_err(|_| ParseFeltError)?;
        let mut out = raw::Felt::default();
        // SAFETY: room for the result, and a text with its zero.
        match unsafe { raw::felt_parse(&mut out, text.as_ptr()) } {
            0 => Err(ParseFeltError),
            _ => Ok(Felt(out.limb)),
        }
    }
}

impl fmt::LowerHex for Felt {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let mut digits = String::with_capacity(64);
        for limb in self.limbs().iter().rev() {
            digits += &format!("{limb:016x}");
        }
        let digits = digits.trim_start_matches('0');
        f.pad_integral(true, "0x", if digits.is_empty() { "0" } else { digits })
    }
}

/// Hexadecimal with `0x`.
impl fmt::Display for Felt {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{self:#x}")
    }
}

impl fmt::Debug for Felt {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{self:#x}")
    }
}
