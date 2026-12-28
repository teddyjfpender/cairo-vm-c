//! Finite, two-segment strict-v4 Cairo CPU calls. A valid snapshot includes
//! every successfully committed step, even when the next instruction faults.
use crate::{invoke, Error, Mode};

extern "C" {
    fn cairo_blood_cpu_v1(
        code: *const u64,
        code_len: usize,
        stack: *mut u64,
        stack_len: usize,
        state: *mut u64,
        state_len: usize,
        trace: *mut u8,
        trace_len: usize,
        fast: u32,
    ) -> i64;
}

/// Four little-endian limbs. Program words must be canonical Cairo felts.
/// Stack cells additionally admit [EMPTY] and [pointer] encodings.
pub type Word = [u64; 4];
pub const EMPTY: Word = [0, 0, 0, u64::MAX - 1];

pub const fn pointer(segment: u64, offset: u64) -> Word {
    [segment, offset, 0, u64::MAX]
}

pub const fn number(value: u64) -> Word {
    [value, 0, 0, 0]
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Registers {
    pub pc: (u64, u64),
    pub ap: u64,
    pub fp: u64,
}

#[derive(Clone, Copy, Debug)]
pub struct Call {
    pub mode: Mode,
    pub start: Registers,
    pub steps: u64,
    /// Only this prefix of the supplied stack is input to the VM.
    pub seed_len: usize,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Outcome {
    pub registers: Registers,
    pub done: u64,
    /// Number of valid output cells, including interior holes.
    pub used: usize,
    /// CvmError number of the first rejected instruction, if any.
    pub fault: Option<std::num::NonZeroU64>,
}

impl Call {
    /// Run from a fresh frame. The stack length bounds memory. A supplied
    /// trace needs at least 24 bytes per requested step, and receives
    /// relocated (AP, FP, PC) little-endian triples for committed steps.
    /// Only the returned prefixes are overwritten. Discard both on a trap.
    pub fn run(
        self,
        program: &[Word],
        stack: &mut [Word],
        trace: Option<&mut [u8]>,
    ) -> Result<Outcome, Error> {
        let mut state = [
            self.start.pc.0,
            self.start.pc.1,
            self.start.ap,
            self.start.fp,
            self.steps,
            self.seed_len as u64,
            0,
        ];
        if trace
            .as_ref()
            .is_some_and(|buf| ((buf.len() / 24) as u64) < self.steps)
        {
            return Err(Error::Rejected(9));
        }
        let trace = trace.unwrap_or_default();
        let program = program.as_flattened();
        let stack = stack.as_flattened_mut();
        // SAFETY: Lengths count limbs for code, stack and registers and bytes
        // for trace, as in the generated C header. All mutable buffers are
        // exclusively borrowed. No pointer escapes the synchronous call.
        invoke(|| unsafe {
            cairo_blood_cpu_v1(
                program.as_ptr(),
                program.len(),
                stack.as_mut_ptr(),
                stack.len(),
                state.as_mut_ptr(),
                state.len(),
                trace.as_mut_ptr(),
                trace.len(),
                u32::from(matches!(self.mode, Mode::Fast)),
            )
        })?;
        Ok(Outcome {
            registers: Registers {
                pc: (state[0], state[1]),
                ap: state[2],
                fp: state[3],
            },
            done: state[4],
            used: state[5] as usize,
            fault: std::num::NonZeroU64::new(state[6]),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn snapshot_on_guest_fault() {
        let program = [
            number(0x48307ffe7fff8000),
            number(0x48307ffe7fff8000),
            [0, 0, 1, 0],
        ];
        for mode in [Mode::Fast, Mode::Reference] {
            let mut stack = [number(2), number(3), EMPTY, EMPTY, number(42)];
            let mut trace = [0xa5; 72];
            let call = Call {
                mode,
                start: Registers {
                    pc: (0, 0),
                    ap: 2,
                    fp: 2,
                },
                steps: 3,
                seed_len: 2,
            };
            let out = call.run(&program, &mut stack, Some(&mut trace)).unwrap();
            assert_eq!(out.fault.unwrap().get(), 1);
            assert_eq!((out.done, out.used), (2, 4));
            assert_eq!(
                out.registers,
                Registers {
                    pc: (0, 2),
                    ap: 4,
                    fp: 2
                }
            );
            assert_eq!(stack[2..], [number(5), number(8), number(42)]);
            assert_eq!(
                trace[..48],
                [6u64, 6, 1, 7, 6, 2].map(u64::to_le_bytes).concat()
            );
            assert_eq!(trace[48..], [0xa5; 24]);
        }
    }

    #[test]
    fn invalid_inputs_are_atomic() {
        let call = Call {
            mode: Mode::Fast,
            start: Registers::default(),
            steps: 1,
            seed_len: 1,
        };
        let mut stack = [[0, 0, 1, u64::MAX]];
        let mut trace = [0xa5; 24];
        assert!(matches!(
            call.run(&[number(1)], &mut stack, Some(&mut trace)),
            Err(Error::Rejected(2))
        ));
        assert_eq!(stack, [[0, 0, 1, u64::MAX]]);
        assert_eq!(trace, [0xa5; 24]);
        assert!(matches!(
            call.run(&[number(1)], &mut stack, Some(&mut [])),
            Err(Error::Rejected(9))
        ));
    }

    #[test]
    fn compiled_recurrence() {
        let program: Vec<_> = include_str!("../../../bench/real.words")
            .split_whitespace()
            .map(|s| {
                let mut word = [0; 4];
                for (i, digits) in s
                    .strip_prefix("0x")
                    .unwrap()
                    .as_bytes()
                    .rchunks(16)
                    .enumerate()
                {
                    word[i] =
                        u64::from_str_radix(std::str::from_utf8(digits).unwrap(), 16).unwrap();
                }
                word
            })
            .collect();
        let mut stack = [EMPTY; 21];
        stack[..5].copy_from_slice(&[
            number(2),
            number(2),
            number(3),
            pointer(1, 0),
            pointer(0, 14),
        ]);
        let call = Call {
            mode: Mode::Fast,
            start: Registers {
                pc: (0, 0),
                ap: 5,
                fp: 5,
            },
            steps: 20,
            seed_len: 5,
        };
        let out = call.run(&program, &mut stack, None).unwrap();
        assert_eq!((out.fault, out.done, out.used), (None, 20, 21));
        assert_eq!(stack[19..], [number(7), number(16)]);
    }
}
