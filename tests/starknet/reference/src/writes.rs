//! Calls of classes that write behind the arrays that they are given. ../../writes.py makes
//! the classes and the cases. ../../../writes.c answers them for the C VM.
use crate::{address, context, old, print_felts, text};
use blockifier::{
    blockifier_versioned_constants::VersionedConstants,
    execution::{
        call_info::CallInfo,
        contract_class::{CompiledClassV0, CompiledClassV1, RunnableCompiledClass, TrackedResource},
        entry_point::{CallEntryPoint, CallType},
    },
    state::{
        cached_state::CachedState,
        errors::StateError,
        state_api::{StateReader, StateResult},
    },
};
use starknet_api::{
    block::BlockInfo,
    contract_class::{EntryPointType, SierraVersion},
    core::{ClassHash, CompiledClassHash, ContractAddress, EntryPointSelector, Nonce},
    state::StorageKey,
    transaction::fields::Calldata,
};
use starknet_types_core::felt::Felt;
use std::sync::Arc;

const BY_GAS: u64 = 0x100;
const GAS: u64 = 1_000_000_000;

/// The contracts 0x100, 0x200 and so on. Each has the class of its address.
#[derive(Clone)]
struct World(Vec<RunnableCompiledClass>);

impl StateReader for World {
    fn get_storage_at(&self, _: ContractAddress, _: StorageKey) -> StateResult<Felt> {
        Ok(Felt::ZERO)
    }
    fn get_nonce_at(&self, _: ContractAddress) -> StateResult<Nonce> {
        Ok(Nonce::default())
    }
    fn get_class_hash_at(&self, contract: ContractAddress) -> StateResult<ClassHash> {
        let there = (1..=self.0.len()).any(|i| contract == address(i as u64 * 0x100));
        Ok(ClassHash(if there { **contract } else { Felt::ZERO }))
    }
    fn get_compiled_class(&self, hash: ClassHash) -> StateResult<RunnableCompiledClass> {
        let i = (1..=self.0.len()).find(|i| hash.0 == Felt::from(*i as u64 * 0x100));
        i.map(|i| self.0[i - 1].clone()).ok_or(StateError::UndeclaredClassHash(hash))
    }
    fn get_compiled_class_hash(&self, _: ClassHash) -> StateResult<CompiledClassHash> {
        Ok(CompiledClassHash::default())
    }
}

/// One call, then the calls that it made.
fn print_calls(info: &CallInfo, rules: &VersionedConstants) {
    let failed = if info.execution.failed { "panicked" } else { "returned" };
    print!("call {:#x} {failed} gas {}", **info.call.storage_address, info.execution.gas_consumed);
    if info.tracked_resource == TrackedResource::CairoSteps {
        let mut own = info.resources.vm_resources.clone();
        for inner in &info.inner_calls {
            own -= &inner.resources.vm_resources;
        }
        own -= &rules.get_additional_os_syscall_resources(&info.syscalls_usage);
        print!(" steps {} holes {}", own.n_steps, own.n_memory_holes);
        for (name, count) in &own.filter_unused_builtins().builtin_instance_counter {
            print!(" {} {count}", name.to_str());
        }
    }
    println!();
    print_felts("result", &info.execution.retdata.0);
    for inner in &info.inner_calls {
        print_calls(inner, rules);
    }
}

/// case NAME CONTRACT SELECTOR STEPS COUNT ARGUMENTS
fn print_case(line: &str, world: &World, rules: &VersionedConstants, block: &BlockInfo) {
    println!("{line}");
    let words: Vec<&str> = line.split_whitespace().skip(2).collect();
    let felts: Vec<Felt> = words
        .iter()
        .map(|w| if w.starts_with("0x") { Felt::from_hex(w) } else { Felt::from_dec_str(w) }.unwrap())
        .collect();
    let contract = u64::from_str_radix(&words[0][2..], 16).unwrap();
    let selector = EntryPointSelector(felts[1]);
    let steps: usize = words[2].parse().unwrap();
    let by_gas = contract == BY_GAS;
    let mut gas = if by_gas { GAS } else { rules.infinite_gas_for_vm_mode() };
    let mut context = context(&old(1, false, BY_GAS, false), false, rules, block, gas);
    context.cap_remaining_steps(steps);
    let mut state = CachedState::new(world.clone());
    let call = CallEntryPoint {
        class_hash: None,
        code_address: None,
        entry_point_type: EntryPointType::External,
        entry_point_selector: selector,
        calldata: Calldata(Arc::new(felts[4..].to_vec())),
        storage_address: address(contract),
        caller_address: address(0x77u64),
        call_type: CallType::Call,
        initial_gas: gas,
    };
    let start = gas;
    let result = call.non_reverting_execute(&mut state, &mut context, &mut gas);
    if let Ok(info) = &result {
        print_calls(info, rules);
    }
    let used = context.sierra_gas_revert_tracker.get_gas_consumed().0;
    let gas = if by_gas { start - used } else { 0 };
    println!("left {gas} {}", context.n_remaining_steps());
    if let Err(error) = result {
        let text = text(error, false, ClassHash(felts[0]), contract, selector);
        let lines: Vec<&str> = text.trim_end().lines().collect();
        // Some cases are about the whole text.
        let from = if line.starts_with("case told_") { 0 } else { lines.len() - 1 };
        println!("why {}", lines[from..].join(" | "));
    }
}

/// files: the Cairo 1 class, those of Cairo 0 and the cases.
pub fn print(files: &[String], rules: &VersionedConstants, block: &BlockInfo) {
    println!("# Made by tests/starknet/reference. tests/starknet/README.md explains it.");
    let files: Vec<String> = files.iter().map(|f| std::fs::read_to_string(f).unwrap()).collect();
    let new = |major, minor| {
        let sierra = SierraVersion::new(major, minor, 0);
        RunnableCompiledClass::V1(CompiledClassV1::try_from_json_string(&files[0], sierra).unwrap())
    };
    let old = |text: &str| RunnableCompiledClass::V0(CompiledClassV0::try_from_json_string(text).unwrap());
    let (cases, classes) = files[1..].split_last().unwrap();
    let world = World([new(1, 7), new(1, 0)].into_iter().chain(classes.iter().map(|x| old(x))).collect());
    for line in cases.lines() {
        print_case(line, &world, rules, block);
    }
}
