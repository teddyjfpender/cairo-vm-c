//! Execute trusted, hint-free fixtures with the Perseverance runner.
//! CLI: blood_peer FILE CALLS STEPS plain|trace|proof|padded warm|cold [0xFELT|SEG:OFF ...]
//! Proof modes use the canonical Cairo 0 initial frame and require a trailing
//! jmp rel 0. STEPS counts the end row and, for padded, all padding rows.
//! The clock includes runner setup, stack loading, execution, both checksums
//! and teardown. CVM_BENCH_RETURN=1 reads only the last two outputs and skips
//! trace hashing, after a separate full-state preflight. Only cold calls also construct the Program from parsed words.

#[cfg(not(feature = "perseverance"))]
fn main() {
    eprintln!("build with --features perseverance and its patched cairo-vm");
    std::process::exit(2);
}

#[cfg(feature = "perseverance")]
fn main() -> std::io::Result<()> {
    peer::run()
}

#[cfg(feature = "perseverance")]
mod peer {
    use cairo_vm::cairo_run::{cairo_run_program, Cairo0RunConfig};
    use cairo_vm::hint_processor::builtin_hint_processor::builtin_hint_processor_definition::BuiltinHintProcessor;
    use cairo_vm::serde::deserialize_program::ReferenceManager;
    use cairo_vm::types::layout_name::LayoutName;
    use cairo_vm::types::program::Program;
    use cairo_vm::types::relocatable::{MaybeRelocatable as Cell, Relocatable as Addr};
    use cairo_vm::vm::runners::cairo_runner::{CairoRunner, RunResources};
    use cairo_vm::vm::vm_core::VirtualMachine;
    use cairo_vm::Felt252;
    use num_bigint::BigUint;
    use std::env;
    use std::io::{self, BufWriter, Write};
    use std::time::Instant;

    const START: u64 = 14_695_981_039_346_656_037;

    fn mix(hash: u64, value: u64) -> u64 {
        (hash ^ value).wrapping_mul(1_099_511_628_211)
    }

    fn felt(s: &str) -> Cell {
        let digits = s.strip_prefix("0x").expect("expected 0x-prefixed felt");
        let value = Felt252::from_hex(s).expect("invalid felt");
        assert_eq!(
            BigUint::parse_bytes(digits.as_bytes(), 16).unwrap(),
            BigUint::from_bytes_le(&value.to_bytes_le()),
            "noncanonical felt"
        );
        Cell::Int(value)
    }

    fn seed(s: &str) -> Cell {
        match s.split_once(':') {
            None => felt(s),
            Some((seg, off)) => Cell::RelocatableValue(Addr {
                segment_index: seg.parse::<usize>().unwrap().try_into().unwrap(),
                offset: off.parse().unwrap(),
            }),
        }
    }

    #[derive(Clone, Copy, PartialEq, Eq)]
    enum Mode {
        Plain,
        Trace,
        Proof,
        Padded,
    }

    impl Mode {
        fn proof(self) -> bool {
            matches!(self, Self::Proof | Self::Padded)
        }
    }

    fn program(words: &[Cell], mode: Mode) -> Program {
        if mode.proof() {
            return Program::new_for_proof(
                vec![],
                words.to_vec(),
                0,
                words.len() - 2,
                Default::default(),
                ReferenceManager { references: vec![] },
                Default::default(),
                vec![],
                None,
            )
            .unwrap();
        }
        Program::new(
            vec![],
            words.to_vec(),
            None,
            Default::default(),
            ReferenceManager { references: vec![] },
            Default::default(),
            vec![],
            None,
        )
        .unwrap()
    }

    fn execute(
        image: &Program,
        stack: &[Cell],
        stop: Addr,
        steps: usize,
        mode: Mode,
    ) -> CairoRunner {
        let config = Cairo0RunConfig {
            layout: LayoutName::plain,
            trace_enabled: mode != Mode::Plain,
            proof_mode: mode.proof(),
            disable_trace_padding: mode == Mode::Proof,
            relocate_trace: false,
            ..Default::default()
        };
        // In proof mode reserve one row for __end__. The fork's end_run
        // computes layout padding independently of our expected row count.
        let budget = if mode.proof() { steps - 1 } else { steps };
        let mut processor =
            BuiltinHintProcessor::new(Default::default(), RunResources::new(budget));
        let runner = if mode.proof() {
            // Canonical [1:2, 0] frame, run_until_pc, one end step, end_run,
            // read_return_values and finalize_segments. No trace relocation.
            cairo_run_program(image, &config, &mut processor).unwrap()
        } else {
            let mut runner = CairoRunner::new(image, &config.run_config().unwrap());
            runner.initialize_function_runner_cairo_1(&[]).unwrap();
            assert!(runner.share_program_data());
            runner.vm.load_data((1, 0).into(), stack).unwrap();
            runner.vm.set_pc((0, 0).into());
            runner.vm.set_ap(stack.len());
            runner.vm.set_fp(stack.len());
            runner.run_until_pc(stop, &mut processor).unwrap();
            runner.vm.compute_segments_effective_sizes();
            runner
        };
        assert_eq!(runner.vm.get_current_step(), steps);
        assert_eq!(runner.vm.get_pc(), stop);
        runner
    }

    fn limbs(vm: &VirtualMachine, offset: usize) -> [u64; 4] {
        match vm
            .get_maybe(&Addr::from((1, offset)))
            .expect("hole in execution segment")
        {
            Cell::Int(felt) => {
                let bytes = felt.to_bytes_le();
                std::array::from_fn(|i| {
                    u64::from_le_bytes(bytes[i * 8..i * 8 + 8].try_into().unwrap())
                })
            }
            Cell::RelocatableValue(p) => [p.segment_index as u64, p.offset as u64, 0, u64::MAX],
        }
    }

    #[derive(Debug, PartialEq)]
    struct State {
        steps: usize,
        pc: Addr,
        ap: usize,
        fp: usize,
        cells: usize,
        memory: u64,
        rows: u64,
    }

    fn check(runner: &CairoRunner, trace: bool, returns: bool) -> State {
        let vm = &runner.vm;
        let cells = vm.get_segment_used_size(1).unwrap();
        let mut memory = START;
        let first = if returns {
            cells.checked_sub(2).unwrap()
        } else {
            0
        };
        for i in first..cells {
            memory = limbs(vm, i).into_iter().fold(memory, mix);
        }
        let steps = vm.get_current_step();
        let mut rows = 0;
        if trace && !returns {
            let entries = runner.get_relocatable_trace().unwrap();
            assert_eq!(entries.len(), steps);
            rows = START;
            for entry in entries {
                assert_eq!(entry.pc.segment_index, 0);
                for value in [entry.pc.offset, entry.ap, entry.fp] {
                    rows = mix(rows, value as u64);
                }
            }
        }
        State {
            steps,
            pc: vm.get_pc(),
            ap: vm.get_ap().offset,
            fp: vm.get_fp().offset,
            cells,
            memory,
            rows,
        }
    }

    pub fn run() -> io::Result<()> {
        let args: Vec<_> = env::args().collect();
        assert!(
            args.len() >= 6,
            "expected FILE CALLS STEPS plain|trace|proof|padded warm|cold [CELL...]"
        );
        let calls: usize = args[2].parse().unwrap();
        let steps: usize = args[3].parse().unwrap();
        assert!(calls > 0 && steps > 0);
        let mode = match args[4].as_str() {
            "plain" => Mode::Plain,
            "trace" => Mode::Trace,
            "proof" => Mode::Proof,
            "padded" => Mode::Padded,
            _ => panic!("expected plain, trace, proof or padded"),
        };
        let trace = mode != Mode::Plain;
        let words: Vec<_> = std::fs::read_to_string(&args[1])?
            .lines()
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .map(felt)
            .collect();
        assert!(!words.is_empty());
        let stack: Vec<_> = args[6..].iter().map(|s| seed(s)).collect();
        let end = if mode.proof() {
            assert!(
                stack.is_empty(),
                "proof modes use the implicit Cairo 0 frame"
            );
            assert!(
                words.ends_with(&[
                    Cell::Int(Felt252::from(0x0107_8001_7fff_7fff_u64)),
                    Cell::Int(Felt252::ZERO),
                ]),
                "expected jmp rel 0 at __end__"
            );
            words.len() - 2
        } else {
            words.len()
        };
        let stop = Addr::from((0, end));
        let shared = match args[5].as_str() {
            "warm" => Some(program(&words, mode)),
            "cold" => None,
            _ => panic!("expected warm or cold"),
        };
        let dump = env::var("CVM_BENCH_DUMP").as_deref() == Ok("1");
        let returns = env::var("CVM_BENCH_RETURN").as_deref() == Ok("1");
        assert!(
            !dump || (calls == 1 && !returns),
            "dump needs one full call"
        );
        let call = || {
            let cold;
            let image = match &shared {
                Some(image) => image,
                None => {
                    cold = program(&words, mode);
                    &cold
                }
            };
            execute(image, &stack, stop, steps, mode)
        };
        let start = Instant::now();
        let state = check(&call(), trace, returns);
        for _ in 1..calls {
            assert_eq!(check(&call(), trace, returns), state);
        }
        let ns = start.elapsed().as_nanos();
        let mut out = BufWriter::new(io::stdout().lock());
        writeln!(
            out,
            "{ns} {} {} {} {} {} {} {}",
            state.steps,
            state.pc.segment_index,
            state.pc.offset,
            state.ap,
            state.fp,
            state.memory,
            state.rows
        )?;
        if dump {
            // Replay outside the clock to keep the measured teardown identical.
            let runner = call();
            assert_eq!(check(&runner, trace, returns), state);
            for offset in 0..state.cells {
                let [a, b, c, d] = limbs(&runner.vm, offset);
                writeln!(out, "0x{d:016x}{c:016x}{b:016x}{a:016x}")?;
            }
            if trace {
                for row in runner.get_relocatable_trace().unwrap() {
                    writeln!(out, "{} {} {}", row.pc.offset, row.ap, row.fp)?;
                }
            }
        }
        out.flush()
    }
}
