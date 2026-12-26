//! The stock Rust VM behind five C functions. diff.c runs a program here
//! and in the C VM and compares every step.
//!
//! The C VM differs by design in the ways listed here. Each row is an exact
//! rule in this file or in diff.c, never a loose comparison.
//!
//! | The C VM                                  | Because                         |
//! |-------------------------------------------|---------------------------------|
//! | refuses a hint operand wider than its     | compiled code never passes them |
//! | type (128 bits), a zero scalar of         | and an early error names the    |
//! | LinearSplit, a zero modulus of            | hint that is wrong              |
//! | U256InvModN, and an EvalCircuit with      |                                 |
//! | words over 96 bits, a modulus below 2 or  |                                 |
//! | gates that never get their inputs         |                                 |
//! | takes the points of RandomEcPoint as input | a run must be repeatable       |
//! | has a host that echoes for SystemCall     | the protocol is not the VM's    |
//! | stops when a reserved capacity is full    | it allocates nothing in a run   |
//! | names an error differently                | codes replace error types       |
//!
//! For the first row `refused_operand` makes this side refuse as well. For
//! the third, diff.c compares all steps before the capacity is full.
use std::alloc::{GlobalAlloc, Layout, System};
use std::collections::HashSet;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice::from_raw_parts;

use cairo_lang_casm::hints::{CoreHint, CoreHintBase, DeprecatedHint};
use cairo_lang_casm::operand::{
    BinOpOperand, CellRef, DerefOrImmediate, Operation, Register, ResOperand,
};
use cairo_lang_utils::bigint::BigIntAsHex;
use cairo_vm::types::builtin_name::BuiltinName;
use cairo_vm::types::exec_scope::ExecutionScopes;
use cairo_vm::types::layout::CairoLayout;
use cairo_vm::types::layout_name::LayoutName;
use cairo_vm::types::program::Program;
use cairo_vm::types::relocatable::{MaybeRelocatable, Relocatable};
use cairo_vm::vm::runners::cairo_runner::{CairoRunConfig, CairoRunner, RunnerMode};
use cairo_vm::vm::vm_core::VirtualMachine;
use cairo_vm::Felt252;
use num_bigint::{BigInt, Sign};
use num_traits::ToPrimitive;

mod circuit;
#[cfg(test)]
mod classes;
mod dict_manager;
mod hints;

/// Keep a run small, so that many fit on one machine. No generated program
/// needs a block of this size. A refused one is an error of memory, like a
/// full segment in the C VM.
struct Bounded;
#[global_allocator]
static ALLOCATOR: Bounded = Bounded;
const LARGEST: usize = 1 << 26;

unsafe impl GlobalAlloc for Bounded {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        if layout.size() > LARGEST { std::ptr::null_mut() } else { System.alloc(layout) }
    }
    unsafe fn dealloc(&self, block: *mut u8, layout: Layout) {
        System.dealloc(block, layout)
    }
    unsafe fn realloc(&self, block: *mut u8, layout: Layout, size: usize) -> *mut u8 {
        if size > LARGEST { std::ptr::null_mut() } else { System.realloc(block, layout, size) }
    }
}

// The types of cvm.h, hints.h and frame.h.
type Felt = [u64; 4];
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Addr { seg: i64, off: u64 }
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Regs { pc: Addr, ap: u64, fp: u64 }
#[repr(C)]
#[derive(Clone, Copy)]
pub union Payload { felt: Felt, ptr: Addr }
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Value { kind: i32, payload: Payload }
#[repr(C)]
pub struct Seed { at: Addr, value: Value }
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Ref { fp: i32, offset: i32 }
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Expr { kind: i32, a: Ref, b: Ref, imm: Felt }
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Hint { pc: usize, kind: i32, args: [Expr; 6], out: [Ref; 6] }

#[repr(C)]
pub struct Case {
    code: *const Felt, words: usize,
    hints: *const Hint, hint_count: usize,
    seeds: *const Seed, seed_count: usize,
    builtins: *const i32, builtin_count: usize,
    points: *const Felt, pairs: usize,
    segments: usize,
    start: Regs,
    stop: Addr,
}

pub struct Peer {
    vm: VirtualMachine,
    scopes: ExecutionScopes,
    hints: Vec<Hint>,
    points: Vec<Felt252>,
    used_points: usize,
    stop: Relocatable,
}

/// How a run ended.
#[derive(Clone, Copy)]
#[repr(i32)]
pub enum End { Budget, Stop, Rejected, Crashed }

fn felt(x: &Felt) -> Felt252 {
    let bytes: Vec<u8> = x.iter().flat_map(|limb| limb.to_le_bytes()).collect();
    Felt252::from_bytes_le_slice(&bytes)
}

fn address(a: Addr) -> Relocatable {
    Relocatable::from((a.seg as isize, a.off as usize))
}

fn cell(r: Ref) -> CellRef {
    CellRef {
        register: if r.fp != 0 { Register::FP } else { Register::AP },
        offset: r.offset.try_into().expect("a 16-bit offset"),
    }
}

fn immediate(x: &Felt) -> BigIntAsHex {
    let value = BigInt::from_biguint(Sign::Plus, felt(x).to_biguint());
    BigIntAsHex { value }
}

fn operand(x: &Expr) -> ResOperand {
    let (op, b) = match x.kind {
        0 => return ResOperand::Immediate(immediate(&x.imm)),
        1 => return ResOperand::Deref(cell(x.a)),
        2 => return ResOperand::DoubleDeref(cell(x.a), x.b.offset.try_into().unwrap()),
        3 => (Operation::Add, DerefOrImmediate::Immediate(immediate(&x.imm))),
        4 => (Operation::Mul, DerefOrImmediate::Immediate(immediate(&x.imm))),
        5 => (Operation::Add, DerefOrImmediate::Deref(cell(x.b))),
        _ => (Operation::Mul, DerefOrImmediate::Deref(cell(x.b))),
    };
    ResOperand::BinOp(BinOpOperand { op, a: cell(x.a), b })
}

/// The numbers and the order of operands are those of include/hint.def.
fn core_hint(h: &Hint) -> CoreHintBase {
    let a = |i: usize| operand(&h.args[i]);
    let o = |i: usize| cell(h.out[i]);
    let old = match h.kind {
        31 => DeprecatedHint::Felt252DictRead { dict_ptr: a(0), key: a(1), value_dst: o(0) },
        32 => DeprecatedHint::Felt252DictWrite { dict_ptr: a(0), key: a(1), value: a(2) },
        33 => DeprecatedHint::AssertCurrentAccessIndicesIsEmpty,
        34 => DeprecatedHint::AssertAllAccessesUsed { n_used_accesses: o(0) },
        35 => DeprecatedHint::AssertAllKeysUsed,
        36 => DeprecatedHint::AssertLeAssertThirdArcExcluded,
        37 => DeprecatedHint::AssertLtAssertValidInput { a: a(0), b: a(1) },
        _ => return CoreHintBase::Core(new_hint(h, a, o)),
    };
    CoreHintBase::Deprecated(old)
}

fn new_hint(h: &Hint, a: impl Fn(usize) -> ResOperand, o: impl Fn(usize) -> CellRef) -> CoreHint {
    match h.kind {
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
        kind => panic!("the generator has no hint {kind}"),
    }
}

/// First row of the table.
fn refused_operand(vm: &VirtualMachine, h: &Hint) -> bool {
    if h.kind == 29 {
        return refused_circuit(vm, h).unwrap_or(false);
    }
    let count = match h.kind { 5 | 11 => 2, 6 | 28 => 4, 7 => 6, _ => 0 };
    let values: Vec<_> = h.args[..count].iter()
        .map_while(|x| hints::get_val(vm, &operand(x)).ok()).collect();
    let zero = |x: &Felt252| *x == Felt252::ZERO;
    if h.kind == 3 {
        return hints::get_val(vm, &operand(&h.args[1])).is_ok_and(|x| zero(&x));
    }
    values.iter().any(|x| x.bits() > 128)
        || h.kind == 28 && values.len() == 4 && values[2..].iter().all(zero)
}

/// Walk the gates in the order of EvalCircuit and note which cells it fills.
/// None is an error that both sides find by themselves.
fn refused_circuit(vm: &VirtualMachine, h: &Hint) -> Option<bool> {
    let count = |i: usize| hints::get_val(vm, &operand(&h.args[i])).ok()?.to_usize();
    let base = |i: usize| hints::extract_relocatable(vm, &operand(&h.args[i])).ok();
    let field = |a: Relocatable, i: usize| vm.get_relocatable((a + i).ok()?).ok();
    let (adds, add, muls, mul) = (count(0)?, base(1)?, count(2)?, base(3)?);
    let mut filled = HashSet::new();
    // The four cells of a value: Err if one is too wide, else whether all are known.
    let known = |filled: &HashSet<Relocatable>, a: Relocatable| {
        let mut all = true;
        for i in 0..4usize {
            let at = (a + i).unwrap();
            match vm.get_maybe(&at) {
                Some(MaybeRelocatable::Int(x)) if x.bits() <= 96 => (),
                Some(_) => return Err(()),
                None => all &= filled.contains(&at),
            }
        }
        Ok(all)
    };
    let Ok(modulus_known) = known(&filled, mul) else { return Some(true) };
    let limbs: Vec<_> = (0..4usize).map_while(|i| vm.get_integer((mul + i).ok()?).ok()).collect();
    if modulus_known && *limbs[0] <= Felt252::ONE && limbs[1..].iter().all(|x| **x == Felt252::ZERO) {
        return Some(true);
    }
    let values = field(mul, 4)?;
    let offsets = [if adds == 0 { mul } else { field(add, 5)? }, field(mul, 5)?];
    let argument = |kind: usize, i: usize| {
        (values + vm.get_integer((offsets[kind] + i).ok()?).ok()?.as_ref()).ok()
    };
    let (mut next, mut product) = (0, 0);
    loop {
        // An add gate whose inputs are not known yet waits for a product.
        let is_mul = next == adds || {
            let [l, r] = [argument(0, 3 * next)?, argument(0, 3 * next + 1)?];
            let (Ok(left), Ok(right)) = (known(&filled, l), known(&filled, r)) else { return Some(true) };
            let target = match (left, right) {
                (true, true) => Some(argument(0, 3 * next + 2)?),
                (false, true) => match known(&filled, argument(0, 3 * next + 2)?) {
                    Ok(result) => result.then_some(l),
                    Err(()) => return Some(true),
                },
                _ => None,
            };
            if let Some(target) = target {
                filled.extend((0..4usize).map(|i| (target + i).unwrap()));
                next += 1;
            }
            target.is_none()
        };
        if !is_mul {
            continue;
        }
        if product == muls {
            return Some(next < adds);
        }
        let [l, r] = [argument(1, 3 * product)?, argument(1, 3 * product + 1)?];
        let (Ok(left), Ok(right)) = (known(&filled, l), known(&filled, r)) else { return Some(true) };
        if !right {
            return None;
        }
        let target = if left { argument(1, 3 * product + 2)? } else { l };
        filled.extend((0..4usize).map(|i| (target + i).unwrap()));
        product += 1;
    }
}

fn builtin_name(kind: i32) -> BuiltinName {
    match kind {
        2 => BuiltinName::range_check,
        3 => BuiltinName::range_check96,
        4 => BuiltinName::bitwise,
        5 => BuiltinName::pedersen,
        6 => BuiltinName::poseidon,
        7 => BuiltinName::ec_op,
        8 => BuiltinName::keccak,
        9 => BuiltinName::segment_arena,
        11 => BuiltinName::add_mod,
        12 => BuiltinName::mul_mod,
        _ => panic!("the generator has no builtin {kind}"),
    }
}

impl Peer {
    unsafe fn new(case: &Case) -> Self {
        let builtins = from_raw_parts(case.builtins, case.builtin_count);
        let names = builtins.iter().map(|kind| builtin_name(*kind)).collect();
        let program = Program::new(
            names, vec![], Some(0), Default::default(), Default::default(),
            Default::default(), vec![], None,
        ).unwrap();
        let layout = CairoLayout::new(LayoutName::plain, None).unwrap();
        let config = CairoRunConfig::new(layout, false, false, RunnerMode::ExecutionMode, 0).unwrap();
        let mut runner = CairoRunner::new(&program, &config);
        runner.initialize_program_builtins().unwrap();
        let mut vm = runner.vm;
        let mut runners = std::mem::take(&mut vm.builtin_runners).into_iter();
        vm.add_memory_segment();
        vm.add_memory_segment();
        for kind in builtins {
            let mut runner = runners.next().unwrap();
            if *kind == 9 {
                // The seeds hold the arena, which has no rules of its own.
                vm.add_memory_segment();
                continue;
            }
            runner.initialize_segments(&mut vm.segments);
            runner.add_validation_rule(&mut vm.segments.memory);
            vm.builtin_runners.push(runner);
        }
        for _ in 2 + builtins.len()..case.segments {
            vm.add_memory_segment();
        }
        for (i, word) in from_raw_parts(case.code, case.words).iter().enumerate() {
            vm.insert_value((0, i).into(), felt(word)).unwrap();
        }
        for seed in from_raw_parts(case.seeds, case.seed_count) {
            let value = if seed.value.kind == 1 {
                MaybeRelocatable::Int(felt(&seed.value.payload.felt))
            } else {
                MaybeRelocatable::RelocatableValue(address(seed.value.payload.ptr))
            };
            vm.insert_value(address(seed.at), value).unwrap();
        }
        vm.set_pc(address(case.start.pc));
        vm.set_ap(case.start.ap as usize);
        vm.set_fp(case.start.fp as usize);
        Peer {
            vm,
            scopes: ExecutionScopes::new(),
            hints: from_raw_parts(case.hints, case.hint_count).to_vec(),
            points: from_raw_parts(case.points, 2 * case.pairs).iter().map(felt).collect(),
            used_points: 0,
            stop: address(case.stop),
        }
    }

    fn hint(&mut self, h: &Hint) -> bool {
        if refused_operand(&self.vm, h) {
            return false;
        }
        if h.kind == 30 {
            let Some(point) = self.points.get(self.used_points..self.used_points + 2) else {
                return false;
            };
            self.used_points += 2;
            return (0..2).all(|i| {
                let at = hints::cell_ref_to_relocatable(&cell(h.out[i]), &self.vm);
                self.vm.insert_value(at, point[i]).is_ok()
            });
        }
        // As StarknetHint::SystemCall finds its pointer. The host is program_echo.
        if h.kind == 8 {
            return hints::extract_relocatable(&self.vm, &operand(&h.args[0])).is_ok_and(|at| {
                let number = self.vm.get_integer(at).map(|x| *x);
                number.is_ok_and(|x| self.vm.insert_value((at + 1_usize).unwrap(), x).is_ok())
            });
        }
        hints::execute_core_hint_base(&mut self.vm, &mut self.scopes, &core_hint(h), true).is_ok()
    }

    fn regs(&self) -> Regs {
        let pc = self.vm.get_pc();
        Regs {
            pc: Addr { seg: pc.segment_index as i64, off: pc.offset as u64 },
            ap: self.vm.get_ap().offset as u64,
            fp: self.vm.get_fp().offset as u64,
        }
    }

    fn step(&mut self) -> Option<End> {
        let pc = self.vm.get_pc();
        if pc == self.stop {
            return Some(End::Stop);
        }
        for i in 0..self.hints.len() {
            let h = self.hints[i];
            if pc != Relocatable::from((0, h.pc)) {
                continue;
            }
            // The hints of the runner refuse by an error or by a panic.
            if !catch_unwind(AssertUnwindSafe(|| self.hint(&h))).unwrap_or(false) {
                return Some(End::Rejected);
            }
        }
        match catch_unwind(AssertUnwindSafe(|| self.vm.step_instruction().is_ok())) {
            Ok(true) => None,
            Ok(false) => Some(End::Rejected),
            Err(_) => Some(End::Crashed),
        }
    }
}

/// # Safety
/// All pointers of the case are valid for their counts during this call.
#[no_mangle]
pub unsafe extern "C" fn peer_new(case: &Case) -> *mut Peer {
    std::panic::set_hook(Box::new(|_| ()));
    match catch_unwind(AssertUnwindSafe(|| Peer::new(case))) {
        Ok(peer) => Box::into_raw(Box::new(peer)),
        Err(_) => std::ptr::null_mut(),
    }
}

/// Run up to `budget` steps. `trace` receives the registers after each.
///
/// # Safety
/// `trace` has room for `budget` rows.
#[no_mangle]
pub unsafe extern "C" fn peer_run(peer: &mut Peer, budget: usize, trace: *mut Regs, done: &mut usize) -> End {
    for i in 0..budget {
        *done = i;
        if let Some(end) = peer.step() {
            return end;
        }
        *trace.add(i) = peer.regs();
    }
    *done = budget;
    End::Budget
}

#[no_mangle]
pub extern "C" fn peer_size(peer: &mut Peer, seg: usize) -> usize {
    peer.vm.compute_segments_effective_sizes();
    peer.vm.get_segment_used_size(seg).unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn peer_cell(peer: &Peer, a: Addr) -> Value {
    match peer.vm.get_maybe(&address(a)) {
        None => Value { kind: 0, payload: Payload { felt: [0; 4] } },
        Some(MaybeRelocatable::Int(x)) => {
            Value { kind: 1, payload: Payload { felt: x.to_le_digits() } }
        }
        Some(MaybeRelocatable::RelocatableValue(p)) => Value {
            kind: 2,
            payload: Payload { ptr: Addr { seg: p.segment_index as i64, off: p.offset as u64 } },
        },
    }
}

/// Check one builtin segment as the runner does at the end of a run. Give
/// the stop offset, or -1 if the segment is refused, or -2 after a panic.
#[no_mangle]
pub extern "C" fn peer_builtin(peer: &mut Peer, seg: usize) -> i64 {
    peer.vm.compute_segments_effective_sizes();
    let check = || {
        let vm = &peer.vm;
        let runner = vm.builtin_runners.iter().find(|r| r.base() == seg)?;
        runner.run_security_checks(vm).ok()?;
        for offset in 0..vm.get_segment_used_size(seg)? {
            vm.verify_auto_deductions_for_addr((seg as isize, offset).into(), runner).ok()?;
        }
        let instances = runner.get_used_instances(&vm.segments).ok()?;
        Some(instances as i64 * runner.cells_per_instance() as i64)
    };
    match catch_unwind(AssertUnwindSafe(check)) {
        Ok(stop) => stop.unwrap_or(-1),
        Err(_) => -2,
    }
}

/// # Safety
/// `peer` came from `peer_new` and is not used again.
#[no_mangle]
pub unsafe extern "C" fn peer_free(peer: *mut Peer) {
    if !peer.is_null() {
        drop(Box::from_raw(peer));
    }
}
