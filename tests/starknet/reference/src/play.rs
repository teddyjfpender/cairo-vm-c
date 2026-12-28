//! Trees of calls: scripts for ../../src/play.cairo, and the whole receipt that Starknet's
//! own implementation gives for each. ../../../play.c prints the same lines for the C VM.
use crate::{address, call, context, felt, new, print_felts, text};
use blockifier::{
    blockifier_versioned_constants::VersionedConstants,
    execution::{
        call_info::{CairoPrimitiveName, CallInfo, OpcodeName},
        contract_class::{CompiledClassV1, RunnableCompiledClass, TrackedResource},
        entry_point::{CallEntryPoint, CallType, EntryPointExecutionContext},
    },
    state::{
        cached_state::CachedState,
        errors::StateError,
        state_api::{StateReader, StateResult},
    },
};
use starknet_api::{
    abi::abi_utils::selector_from_name,
    block::BlockInfo,
    contract_class::{EntryPointType, SierraVersion},
    core::{ClassHash, CompiledClassHash, ContractAddress, Nonce},
    state::StorageKey,
};
use starknet_types_core::felt::Felt;
use std::collections::BTreeSet;

/// The same class, metered by gas and by steps.
const BY_GAS: u64 = 0xc1a55;
const BY_STEPS: u64 = 0xc1a56;
/// Three contracts of the first class and one of the second.
const A: u64 = 0x100;
const B: u64 = 0x200;
const C: u64 = 0x300;
const OLD: u64 = 0x400;
const NOBODY: u64 = 0x999;
const GAS: u64 = 1_000_000_000;
const STEPS: usize = 1_000_000;

#[derive(Clone)]
struct World {
    by_gas: RunnableCompiledClass,
    by_steps: RunnableCompiledClass,
}

impl StateReader for World {
    /// Even keys have a value from the start.
    fn get_storage_at(&self, contract: ContractAddress, key: StorageKey) -> StateResult<Felt> {
        let even = key.to_bytes_be()[31] % 2 == 0;
        Ok(if contract == address(1u64) {
            **key + felt(5000u64)
        } else if even && contract <= address(OLD) {
            **key + **contract
        } else {
            Felt::ZERO
        })
    }
    fn get_nonce_at(&self, _: ContractAddress) -> StateResult<Nonce> {
        Ok(Nonce::default())
    }
    fn get_class_hash_at(&self, contract: ContractAddress) -> StateResult<ClassHash> {
        let is = |n: u64| contract == address(n);
        let class = if is(OLD) { BY_STEPS } else if is(A) || is(B) || is(C) { BY_GAS } else { 0 };
        Ok(ClassHash(felt(class)))
    }
    fn get_compiled_class(&self, hash: ClassHash) -> StateResult<RunnableCompiledClass> {
        match hash.0 {
            h if h == felt(BY_GAS) => Ok(self.by_gas.clone()),
            h if h == felt(BY_STEPS) => Ok(self.by_steps.clone()),
            _ => Err(StateError::UndeclaredClassHash(hash)),
        }
    }
    fn get_compiled_class_hash(&self, _: ClassHash) -> StateResult<CompiledClassHash> {
        Ok(CompiledClassHash::default())
    }
}

/// One request: the entry point is `play`, or `__validate__` while validating.
struct Run {
    name: String,
    contract: u64,
    validate: bool,
    gas: u64,
    steps: usize,
    script: Vec<Felt>,
}

/// One line of a script.
fn line(what: u64, arguments: &[u64]) -> Vec<Felt> {
    std::iter::once(&what).chain(arguments).map(|n| felt(*n)).collect()
}

/// A line that ends in the script of another call.
fn below(what: u64, arguments: &[u64], script: &[Vec<Felt>]) -> Vec<Felt> {
    let script = script.concat();
    [line(what, arguments), vec![felt(script.len() as u64)], script].concat()
}

fn chosen() -> Vec<Run> {
    let traces = || [line(2, &[2, 7]), line(3, &[1, 2]), line(4, &[0xe7, 2])].concat();
    let plain: Vec<(&str, Vec<Vec<Felt>>)> = vec![
        ("storage", vec![
            line(1, &[2]), line(1, &[3]), line(2, &[2, 9]), line(1, &[2]), line(2, &[2, 0x102]),
            line(2, &[3, 0]), line(2, &[4, 0]), line(1, &[2]),
        ]),
        ("events", vec![line(3, &[0, 0]), line(3, &[2, 3]), below(5, &[B], &[line(3, &[1, 1])]), line(3, &[50, 300])]),
        ("messages", vec![line(4, &[1, 0]), below(5, &[B], &[line(4, &[2, 3])]), line(4, &[3, 1])]),
        ("undone", vec![
            traces(), below(5, &[B], &[traces(), line(1, &[2]), line(0, &[1])]), line(1, &[2]), traces(),
        ]),
        ("undone_below", vec![
            below(5, &[B], &[traces(), below(5, &[C], &[traces()]), line(0, &[1])]), below(5, &[C], &[line(1, &[2])]),
        ]),
        ("library", vec![below(6, &[BY_GAS], &[line(14, &[]), traces()]), line(1, &[2])]),
        ("deploy", vec![
            below(7, &[BY_GAS, 5, 0], &[line(14, &[]), traces()]), below(7, &[BY_GAS, 6, 1], &[]),
            below(7, &[BY_STEPS, 6, 0], &[traces()]),
        ]),
        ("deploy_fails", vec![traces(), below(7, &[BY_GAS, 5, 0], &[traces(), line(10, &[34]), line(0, &[3])])]),
        ("deploy_twice", vec![below(7, &[BY_GAS, 5, 0], &[]), below(7, &[BY_GAS, 5, 0], &[])]),
        // The constructor took gas, and the transaction ends before the next syscall.
        ("deploy_then_ends", vec![below(7, &[BY_GAS, 5, 0], &[line(10, &[34])]), below(5, &[NOBODY], &[])]),
        ("classes", vec![
            line(9, &[A]), line(9, &[NOBODY]), line(8, &[BY_STEPS]), line(9, &[A]),
            below(5, &[A], &[line(14, &[])]), line(8, &[BY_GAS]), line(9, &[A]),
        ]),
        ("class_unknown", vec![traces(), line(8, &[0xdead])]),
        ("keccak", vec![line(10, &[17]), line(10, &[51]), line(10, &[0]), line(10, &[5])]),
        ("sha256", vec![line(11, &[3]), line(11, &[200])]),
        ("sha512", vec![line(12, &[3]), line(12, &[300])]),
        ("block_hash", vec![line(13, &[0]), line(13, &[1224]), line(13, &[1225]), line(13, &[1224])]),
        ("meta", vec![below(15, &[B], &[line(14, &[]), traces()]), below(15, &[B], &[line(0, &[4])])]),
        ("curve_k1", vec![line(16, &[0, 12345])]),
        ("curve_k1_odd", vec![line(16, &[1, 0])]),
        ("curve_r1", vec![line(17, &[0, 12345])]),
        ("curve_r1_odd", vec![line(17, &[1, 1])]),
        ("dictionary", vec![line(18, &[40])]),
        ("lists", vec![line(19, &[20, 500])]),
        ("builtins", vec![line(20, &[7, 8, 9, 10])]),
        ("panic", vec![traces(), line(0, &[5])]),
        ("mixed", vec![
            traces(), below(5, &[OLD], &[traces(), below(5, &[B], &[traces()])]), below(5, &[B], &[line(10, &[17])]),
        ]),
    ];
    let mut runs = vec![];
    for (name, script) in plain {
        for contract in [A, OLD] {
            let script = script.concat();
            runs.push(Run { name: name.into(), contract, validate: false, gas: GAS, steps: STEPS, script });
        }
    }
    let validated: Vec<(&str, Vec<Vec<Felt>>)> = vec![
        ("validate", vec![traces(), line(1, &[2]), below(5, &[A], &[traces()]), line(13, &[1100])]),
        ("validate_call", vec![below(5, &[B], &[])]),
        ("validate_class", vec![line(9, &[B])]),
    ];
    for (name, script) in validated {
        for contract in [A, OLD] {
            let script = script.concat();
            runs.push(Run { name: name.into(), contract, validate: true, gas: GAS, steps: STEPS, script });
        }
    }
    runs
}

/// The same numbers every time (Knuth's MMIX constants).
struct Dice(u64);

impl Dice {
    fn below(&mut self, n: u64) -> u64 {
        self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (self.0 >> 33) % n
    }
    fn one_of(&mut self, list: &[u64]) -> u64 {
        list[self.below(list.len() as u64) as usize]
    }
}

/// Up to five lines, and calls up to five deep.
fn drawn(dice: &mut Dice, depth: u64) -> Vec<Vec<Felt>> {
    let mut lines = vec![];
    for _ in 0..=dice.below(5) {
        let inner = if depth < 5 { dice.below(8) } else { 0 };
        let key = dice.below(5);
        lines.push(match inner {
            1..=3 => below(5, &[dice.one_of(&[A, B, B, C, C, OLD])], &drawn(dice, depth + 1)),
            4 => below(6, &[dice.one_of(&[BY_GAS, BY_GAS, BY_STEPS])], &drawn(dice, depth + 1)),
            5 => {
                let class = dice.one_of(&[BY_GAS, BY_GAS, BY_STEPS]);
                let at = [class, dice.below(1 << 20), dice.below(2)];
                below(7, &at, &if dice.below(2) == 0 { vec![] } else { drawn(dice, depth + 2) })
            }
            _ => match dice.below(24) {
                0..=3 => line(1, &[key]),
                4..=8 => line(2, &[key, dice.below(3)]),
                9..=11 => line(3, &[dice.below(3), dice.below(4)]),
                12..=13 => line(4, &[dice.below(100), dice.below(3)]),
                14 => line(8, &[dice.one_of(&[BY_GAS, BY_STEPS])]),
                15 => line(9, &[dice.one_of(&[A, B, C, OLD, NOBODY])]),
                16 => line(10, &[dice.one_of(&[0, 5, 17, 34])]),
                17 => line(11, &[dice.below(150)]),
                18 => line(12, &[dice.below(150)]),
                19 => line(13, &[dice.one_of(&[0, 7, 1224, 1225])]),
                20 => below(15, &[dice.one_of(&[A, B, C])], &drawn(dice, depth + 2)),
                21 => line(18, &[dice.below(6)]),
                22 => line(14, &[]),
                _ => line(0, &[dice.below(100)]),
            },
        });
    }
    lines
}

fn random(count: u64, seed: u64) -> Vec<Run> {
    let mut dice = Dice(seed);
    (0..count)
        .map(|i| Run {
            name: format!("random_{i}"),
            contract: dice.one_of(&[A, A, OLD]),
            validate: false,
            gas: if dice.below(4) == 0 { 200_000 + dice.below(3_000_000) } else { GAS },
            steps: if dice.below(4) == 0 { 300 + dice.below(12_000) as usize } else { STEPS },
            script: drawn(&mut dice, 1).concat(),
        })
        .collect()
}

/// In the order of CvmSys.
const SYSCALLS: [&str; 25] = [
    "CallContract", "Deploy", "EmitEvent", "GetBlockHash", "GetClassHashAt", "GetExecutionInfo",
    "Keccak", "LibraryCall", "MetaTxV0", "ReplaceClass", "Secp256k1Add", "Secp256k1GetPointFromX",
    "Secp256k1GetXy", "Secp256k1Mul", "Secp256k1New", "Secp256r1Add", "Secp256r1GetPointFromX",
    "Secp256r1GetXy", "Secp256r1Mul", "Secp256r1New", "SendMessageToL1", "Sha256ProcessBlock",
    "Sha512ProcessBlock", "StorageRead", "StorageWrite",
];

/// One call, then the calls that it made. dropped: the outermost call failed. Blockifier
/// clears the events and messages of a failed inner call, but leaves them in a failed
/// outermost one, whose record no transaction uses.
fn print_calls(
    info: &CallInfo, parent: Option<usize>, next: &mut usize, dropped: bool, rules: &VersionedConstants,
) {
    let index = *next;
    *next += 1;
    let c = &info.call;
    let by_steps = info.tracked_resource == TrackedResource::CairoSteps;
    let kind = match c.entry_point_type {
        EntryPointType::External => 1,
        EntryPointType::Constructor => 2,
        EntryPointType::L1Handler => 3,
    };
    println!(
        "call {index} parent {} kind {kind} library {} by_steps {}",
        parent.map_or("none".into(), |p| p.to_string()),
        u8::from(c.call_type == CallType::Delegate),
        u8::from(by_steps),
    );
    println!("class {:#x}", c.class_hash.unwrap().0);
    println!("contract {:#x}", **c.storage_address);
    println!("caller {:#x}", **c.caller_address);
    println!("selector {:#x}", c.entry_point_selector.0);
    println!("arguments {}", c.calldata.0.len());
    println!("failed {}", u8::from(info.execution.failed));
    println!("gas {} {}", c.initial_gas, info.execution.gas_consumed);
    print_felts("result", &info.execution.retdata.0);
    for e in info.execution.events.iter().filter(|_| !dropped) {
        println!("event {}", e.order);
        print_felts("keys", &e.event.keys.iter().map(|k| k.0).collect::<Vec<_>>());
        print_felts("data", &e.event.data.0);
    }
    for m in info.execution.l2_to_l1_messages.iter().filter(|_| !dropped) {
        println!("message {} {:#x}", m.order, Felt::from(m.message.to_address));
        print_felts("payload", &m.message.payload.0);
    }
    let seen = &info.storage_access_tracker;
    let sorted = |list: BTreeSet<Felt>| list.into_iter().collect::<Vec<_>>();
    print_felts("read", &seen.storage_read_values);
    print_felts("slots", &sorted(seen.accessed_storage_keys.iter().map(|k| ***k).collect()));
    print_felts("read_classes", &seen.read_class_hash_values.iter().map(|h| h.0).collect::<Vec<_>>());
    print_felts("contracts", &sorted(seen.accessed_contract_addresses.iter().map(|a| ***a).collect()));
    print_felts("read_blocks", &seen.read_block_hash_values.iter().map(|h| h.0).collect::<Vec<_>>());
    print_felts("blocks", &sorted(seen.accessed_blocks.iter().map(|n| felt(n.0)).collect()));
    let mut usage: Vec<_> = info
        .syscalls_usage
        .iter()
        .map(|(name, usage)| {
            let name = format!("{name:?}");
            (SYSCALLS.iter().position(|s| *s == name).expect(&name), usage)
        })
        .collect();
    usage.sort_by_key(|(sys, _)| *sys);
    for (sys, usage) in usage {
        println!("syscall {} {} {}", SYSCALLS[sys], usage.call_count, usage.linear_factor);
    }
    // Without what the OS needs for the syscalls.
    let os = rules.get_additional_os_syscall_resources(&info.syscalls_usage);
    for (name, count) in &info.builtin_counters {
        let (name, count) = match name {
            CairoPrimitiveName::Builtin(name) => {
                (name.to_str(), count - os.builtin_instance_counter.get(name).unwrap_or(&0))
            }
            CairoPrimitiveName::Opcode(OpcodeName::blake) => ("blake", *count),
        };
        if count > 0 {
            println!("builtin {name} {count}");
        }
    }
    if by_steps {
        let mut own = info.resources.vm_resources.clone();
        for inner in &info.inner_calls {
            own -= &inner.resources.vm_resources;
        }
        own -= &os;
        println!("steps {} {}", own.n_steps, own.n_memory_holes);
    }
    for inner in &info.inner_calls {
        print_calls(inner, Some(index), next, dropped, rules);
    }
}

/// The outermost call, what it needs to run, and the gas that it has.
fn prepare(
    run: &Run, world: &World, rules: &VersionedConstants, block: &BlockInfo,
) -> (CallEntryPoint, CachedState<World>, EntryPointExecutionContext, u64) {
    let gas = if run.contract == OLD { rules.infinite_gas_for_vm_mode() } else { run.gas };
    let data = [vec![felt(run.script.len() as u64)], run.script.clone()].concat();
    let mut context = context(&new(false, A, false), run.validate, rules, block, gas);
    context.cap_remaining_steps(run.steps);
    let call = call(EntryPointType::External, entry(run), data, run.contract, 0x77, gas);
    (call, CachedState::new(world.clone()), context, gas)
}

fn entry(run: &Run) -> &'static str {
    if run.validate { "__validate__" } else { "play" }
}

/// The least gas, or the fewest steps, with which some of the chosen runs return, and one less.
fn tight(world: &World, rules: &VersionedConstants, block: &BlockInfo) -> Vec<Run> {
    let names = [
        "storage", "messages", "undone", "library", "deploy", "classes", "keccak", "sha256", "block_hash", "meta",
        "dictionary", "builtins",
    ];
    let mut runs = vec![];
    for run in chosen().into_iter().filter(|r| names.contains(&r.name.as_str())) {
        let by_steps = run.contract == OLD;
        let with = |n: u64, end: &str| Run {
            name: format!("{}_{end}", run.name),
            contract: run.contract,
            validate: false,
            gas: if by_steps { GAS } else { n },
            steps: if by_steps { n as usize } else { STEPS },
            script: run.script.clone(),
        };
        let returns = |n: u64| {
            let (call, mut state, mut context, mut left) = prepare(&with(n, ""), world, rules, block);
            call.execute(&mut state, &mut context, &mut left).is_ok_and(|info| !info.execution.failed)
        };
        let (mut short, mut enough) = (0, if by_steps { STEPS as u64 } else { GAS });
        while enough - short > 1 {
            let n = (short + enough) / 2;
            *(if returns(n) { &mut enough } else { &mut short }) = n;
        }
        runs.extend([with(enough, "least"), with(short, "short")]);
    }
    runs
}

fn print_run(run: &Run, world: &World, rules: &VersionedConstants, block: &BlockInfo) {
    println!("run {} {:#x} {} {} {}", run.name, run.contract, 1 + u8::from(run.validate), run.gas, run.steps);
    print_felts("script", &run.script);
    let by_steps = run.contract == OLD;
    let (call, mut state, mut context, mut left) = prepare(run, world, rules, block);
    let result = call.execute(&mut state, &mut context, &mut left);
    // What the host of the C VM has to answer about curves: each point of the result,
    // a flag and four halves.
    if let (16 | 17, Ok(info)) = (run.script[0].to_bytes_be()[31], &result) {
        print_felts("points", &info.execution.retdata.0[1..]);
    }
    match &result {
        Ok(info) => {
            println!("outcome {}", if info.execution.failed { "panicked" } else { "returned" });
            print_calls(info, None, &mut 0, info.execution.failed, rules);
            if !info.execution.failed {
                let changes = state.to_state_diff().unwrap().state_maps;
                let mut lines: Vec<_> = changes
                    .storage
                    .iter()
                    .map(|((at, key), value)| (**at, ***key, *value))
                    .collect();
                lines.sort_by_key(|(at, key, _)| (**at, *key));
                for (at, key, value) in lines {
                    println!("storage {:#x} {key:#x} {value:#x}", *at);
                }
                let mut lines: Vec<_> = changes.class_hashes.iter().map(|(at, h)| (***at, h.0)).collect();
                lines.sort();
                for (at, class) in lines {
                    println!("class_of {at:#x} {class:#x}");
                }
            }
        }
        Err(_) => println!("outcome ended"),
    }
    // As a transaction runs it: what is left for the fee, and the text.
    let (call, mut state, mut context, mut left) = prepare(run, world, rules, block);
    let gas = left;
    let result = call.non_reverting_execute(&mut state, &mut context, &mut left);
    if by_steps {
        println!("left {}", context.n_remaining_steps());
    } else {
        let used = context.sierra_gas_revert_tracker.get_gas_consumed().0;
        println!("left {} {}", gas - used, context.n_remaining_steps());
    }
    if let Err(error) = result {
        let class = ClassHash(felt(if by_steps { BY_STEPS } else { BY_GAS }));
        let text = text(error, run.validate, class, run.contract, selector_from_name(entry(run)));
        println!("text {}\n{text}", text.len());
    }
}

/// Calls that use all the gas, or all the steps, that Starknet gives to a transaction,
/// and one with long arrays and dictionaries.
fn large(rules: &VersionedConstants) -> Vec<Run> {
    const ON: u64 = 100_000_000; // until nothing is left
    let scripts = [
        ("large_pedersen", vec![line(20, &[ON, 0, 0, 0])]),
        ("large_poseidon", vec![line(20, &[0, ON, 0, 0])]),
        ("large_blake", vec![line(20, &[0, 0, 8000, ON])]),
        ("large_bitwise", vec![line(20, &[0, 0, 0, ON])]),
        ("large_lists", vec![line(18, &[20_000]), line(19, &[500, 60_000]), line(12, &[5000])]),
    ];
    let gas = rules.os_constants.execute_max_sierra_gas.0;
    let mut runs = vec![];
    for (name, script) in scripts {
        for contract in [A, OLD] {
            let script = script.concat();
            runs.push(Run { name: name.into(), contract, validate: false, gas, steps: 10_000_000, script });
        }
    }
    runs
}

/// The chosen runs and count random ones, of which another seed gives other ones. Or
/// the large ones, if count is 0.
pub fn print(class: &str, count: u64, seed: u64, rules: &VersionedConstants, block: &BlockInfo) {
    println!("# Made by tests/starknet/reference. tests/starknet/README.md explains it.");
    let compiled = |sierra| {
        RunnableCompiledClass::V1(CompiledClassV1::try_from_json_string(class, sierra).unwrap())
    };
    let world = World {
        by_gas: compiled(SierraVersion::new(1, 7, 0)),
        by_steps: compiled(SierraVersion::new(1, 0, 0)),
    };
    let runs = if count == 0 {
        large(rules)
    } else {
        chosen().into_iter().chain(tight(&world, rules, block)).chain(random(count, seed)).collect()
    };
    for run in &runs {
        print_run(run, &world, rules, block);
    }
}
