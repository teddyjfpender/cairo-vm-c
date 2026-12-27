//! The Rust side of `make bench`. Same input and output as ../drive.c.
//!
//! cairo-vm 4.0.0 runs every instruction, cairo-lang-runner runs every hint.
//! Only the four syscalls of the transfer and the supplied curve points are
//! written here. A call is set up and checked as Blockifier does it, with two
//! savings for Rust: hints are parsed once, not per call, and nothing counts
//! resources at the end. The allocator is mimalloc, as in cairo-vm's own command.
use std::collections::HashMap;
use std::io::BufRead;
use std::time::Instant;

use cairo_lang_casm::hints::{CoreHint, CoreHintBase, Hint, StarknetHint};
use cairo_lang_runner::casm_run::{
    cell_ref_to_relocatable, execute_core_hint_base, extract_relocatable,
};
use cairo_lang_starknet_classes::casm_contract_class::CasmContractClass;
use cairo_vm::cairo_run::Cairo0RunConfig;
use cairo_vm::hint_processor::builtin_hint_processor::builtin_hint_processor_definition::BuiltinHintProcessor;
use cairo_vm::types::builtin_name::BuiltinName;
use cairo_vm::types::layout_name::LayoutName;
use cairo_vm::types::program::Program;
use cairo_vm::types::relocatable::{MaybeRelocatable as Cell, Relocatable as Addr};
use cairo_vm::vm::errors::hint_errors::HintError;
use cairo_vm::vm::runners::cairo_runner::{CairoRunConfig, CairoRunner};
use cairo_vm::vm::security::verify_secure_runner;
use cairo_vm::vm::vm_core::VirtualMachine as Vm;
use cairo_vm::Felt252 as Felt;

#[global_allocator]
static ALLOCATOR: mimalloc::MiMalloc = mimalloc::MiMalloc;

/// What a call has to pay before it starts, and the prices of the builtins.
const PRECHARGE: u64 = 10_000;
const PRICES: [u64; 7] = [4050, 583, 4085, 491, 230, 604, 3334];

type Slot = (Felt, Felt);

struct Case {
    name: String,
    pc: usize,
    builtins: Vec<BuiltinName>,
    selector: Felt,
    gas: u64,
    caller: Felt,
    contract: Felt,
    args: Vec<Cell>,
    slots: Vec<Slot>,
    points: Vec<Slot>,
}

struct Class {
    program: Program,
    hints: Vec<Vec<Hint>>,
    config: CairoRunConfig,
}

#[derive(Default)]
struct Receipt {
    steps: usize,
    syscalls: usize,
    gas: Felt,
    panicked: bool,
    result: Vec<Felt>,
    writes: Vec<Slot>,
    events: Vec<(Vec<Felt>, Vec<Felt>)>,
}

/// The syscalls of one call.
struct Host<'a> {
    case: &'a Case,
    system: Addr,
    points: usize,
    calls: usize,
    writes: Vec<Slot>,
    events: Vec<(Vec<Felt>, Vec<Felt>)>,
}

fn felt(vm: &Vm, p: Addr) -> Felt {
    *vm.get_integer(p).unwrap()
}

fn at(p: Addr, offset: usize) -> Addr {
    (p + offset).unwrap()
}

fn span(vm: &Vm, p: Addr) -> Vec<Felt> {
    let start = vm.get_relocatable(p).unwrap();
    let end = vm.get_relocatable(at(p, 1)).unwrap();
    let len = (end - start).unwrap();
    (0..len).map(|i| felt(vm, at(start, i))).collect()
}

impl Host<'_> {
    fn read(&self, key: &Felt) -> Felt {
        if let Some(x) = self.writes.iter().rev().find(|x| x.0 == *key) {
            return x.1;
        }
        let slots = &self.case.slots;
        slots[slots.binary_search_by_key(key, |x| x.0).expect("slot not supplied")].1
    }

    fn syscall(&mut self, vm: &mut Vm, p: Addr) {
        assert_eq!(p, self.system);
        let name = felt(vm, p).to_bytes_be();
        let name = &name[name.iter().position(|x| *x != 0).unwrap()..];
        let (size, price) = match name {
            b"GetExecutionInfo" => (2, 1_240),
            b"StorageRead" => (4, 14_070),
            b"StorageWrite" => (5, 49_970),
            b"EmitEvent" => (6, 0),
            _ => panic!("unsupported syscall {name:?}"),
        };
        let gas: u64 = felt(vm, at(p, 1)).try_into().unwrap();
        let left = gas.checked_sub(price).expect("out of gas");
        let mut answer = vec![Cell::from(Felt::from(left)), Cell::from(Felt::ZERO)];
        match name {
            b"GetExecutionInfo" => {
                let (block, tx) = (vm.add_memory_segment(), vm.add_memory_segment());
                let info = vm.add_memory_segment();
                let case = self.case;
                let ids = [case.caller, case.contract, case.selector].map(Cell::from);
                vm.load_data(info, &[block.into(), tx.into()]).unwrap();
                vm.load_data(at(info, 2), &ids).unwrap();
                answer.push(info.into());
            }
            b"StorageRead" => answer.push(self.read(&felt(vm, at(p, 3))).into()),
            b"StorageWrite" => self.writes.push((felt(vm, at(p, 3)), felt(vm, at(p, 4)))),
            _ => self.events.push((span(vm, at(p, 2)), span(vm, at(p, 4)))),
        }
        self.system = vm.load_data(at(p, size), &answer).unwrap();
        self.calls += 1;
    }

    fn hint(&mut self, runner: &mut CairoRunner, hint: &Hint) -> Result<(), HintError> {
        let vm = &mut runner.vm;
        match hint {
            Hint::Starknet(StarknetHint::SystemCall { system }) => {
                let p = extract_relocatable(vm, system)?;
                self.syscall(vm, p);
            }
            Hint::Core(CoreHintBase::Core(CoreHint::RandomEcPoint { x, y })) => {
                let point = self.case.points[self.points];
                self.points += 1;
                vm.insert_value(cell_ref_to_relocatable(x, vm), point.0)?;
                vm.insert_value(cell_ref_to_relocatable(y, vm), point.1)?;
            }
            Hint::Core(hint) => {
                execute_core_hint_base(vm, &mut runner.exec_scopes, hint, true)?;
            }
            _ => panic!("unsupported hint {hint:?}"),
        }
        Ok(())
    }
}

/// One call from a new runner to its checked result. Returns the time spent
/// between the first and the last instruction.
fn call(class: &Class, case: &Case) -> (Receipt, u64) {
    let mut runner = CairoRunner::new(&class.program, &class.config);
    runner.initialize_function_runner_cairo_1(&case.builtins).unwrap();
    let vm = &mut runner.vm;
    let costs = vm.add_memory_segment();
    vm.load_data(costs, &PRICES.map(|x| Cell::from(Felt::from(x)))).unwrap();
    let tail = [Felt::from(0x208b_7fff_7fff_7ffe_u64).into(), costs.into()];
    let words = class.program.data_len();
    vm.load_data((0, words).into(), &tail).unwrap();
    let system = vm.add_memory_segment();
    let mut stack: Vec<Cell> = Vec::with_capacity(16);
    for builtin in vm.get_builtin_runners() {
        stack.extend(builtin.initial_stack());
    }
    let args = vm.add_memory_segment();
    let args_end = vm.load_data(args, &case.args).unwrap();
    stack.push(Felt::from(case.gas - PRECHARGE).into());
    stack.extend([system, args, args_end].map(Cell::from));
    let end = runner.initialize_function_entrypoint(case.pc, stack, Felt::ZERO.into()).unwrap();
    runner.initialize_vm().unwrap();

    let mut host = Host { case, system, points: 0, calls: 0, writes: vec![], events: vec![] };
    let mut steps = 0;
    let begin = Instant::now();
    while runner.vm.get_pc() != end {
        for hint in &class.hints[runner.vm.get_pc().offset] {
            host.hint(&mut runner, hint).unwrap();
        }
        runner.vm.step_instruction().unwrap();
        steps += 1;
    }
    let time = begin.elapsed().as_nanos() as u64;

    runner.end_run(true, false, &mut BuiltinHintProcessor::new_empty(), false).unwrap();
    verify_secure_runner(&runner, false, Some(words + tail.len())).unwrap();
    let vm = &runner.vm;
    let ap = vm.get_ap();
    let back = |i: usize| (ap - i).unwrap();
    assert_eq!(vm.get_relocatable(back(4)).unwrap(), host.system);
    let receipt = Receipt {
        steps,
        syscalls: host.calls,
        gas: felt(vm, back(5)),
        panicked: felt(vm, back(3)) != Felt::ZERO,
        result: span(vm, back(2)),
        writes: host.writes,
        events: host.events,
    };
    (receipt, time)
}

fn print(r: &Receipt) {
    let line = |name: &str, words: &[Felt]| {
        print!("{name}");
        words.iter().for_each(|x| print!(" {x:#x}"));
        println!();
    };
    println!("steps {}\nsyscalls {}\ngas {}", r.steps, r.syscalls, r.gas);
    println!("panicked {}", r.panicked as u8);
    line("result", &r.result);
    r.writes.iter().for_each(|x| line("write", &[x.0, x.1]));
    for (keys, data) in &r.events {
        line("keys", keys);
        line("data", data);
    }
    println!("end");
}

fn load_class(path: &str) -> (Class, CasmContractClass) {
    let text = std::fs::read_to_string(path).unwrap();
    let class: CasmContractClass = serde_json::from_str(&text).unwrap();
    let words: Vec<Cell> =
        class.bytecode.iter().map(|x| Felt::from(x.value.clone()).into()).collect();
    let mut hints = vec![vec![]; words.len() + 2];
    for (pc, list) in &class.hints {
        hints[*pc] = list.clone();
    }
    let program = Program::new(
        vec![],
        words,
        None,
        HashMap::new(),
        Default::default(),
        HashMap::new(),
        vec![],
        None,
    )
    .unwrap();
    let config = Cairo0RunConfig { layout: LayoutName::starknet, ..Default::default() };
    (Class { program, hints, config: config.run_config().unwrap() }, class)
}

fn load_cases(path: &str, class: &CasmContractClass) -> Vec<Case> {
    let text = std::fs::read_to_string(path).unwrap();
    let mut words = text.split_whitespace();
    let mut next = || words.next().expect("the input file ends too early");
    let number = |x: &str| x.parse::<usize>().unwrap();
    let felt = |x: &str| Felt::from_hex(x).unwrap();
    assert_eq!(next(), "cases");
    let cases = (0..number(next()))
        .map(|_| {
            let name = next().to_string();
            let selector = felt(next());
            let entry = class
                .entry_points_by_type
                .external
                .iter()
                .find(|e| Felt::from(e.selector.clone()) == selector)
                .expect("no such entry point");
            let gas = next().parse().unwrap();
            let (caller, contract) = (felt(next()), felt(next()));
            assert_eq!(next(), "args");
            let args = (0..number(next())).map(|_| felt(next()).into()).collect();
            assert_eq!(next(), "slots");
            let slots = (0..number(next())).map(|_| (felt(next()), felt(next()))).collect();
            assert_eq!(next(), "seed");
            next(); // for the C side, which makes these points from it
            assert_eq!(next(), "points");
            let points = (0..number(next())).map(|_| (felt(next()), felt(next()))).collect();
            let builtins =
                entry.builtins.iter().map(|x| BuiltinName::from_str(x).unwrap()).collect();
            let pc = entry.offset;
            Case { name, pc, builtins, selector, gas, caller, contract, args, slots, points }
        })
        .collect();
    assert_eq!(words.next(), None);
    cases
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    assert_eq!(args.len(), 3, "usage: cairo-vm-bench CONTRACT CASES");
    let (class, casm) = load_class(&args[1]);
    let cases = load_cases(&args[2], &casm);
    for line in std::io::stdin().lock().lines() {
        let line = line.unwrap();
        let words: Vec<&str> = line.split_whitespace().collect();
        let case = cases.iter().find(|x| x.name == words[1]).expect("no such case");
        let (receipt, _) = call(&class, case);
        match words[0] {
            "check" => print(&receipt),
            "time" => {
                let calls: usize = words[2].parse().unwrap();
                let mut run = 0;
                let begin = Instant::now();
                for _ in 0..calls {
                    let (again, time) = call(&class, case);
                    assert_eq!(again.steps, receipt.steps);
                    run += time;
                }
                println!("{run} {}", begin.elapsed().as_nanos());
            }
            other => panic!("unknown command {other}"),
        }
    }
}
