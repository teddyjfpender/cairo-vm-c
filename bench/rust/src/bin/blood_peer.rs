//! Execute trusted, hint-free fixtures with the Perseverance runner.
//! CLI: blood_peer FILE CALLS STEPS plain|trace warm|cold [0xFELT|SEG:OFF ...]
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
    use cairo_vm::cairo_run::Cairo0RunConfig;
    use cairo_vm::hint_processor::builtin_hint_processor::builtin_hint_processor_definition::BuiltinHintProcessor;
    use cairo_vm::serde::deserialize_program::ReferenceManager;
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

    fn program(words: &[Cell]) -> Program {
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
        trace: bool,
    ) -> CairoRunner {
        let config = Cairo0RunConfig {
            trace_enabled: trace,
            relocate_trace: false,
            ..Default::default()
        }
        .run_config()
        .unwrap();
        let mut runner = CairoRunner::new(image, &config);
        runner.initialize_function_runner_cairo_1(&[]).unwrap();
        assert!(runner.share_program_data());
        runner.vm.load_data((1, 0).into(), stack).unwrap();
        runner.vm.set_pc((0, 0).into());
        runner.vm.set_ap(stack.len());
        runner.vm.set_fp(stack.len());
        // Empty extra hints plus an explicit budget lets this fork dispatch
        // compiled blocks while bounding an accidental infinite loop.
        let mut processor = BuiltinHintProcessor::new(Default::default(), RunResources::new(steps));
        runner.run_until_pc(stop, &mut processor).unwrap();
        assert_eq!(runner.vm.get_current_step(), steps);
        assert_eq!(runner.vm.get_pc(), stop);
        runner.vm.compute_segments_effective_sizes();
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
            "expected FILE CALLS STEPS plain|trace warm|cold [CELL...]"
        );
        let calls: usize = args[2].parse().unwrap();
        let steps: usize = args[3].parse().unwrap();
        assert!(calls > 0 && steps > 0);
        let trace = match args[4].as_str() {
            "plain" => false,
            "trace" => true,
            _ => panic!("expected plain or trace"),
        };
        let words: Vec<_> = std::fs::read_to_string(&args[1])?
            .lines()
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .map(felt)
            .collect();
        assert!(!words.is_empty());
        let stack: Vec<_> = args[6..].iter().map(|s| seed(s)).collect();
        let stop = Addr::from((0, words.len()));
        let shared = match args[5].as_str() {
            "warm" => Some(program(&words)),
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
                    cold = program(&words);
                    &cold
                }
            };
            execute(image, &stack, stop, steps, trace)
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
