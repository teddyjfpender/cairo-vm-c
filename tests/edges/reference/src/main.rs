//! What the stock Rust VM says about the questions of ../cases.py, one answer a line.
//! reference HINTS.JSON CONSTANTS.JSON < questions
//!
//! The hints of Cairo 0 are those of `cairo-vm`. Those of Cairo 1 are the copy of
//! cairo-lang-runner in fuzz/peer. This program only builds the machine and prints.
use std::collections::{BTreeMap, HashMap};
use std::io::Read;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::Arc;

use cairo_lang_casm::hints::{CoreHint, CoreHintBase, DeprecatedHint};
use cairo_lang_casm::operand::{BinOpOperand, CellRef, DerefOrImmediate, Operation, Register, ResOperand};
use cairo_lang_utils::bigint::BigIntAsHex;
use cairo_vm::hint_processor::builtin_hint_processor::builtin_hint_processor_definition::{BuiltinHintProcessor, HintProcessorData};
use cairo_vm::hint_processor::builtin_hint_processor::hint_code::SIGNED_DIV_REM;
use cairo_vm::hint_processor::hint_processor_definition::{HintProcessorLogic, HintReference};
use cairo_vm::serde::deserialize_program::OffsetValue;
use cairo_vm::types::builtin_name::BuiltinName;
use cairo_vm::types::exec_scope::ExecutionScopes;
use cairo_vm::types::instruction::Register as VmRegister;
use cairo_vm::types::layout::CairoLayout;
use cairo_vm::types::layout_name::LayoutName;
use cairo_vm::types::program::Program;
use cairo_vm::types::relocatable::{MaybeRelocatable, Relocatable};
use cairo_vm::vm::runners::cairo_runner::{CairoRunConfig, CairoRunner, RunnerMode};
use cairo_vm::vm::vm_core::VirtualMachine;
use cairo_vm::Felt252;

#[path = "../../../../fuzz/peer/src/circuit.rs"]
mod circuit;
#[path = "../../../../fuzz/peer/src/dict_manager.rs"]
mod dict_manager;
#[path = "../../../../fuzz/peer/src/hints.rs"]
#[allow(dead_code)]
mod hints;

/// The texts of each kind of hint of Cairo 0 with the names of their operands.
type Texts = HashMap<String, Vec<(String, Vec<String>)>>;
struct Old {
    texts: Texts,
    constants: HashMap<String, Arc<HashMap<String, Felt252>>>,
}

fn json(path: &str) -> serde_json::Value {
    serde_json::from_str(&std::fs::read_to_string(path).unwrap()).unwrap()
}

fn old() -> Old {
    let args: Vec<String> = std::env::args().collect();
    let mut texts = Texts::new();
    for (text, row) in json(&args[1]).as_object().unwrap() {
        let words: Vec<String> = row.as_array().unwrap().iter().map(|x| x.as_str().unwrap().into()).collect();
        texts.entry(words[0].clone()).or_default().push((text.clone(), words[1..].to_vec()));
    }
    // The catalogue of the tests lacks this one, see ../../legacy/README.md.
    let names = ["value", "div", "bound", "r", "biased_q"].map(String::from).to_vec();
    texts.insert("SIGNED_DIVREM".into(), vec![(SIGNED_DIV_REM.into(), names)]);
    let constants = json(&args[2]).as_object().unwrap().iter().map(|(kind, row)| {
        let value = |x: &serde_json::Value| Felt252::from(x.as_str().unwrap().parse::<num_bigint::BigInt>().unwrap());
        (kind.clone(), Arc::new(row.as_object().unwrap().iter().map(|(k, x)| (k.clone(), value(x))).collect()))
    }).collect();
    Old { texts, constants }
}

fn felt(hex: &str) -> Felt252 {
    Felt252::from_hex(hex).unwrap()
}

/// "+5]..." to 5 and what follows the bracket.
fn offset(text: &str) -> (i32, &str) {
    let (number, rest) = text.split_once(']').unwrap();
    (number.parse().unwrap(), rest)
}

fn cell(text: &str) -> CellRef {
    let (n, _) = offset(text.strip_prefix("[fp").unwrap());
    CellRef { register: Register::FP, offset: n as i16 }
}

/// An operand of a hint of Cairo 1, as cases.py writes them.
fn operand(text: &str) -> ResOperand {
    let constant = |hex: &str| BigIntAsHex { value: num_bigint::BigInt::from(felt(hex).to_biguint()) };
    if let Some(hex) = text.strip_prefix('#') {
        return ResOperand::Immediate(constant(hex));
    }
    if let Some(inner) = text.strip_prefix("[[fp") {
        let (n, rest) = offset(inner);
        return ResOperand::DoubleDeref(CellRef { register: Register::FP, offset: n as i16 }, offset(rest).0 as i16);
    }
    let end = text.find(']').unwrap() + 1;
    let (a, rest) = (cell(text), &text[end..]);
    if rest.is_empty() {
        return ResOperand::Deref(a);
    }
    let op = if rest.starts_with('+') { Operation::Add } else { Operation::Mul };
    let b = match rest[1..].strip_prefix('#') {
        Some(hex) => DerefOrImmediate::Immediate(constant(hex)),
        None => DerefOrImmediate::Deref(cell(&rest[1..])),
    };
    ResOperand::BinOp(BinOpOperand { op, a, b })
}

/// The numbers and the order of operands are those of include/hint.def.
fn new_hint(words: &[&str]) -> CoreHintBase {
    let slash = words.iter().position(|w| *w == "/").unwrap();
    let a = |i: usize| operand(words[1..slash][i]);
    let o = |i: usize| cell(words[slash + 1..][i]);
    let core = match words[0].parse().unwrap() {
        0 => CoreHint::AllocSegment { dst: o(0) },
        1 => CoreHint::TestLessThan { lhs: a(0), rhs: a(1), dst: o(0) },
        2 => CoreHint::TestLessThanOrEqual { lhs: a(0), rhs: a(1), dst: o(0) },
        3 => CoreHint::LinearSplit { value: a(0), scalar: a(1), max_x: a(2), x: o(0), y: o(1) },
        4 => CoreHint::DivMod { lhs: a(0), rhs: a(1), quotient: o(0), remainder: o(1) },
        5 => CoreHint::WideMul128 { lhs: a(0), rhs: a(1), low: o(0), high: o(1) },
        6 => CoreHint::Uint256DivMod {
            dividend0: a(0), dividend1: a(1), divisor0: a(2), divisor1: a(3),
            quotient0: o(0), quotient1: o(1), remainder0: o(2), remainder1: o(3),
        },
        7 => CoreHint::Uint512DivModByUint256 {
            dividend0: a(0), dividend1: a(1), dividend2: a(2), dividend3: a(3),
            divisor0: a(4), divisor1: a(5),
            quotient0: o(0), quotient1: o(1), quotient2: o(2), quotient3: o(3),
            remainder0: o(4), remainder1: o(5),
        },
        10 => CoreHint::SquareRoot { value: a(0), dst: o(0) },
        11 => CoreHint::Uint256SquareRoot {
            value_low: a(0), value_high: a(1), sqrt0: o(0), sqrt1: o(1),
            remainder_low: o(2), remainder_high: o(3), sqrt_mul_2_minus_remainder_ge_u128: o(4),
        },
        12 => CoreHint::TestLessThanOrEqualAddress { lhs: a(0), rhs: a(1), dst: o(0) },
        13 => CoreHint::FieldSqrt { val: a(0), sqrt: o(0) },
        14 => CoreHint::AssertLeFindSmallArcs { range_check_ptr: a(0), a: a(1), b: a(2) },
        15 => CoreHint::AssertLeIsFirstArcExcluded { skip_exclude_a_flag: o(0) },
        16 => CoreHint::AssertLeIsSecondArcExcluded { skip_exclude_b_minus_a: o(0) },
        17 => CoreHint::AllocConstantSize { size: a(0), dst: o(0) },
        18 => CoreHint::AllocFelt252Dict { segment_arena_ptr: a(0) },
        19 => CoreHint::Felt252DictEntryInit { dict_ptr: a(0), key: a(1) },
        20 => CoreHint::Felt252DictEntryUpdate { dict_ptr: a(0), value: a(1) },
        21 => CoreHint::GetSegmentArenaIndex { dict_end_ptr: a(0), dict_index: o(0) },
        22 => CoreHint::InitSquashData {
            dict_accesses: a(0), ptr_diff: a(1), n_accesses: a(2), big_keys: o(0), first_key: o(1),
        },
        23 => CoreHint::GetCurrentAccessIndex { range_check_ptr: a(0) },
        24 => CoreHint::ShouldSkipSquashLoop { should_skip_loop: o(0) },
        25 => CoreHint::GetCurrentAccessDelta { index_delta_minus1: o(0) },
        26 => CoreHint::ShouldContinueSquashLoop { should_continue: o(0) },
        27 => CoreHint::GetNextDictKey { next_key: o(0) },
        28 => CoreHint::U256InvModN {
            b0: a(0), b1: a(1), n0: a(2), n1: a(3), g0_or_no_inv: o(0), g1_option: o(1),
            s_or_r0: o(2), s_or_r1: o(3), t_or_k0: o(4), t_or_k1: o(5),
        },
        29 => CoreHint::EvalCircuit {
            n_add_mods: a(0), add_mod_builtin: a(1), n_mul_mods: a(2), mul_mod_builtin: a(3),
        },
        38 => CoreHint::DebugPrint { start: a(0), end: a(1) },
        old => return CoreHintBase::Deprecated(match old {
            31 => DeprecatedHint::Felt252DictRead { dict_ptr: a(0), key: a(1), value_dst: o(0) },
            32 => DeprecatedHint::Felt252DictWrite { dict_ptr: a(0), key: a(1), value: a(2) },
            33 => DeprecatedHint::AssertCurrentAccessIndicesIsEmpty,
            34 => DeprecatedHint::AssertAllAccessesUsed { n_used_accesses: o(0) },
            35 => DeprecatedHint::AssertAllKeysUsed,
            36 => DeprecatedHint::AssertLeAssertThirdArcExcluded,
            37 => DeprecatedHint::AssertLtAssertValidInput { a: a(0), b: a(1) },
            kind => panic!("no hint {kind}: add it here"),
        }),
    };
    CoreHintBase::Core(core)
}

/// [fp+n] or [[fp+n]+m] as the loader of a class resolves it.
fn reference(text: &str) -> HintReference {
    let (at, more) = match text.strip_prefix("[[fp") {
        None => (offset(&text[3..]).0, None),
        Some(inner) => {
            let (n, rest) = offset(inner);
            (n, Some(offset(rest).0))
        }
    };
    HintReference {
        offset1: OffsetValue::Reference(VmRegister::FP, at, more.is_some(), true),
        offset2: OffsetValue::Value(more.unwrap_or(0)),
        inner_dereference: false,
        outer_dereference: true,
        ap_tracking_data: None,
        cairo_type: None,
    }
}

fn next_cell(mut r: HintReference) -> HintReference {
    match (&mut r.offset1, &mut r.offset2) {
        (OffsetValue::Reference(_, _, true, _), OffsetValue::Value(n)) => *n += 1,
        (OffsetValue::Reference(_, n, _, _), _) => *n += 1,
        _ => unreachable!(),
    }
    r
}

fn old_hint(old: &Old, words: &[&str], variant: usize) -> HintProcessorData {
    let texts = &old.texts[words[0]];
    let (code, names) = &texts[variant % texts.len()];
    let mut references: Vec<_> = words[1..].iter().map(|w| reference(w)).collect();
    if words[0] == "SIGNED_DIVREM" {
        references.push(next_cell(references[3].clone()));
    }
    assert_eq!(names.len(), references.len(), "{}", words[0]);
    let mut data = HintProcessorData::new_default(code.clone(), names.iter().cloned().zip(references).collect());
    data.constants = old.constants.get(words[0]).cloned().unwrap_or_default();
    data
}

fn value(text: &str) -> MaybeRelocatable {
    match text.split_once(':') {
        Some((seg, off)) => Relocatable::from((seg.parse().unwrap(), off.parse().unwrap())).into(),
        None => felt(text).into(),
    }
}

fn address(text: &str) -> Relocatable {
    value(text).get_relocatable().unwrap()
}

fn machine(kinds: &[&str]) -> VirtualMachine {
    let name = |kind: &str| match kind {
        "OUTPUT" => BuiltinName::output,
        "RANGE128" => BuiltinName::range_check,
        "RANGE96" => BuiltinName::range_check96,
        "BITWISE" => BuiltinName::bitwise,
        "PEDERSEN" => BuiltinName::pedersen,
        "POSEIDON" => BuiltinName::poseidon,
        "EC_OP" => BuiltinName::ec_op,
        "KECCAK" => BuiltinName::keccak,
        "ECDSA" => BuiltinName::ecdsa,
        "ADD_MOD" => BuiltinName::add_mod,
        "MUL_MOD" => BuiltinName::mul_mod,
        _ => panic!("no builtin {kind}: add it here"),
    };
    let plain = |kind: &str| kind == "NONE" || kind == "ARENA";
    let names = kinds.iter().filter(|k| !plain(k)).map(|k| name(k)).collect();
    let program = Program::new(names, vec![], Some(0), Default::default(), Default::default(), Default::default(), vec![], None);
    let layout = CairoLayout::new(LayoutName::plain, None).unwrap();
    let config = CairoRunConfig::new(layout, false, false, RunnerMode::ExecutionMode, 0).unwrap();
    let mut runner = CairoRunner::new(&program.unwrap(), &config);
    runner.initialize_program_builtins().unwrap();
    let mut vm = runner.vm;
    let mut runners = std::mem::take(&mut vm.builtin_runners).into_iter();
    vm.add_memory_segment();
    vm.add_memory_segment();
    for kind in kinds {
        if plain(kind) {
            vm.add_memory_segment();
            continue;
        }
        let mut runner = runners.next().unwrap();
        runner.initialize_segments(&mut vm.segments);
        runner.add_validation_rule(&mut vm.segments.memory);
        vm.builtin_runners.push(runner);
    }
    vm.add_memory_segment();
    vm.add_memory_segment();
    vm
}

/// Each segment of a builtin as the runner checks it at the end: where it stops.
fn check(vm: &VirtualMachine) -> Option<String> {
    let mut stops = String::new();
    for runner in &vm.builtin_runners {
        let seg = runner.base();
        runner.run_security_checks(vm).ok()?;
        for i in 0..vm.get_segment_used_size(seg)? {
            vm.verify_auto_deductions_for_addr((seg as isize, i).into(), runner).ok()?;
        }
        // The output has no instances: every cell counts, as in final_stack.
        let used = match runner.name() {
            BuiltinName::output => runner.get_used_cells(&vm.segments).ok()?,
            _ => runner.get_used_instances(&vm.segments).ok()? * runner.cells_per_instance() as usize,
        };
        stops += &format!(" {used}");
    }
    Some(stops)
}

fn refuses(action: impl FnOnce() -> bool) -> bool {
    !catch_unwind(AssertUnwindSafe(action)).unwrap_or(false)
}

fn answer(old: &Old, question: &str, variant: usize) -> String {
    let (kinds, rest) = question.split_once('\n').unwrap();
    let kinds: Vec<&str> = kinds.split_whitespace().filter(|_| kinds.trim() != "NONE").collect();
    let mut vm = machine(&kinds);
    let mut given = BTreeMap::new();
    let mut hints: Vec<(usize, Vec<&str>)> = vec![];
    let mut end: Vec<&str> = vec![];
    let mut moves = vec![];
    for line in rest.lines() {
        let words: Vec<&str> = line.split_whitespace().collect();
        match words[0] {
            "code" => for (i, word) in words[1..].iter().enumerate() {
                vm.insert_value((0, i).into(), felt(word)).unwrap();
            },
            "move" => {
                vm.add_temporary_segment();
                moves.push(value(words[1]));
            }
            "cell" => {
                vm.insert_value(address(words[1]), value(words[2])).unwrap();
                given.insert(address(words[1]), ());
            }
            "old" | "new" => hints.push((words[1].parse().unwrap(), [&words[..1], &words[2..]].concat())),
            _ => end = words,
        }
    }
    let number = |i: usize| end[i].parse::<usize>().unwrap();
    vm.set_ap(number(2));
    vm.set_fp(number(3));
    let mut scopes = ExecutionScopes::new();
    let mut processor = BuiltinHintProcessor::new_empty();
    for done in 0..number(1) {
        let pc = vm.get_pc().offset;
        for (_, words) in hints.iter().filter(|(at, _)| *at == pc) {
            if refuses(|| if words[0] == "old" {
                let data: Box<dyn std::any::Any> = Box::new(old_hint(old, &words[1..], variant));
                let result = processor.execute_hint(&mut vm, &mut scopes, &data);
                if let Err(error) = &result {
                    assert!(!error.to_string().starts_with("Unknown Hint"), "{words:?}");
                }
                result.is_ok()
            } else {
                hints::execute_core_hint_base(&mut vm, &mut scopes, &new_hint(&words[1..]), true).is_ok()
            }) {
                return format!("hint {done} fails");
            }
        }
        if refuses(|| vm.step_instruction().is_ok()) {
            return format!("step {done} fails");
        }
    }
    for (i, to) in moves.iter().enumerate() {
        vm.add_relocation_rule(Relocatable::from((-1 - i as isize, 0)), to.clone()).unwrap();
    }
    if refuses(|| vm.segments.memory.relocate_memory().is_ok()) {
        return "move fails".into();
    }
    vm.compute_segments_effective_sizes();
    // Not what the question says, unless it has moved.
    let known = |at: &Relocatable| moves.is_empty() && given.contains_key(at);
    let mut out = String::from("ok");
    for seg in 1..vm.segments.num_segments() {
        for i in 0..vm.get_segment_used_size(seg).unwrap() {
            let at = Relocatable::from((seg as isize, i));
            match vm.get_maybe(&at) {
                Some(MaybeRelocatable::Int(x)) if !known(&at) => out += &format!(" {seg}:{i}={x:#x}"),
                Some(MaybeRelocatable::RelocatableValue(p)) if !known(&at) => {
                    out += &format!(" {seg}:{i}={}:{}", p.segment_index, p.offset)
                }
                _ => (),
            }
        }
    }
    if end[0] == "regs" {
        out += &format!(" regs {} {} {}", vm.get_pc(), vm.get_ap().offset, vm.get_fp().offset);
    }
    if end[0] == "check" {
        let mut stops = None;
        let refused = refuses(|| { stops = check(&vm); stops.is_some() });
        out += &if refused { " check fails".into() } else { format!(" stops{}", stops.unwrap()) };
    }
    out
}

fn main() {
    if std::env::var_os("SHOW_ERRORS").is_none() {
        std::panic::set_hook(Box::new(|_| ()));
    }
    let old = old();
    let mut input = String::new();
    std::io::stdin().read_to_string(&mut input).unwrap();
    for question in input.split("case ").skip(1) {
        let first = answer(&old, question, 0);
        // Texts of one kind have to mean the same.
        for variant in 1..3 {
            assert_eq!(first, answer(&old, question, variant), "{question}");
        }
        println!("{first}");
    }
}
