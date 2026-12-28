//! What Starknet's own implementation says about the contract in ../src: the
//! prices of two rule tables, and for each case what the contract is shown and
//! what it costs. ../../starknet.c reads the output and runs the same cases.
use blockifier::{
    blockifier_versioned_constants::{SyscallGasCost, VersionedConstants},
    bouncer::BouncerConfig,
    context::{BlockContext, ChainInfo, FeeTokenAddresses, TransactionContext},
    execution::{
        call_info::CallInfo,
        common_hints::ExecutionMode,
        contract_class::{CompiledClassV1, RunnableCompiledClass},
        entry_point::{
            CallEntryPoint, CallType, EntryPointExecutionContext, EntryPointExecutionResult,
            SierraGasRevertTracker,
        },
        errors::AnnotatedEntryPointExecutionError,
        stack_trace::gen_tx_execution_error_trace,
    },
    state::{cached_state::CachedState, errors::StateError, state_api::{StateReader, StateResult}},
    transaction::{
        errors::TransactionExecutionError,
        objects::{
            CommonAccountFields, CurrentTransactionInfo, DeprecatedTransactionInfo, TransactionInfo,
        },
    },
};
use starknet_api::{
    abi::abi_utils::selector_from_name,
    block::{BlockInfo, BlockNumber, BlockTimestamp, StarknetVersion},
    contract_class::{EntryPointType, SierraVersion},
    core::{ChainId, ClassHash, CompiledClassHash, ContractAddress, EntryPointSelector, Nonce},
    data_availability::DataAvailabilityMode,
    execution_resources::GasAmount,
    state::StorageKey,
    transaction::{
        fields::{
            AccountDeploymentData, AllResourceBounds, Calldata, Fee, PaymasterData, ProofFacts,
            ResourceBounds, Tip, TransactionSignature, ValidResourceBounds,
        },
        TransactionHash, TransactionVersion,
    },
    versioned_constants_logic::VersionedConstantsTrait,
};
use starknet_types_core::felt::Felt;
use std::{collections::HashMap, sync::Arc};

mod play;
mod writes;

const CLASS: u64 = 0xc1a55;
const CONTRACT: u64 = 0x100;
const OTHER: u64 = 0x200;
/// Accounts of the classes that Starknet shows another transaction.
const BOUND: u64 = 0x300;
const DATA_GAS: u64 = 0x400;
const GAS: u64 = 1_000_000_000;

fn felt(n: impl Into<Felt>) -> Felt {
    n.into()
}

fn address(n: impl Into<Felt>) -> ContractAddress {
    ContractAddress::try_from(n.into()).unwrap()
}

/// A state with four contracts of the one class, and the hashes of old blocks.
struct World {
    classes: HashMap<ClassHash, RunnableCompiledClass>,
    contracts: HashMap<ContractAddress, ClassHash>,
}

impl StateReader for World {
    fn get_storage_at(&self, contract: ContractAddress, key: StorageKey) -> StateResult<Felt> {
        let blocks = contract == address(1u64);
        Ok(if blocks { **key + felt(5000u64) } else { Felt::ZERO })
    }
    fn get_nonce_at(&self, _: ContractAddress) -> StateResult<Nonce> {
        Ok(Nonce::default())
    }
    fn get_class_hash_at(&self, contract: ContractAddress) -> StateResult<ClassHash> {
        Ok(self.contracts.get(&contract).copied().unwrap_or_default())
    }
    fn get_compiled_class(&self, hash: ClassHash) -> StateResult<RunnableCompiledClass> {
        self.classes.get(&hash).cloned().ok_or(StateError::UndeclaredClassHash(hash))
    }
    fn get_compiled_class_hash(&self, _: ClassHash) -> StateResult<CompiledClassHash> {
        Ok(CompiledClassHash::default())
    }
}

fn world(rules: &VersionedConstants, by_gas: bool) -> World {
    let casm = std::fs::read_to_string(std::env::args().nth(1).expect("class file")).unwrap();
    // A class compiled before Sierra 1.7 is metered by steps.
    let sierra = if by_gas { SierraVersion::new(1, 7, 0) } else { SierraVersion::new(1, 0, 0) };
    let class = RunnableCompiledClass::V1(
        CompiledClassV1::try_from_json_string(&casm, sierra).unwrap(),
    );
    // Versions before 0.13.5 have no such accounts.
    let first = |list: &[ClassHash]| list.first().copied().unwrap_or(ClassHash(felt(CLASS)));
    let hashes = [
        ClassHash(felt(CLASS)),
        first(&rules.os_constants.v1_bound_accounts_cairo1),
        first(&rules.os_constants.data_gas_accounts),
    ];
    World {
        classes: hashes.iter().map(|h| (*h, class.clone())).collect(),
        contracts: [(CONTRACT, 0), (OTHER, 0), (BOUND, 1), (DATA_GAS, 2)]
            .map(|(at, class)| (address(at), hashes[class]))
            .into(),
    }
}

/// The published rules of a version with some changes.
fn changed(
    version: StarknetVersion, change: impl Fn(&mut serde_json::Value),
) -> VersionedConstants {
    let mut raw: serde_json::Value =
        serde_json::from_str(VersionedConstants::json_str(&version).unwrap()).unwrap();
    change(&mut raw);
    let file = std::env::temp_dir().join(format!("rules-{}.json", std::process::id()));
    std::fs::write(&file, raw.to_string()).unwrap();
    let rules = VersionedConstants::from_path(&file).unwrap();
    std::fs::remove_file(file).unwrap();
    rules
}

/// Another prime for every price.
fn primes(raw: &mut serde_json::Value) {
    let mut prime = (20_000u64..).filter(|n| (2..200).all(|d| n % d != 0));
    let constants = &mut raw["os_constants"];
    for name in ["pedersen", "bitwise", "ecop", "poseidon", "add_mod", "mul_mod", "blake"] {
        constants["builtin_gas_costs"][name] = prime.next().unwrap().into();
    }
    let costs = raw["os_resources"]["execute_syscalls"]
        .as_object()
        .unwrap()
        .keys()
        .map(|name| (name.clone(), prime.next().unwrap().into()))
        .collect();
    raw["os_constants"]["syscall_gas_costs"] = serde_json::Value::Object(costs);
}

/// Starknet metered nothing by gas before 0.13.4. Here it does, so that the
/// prices show, of which most were zero. It also had no result for a call that
/// fails. Here it has, so that the failure shows.
fn by_gas(raw: &mut serde_json::Value) {
    raw["enable_reverts"] = true.into();
    raw["min_sierra_version_for_sierra_gas"] = "1.7.0".into();
}

/// Every version that Blockifier has rules for.
const VERSIONS: [(&str, StarknetVersion); 15] = [
    ("starknet_0_13_0", StarknetVersion::V0_13_0),
    ("starknet_0_13_1", StarknetVersion::V0_13_1),
    ("starknet_0_13_1_1", StarknetVersion::V0_13_1_1),
    ("starknet_0_13_2", StarknetVersion::V0_13_2),
    ("starknet_0_13_2_1", StarknetVersion::V0_13_2_1),
    ("starknet_0_13_3", StarknetVersion::V0_13_3),
    ("starknet_0_13_4", StarknetVersion::V0_13_4),
    ("starknet_0_13_5", StarknetVersion::V0_13_5),
    ("starknet_0_13_6", StarknetVersion::V0_13_6),
    ("starknet_0_14_0", StarknetVersion::V0_14_0),
    ("starknet_0_14_1", StarknetVersion::V0_14_1),
    ("starknet_0_14_2", StarknetVersion::V0_14_2),
    ("starknet_0_14_3", StarknetVersion::V0_14_3),
    ("starknet_0_14_4", StarknetVersion::V0_14_4),
    ("starknet_0_14_5", StarknetVersion::V0_14_5),
];

fn print_rules(rules: &VersionedConstants) {
    let costs = &rules.os_constants.gas_costs;
    let s = &costs.syscalls;
    let price = |name: &str, cost: &SyscallGasCost, item: u64| {
        println!("syscall {name} {} {item}", cost.get_syscall_cost(0));
    };
    let two = |name: &str, cost: &SyscallGasCost| price(name, cost, cost.linear_syscall_cost());
    two("CallContract", &s.call_contract);
    two("Deploy", &s.deploy);
    two("EmitEvent", &s.emit_event);
    two("GetBlockHash", &s.get_block_hash);
    two("GetClassHashAt", &s.get_class_hash_at);
    two("GetExecutionInfo", &s.get_execution_info);
    price("Keccak", &s.keccak, s.keccak_round.get_syscall_cost(0));
    two("LibraryCall", &s.library_call);
    two("MetaTxV0", &s.meta_tx_v0);
    two("ReplaceClass", &s.replace_class);
    two("Secp256k1Add", &s.secp256k1_add);
    two("Secp256k1GetPointFromX", &s.secp256k1_get_point_from_x);
    two("Secp256k1GetXy", &s.secp256k1_get_xy);
    two("Secp256k1Mul", &s.secp256k1_mul);
    two("Secp256k1New", &s.secp256k1_new);
    two("Secp256r1Add", &s.secp256r1_add);
    two("Secp256r1GetPointFromX", &s.secp256r1_get_point_from_x);
    two("Secp256r1GetXy", &s.secp256r1_get_xy);
    two("Secp256r1Mul", &s.secp256r1_mul);
    two("Secp256r1New", &s.secp256r1_new);
    two("SendMessageToL1", &s.send_message_to_l1);
    two("Sha256ProcessBlock", &s.sha256_process_block);
    two("Sha512ProcessBlock", &s.sha512_process_block);
    two("StorageRead", &s.storage_read);
    two("StorageWrite", &s.storage_write);
    let b = &costs.builtins;
    println!("prepaid {}", costs.base.syscall_base_gas_cost);
    println!("entry {}", costs.base.entry_point_initial_budget);
    println!("steps_call_gas {}", costs.base.default_initial_gas_cost);
    println!("pedersen {}", b.pedersen);
    println!("bitwise {}", b.bitwise);
    println!("ec_op {}", b.ecop);
    println!("poseidon {}", b.poseidon);
    println!("add_mod {}", b.add_mod);
    println!("mul_mod {}", b.mul_mod);
    println!("blake {}", b.blake);
    println!("max_depth {}", rules.max_recursion_depth);
    println!("max_event_keys {}", rules.tx_event_limits.max_keys_length);
    println!("max_event_data {}", rules.tx_event_limits.max_data_length);
    println!("max_events {}", rules.tx_event_limits.max_n_emitted_events);
    println!("block_hash_lag {}", rules.os_constants.stored_block_hash_buffer);
    println!("validate_block_unit {}", rules.get_validate_block_number_rounding());
    println!("validate_time_unit {}", rules.get_validate_timestamp_rounding());
    println!("call_execute {}", 1 + u8::from(rules.block_direct_execute_call));
    println!("validate_deploy {}", 1 + u8::from(rules.disable_deploy_in_validation_mode));
}

/// Every field has a value of its own, as far as its type allows.
fn common(version: u64, only_query: bool, account: u64, empty: bool) -> CommonAccountFields {
    let signature = if empty { vec![] } else { vec![felt(71u64), felt(72u64), felt(73u64)] };
    CommonAccountFields {
        transaction_hash: TransactionHash(felt(0x7a5)),
        version: TransactionVersion(felt(version)),
        signature: TransactionSignature(Arc::new(signature)),
        nonce: Nonce(felt(34u64)),
        sender_address: address(account),
        only_query,
    }
}

fn old(version: u64, only_query: bool, account: u64, empty: bool) -> TransactionInfo {
    TransactionInfo::Deprecated(DeprecatedTransactionInfo {
        common_fields: common(version, only_query, account, empty),
        max_fee: Fee(if empty { 0 } else { 32 }),
    })
}

fn new(only_query: bool, account: u64, empty: bool) -> TransactionInfo {
    let some = |x: &[u64]| if empty { vec![] } else { x.iter().map(|n| felt(*n)).collect() };
    let bound = |amount: u64, price: u128| ResourceBounds {
        max_amount: GasAmount(amount),
        max_price_per_unit: price.into(),
    };
    TransactionInfo::Current(CurrentTransactionInfo {
        common_fields: common(3, only_query, account, empty),
        // Before Starknet 0.13.4 there was only a bound for L1 gas.
        resource_bounds: if empty {
            ValidResourceBounds::L1Gas(bound(50, 60))
        } else {
            ValidResourceBounds::AllResources(AllResourceBounds {
                l1_gas: bound(50, 60),
                l2_gas: bound(51, 61),
                l1_data_gas: bound(52, 62),
            })
        },
        tip: Tip(if empty { 0 } else { 35 }),
        nonce_data_availability_mode: DataAvailabilityMode::L2,
        fee_data_availability_mode: DataAvailabilityMode::L1,
        paymaster_data: PaymasterData(some(&[81, 82])),
        account_deployment_data: AccountDeploymentData(some(&[91, 92, 93, 94])),
        proof_facts: ProofFacts(Arc::new(some(&[95]))),
    })
}

fn print_felts(name: &str, data: &[Felt]) {
    print!("{name} {}", data.len());
    for x in data {
        print!(" {x:#x}");
    }
    println!();
}

/// What the caller of the C VM has to say about this transaction.
fn print_tx(tx: &TransactionInfo, chain: Felt) {
    println!("version {:#x}", tx.signed_version().0);
    println!("account {:#x}", **tx.sender_address());
    println!("max_fee {:#x}", felt(tx.max_fee_for_execution_info_syscall().0));
    print_felts("signature", &tx.signature().0);
    println!("hash {:#x}", tx.transaction_hash().0);
    println!("chain {chain:#x}");
    println!("nonce {:#x}", tx.nonce().0);
    let TransactionInfo::Current(new) = tx else {
        println!("old");
        return;
    };
    println!("new");
    let name = |s: &str| Felt::from_bytes_be_slice(s.as_bytes());
    let bound = |s: &str, b: &ResourceBounds| {
        [name(s), felt(b.max_amount.0), felt(b.max_price_per_unit.0)]
    };
    let bounds = match &new.resource_bounds {
        ValidResourceBounds::L1Gas(b) => {
            vec![bound("L1_GAS", b), bound("L2_GAS", &ResourceBounds::default())]
        }
        ValidResourceBounds::AllResources(b) => vec![
            bound("L1_GAS", &b.l1_gas),
            bound("L2_GAS", &b.l2_gas),
            bound("L1_DATA", &b.l1_data_gas),
        ],
    };
    print_felts("bounds", &bounds.concat());
    println!("tip {:#x}", felt(new.tip.0));
    print_felts("paymaster", &new.paymaster_data.0);
    println!("nonce_da_mode {:#x}", Felt::from(new.nonce_data_availability_mode));
    println!("fee_da_mode {:#x}", Felt::from(new.fee_data_availability_mode));
    print_felts("deployment", &new.account_deployment_data.0);
    print_felts("proof_facts", &new.proof_facts.0);
}

struct Case<'a> {
    name: &'a str,
    tx: TransactionInfo,
    validate: bool,
    handler: bool,
    contract: u64,
    entry: &'a str,
    data: Vec<Felt>,
}

/// What Blockifier keeps about a transaction while it runs.
fn context(
    tx: &TransactionInfo, validate: bool, rules: &VersionedConstants, block: &BlockInfo, gas: u64,
) -> EntryPointExecutionContext {
    let chain = ChainInfo {
        chain_id: ChainId::Other("SN_TEST".into()),
        fee_token_addresses: FeeTokenAddresses {
            strk_fee_token_address: address(2u64),
            eth_fee_token_address: address(3u64),
        },
        is_l3: false,
    };
    let block = BlockContext::new(block.clone(), chain, rules.clone(), BouncerConfig::max());
    let tx = TransactionContext { block_context: Arc::new(block), tx_info: tx.clone() };
    let mode = if validate { ExecutionMode::Validate } else { ExecutionMode::Execute };
    let tracker = SierraGasRevertTracker::new(GasAmount(gas));
    EntryPointExecutionContext::new(Arc::new(tx), mode, false, tracker)
}

fn call(
    kind: EntryPointType, entry: &str, data: Vec<Felt>, contract: u64, caller: u64, gas: u64,
) -> CallEntryPoint {
    CallEntryPoint {
        class_hash: None,
        code_address: None,
        entry_point_type: kind,
        entry_point_selector: selector_from_name(entry),
        calldata: Calldata(Arc::new(data)),
        storage_address: address(contract),
        caller_address: address(caller),
        call_type: CallType::Call,
        initial_gas: gas,
    }
}

/// steps: a limit for this run. A failed call has a result then no more, but the
/// error of the transaction.
fn run(
    case: &Case, rules: &VersionedConstants, block: &BlockInfo, by_gas: bool, steps: Option<usize>,
) -> EntryPointExecutionResult<CallInfo> {
    let mut gas = if by_gas { GAS } else { rules.infinite_gas_for_vm_mode() };
    let mut context = context(&case.tx, case.validate, rules, block, gas);
    let (kind, caller) = if case.handler {
        (EntryPointType::L1Handler, 0)
    } else {
        (EntryPointType::External, 0x77)
    };
    let call = call(kind, case.entry, case.data.clone(), case.contract, caller, gas);
    let mut state = CachedState::new(world(rules, by_gas));
    match steps {
        None => call.execute(&mut state, &mut context, &mut gas),
        Some(most) => {
            context.cap_remaining_steps(most);
            call.non_reverting_execute(&mut state, &mut context, &mut gas)
        }
    }
}

fn print_call(case: &Case) {
    println!("mode {}", 1 + u8::from(case.validate));
    println!("kind {}", if case.handler { 3 } else { 1 });
    println!("contract {:#x}", case.contract);
    println!("caller {:#x}", if case.handler { 0 } else { 0x77 });
    println!("selector {:#x}", selector_from_name(case.entry).0);
    print_felts("data", &case.data);
}

/// The text that Starknet writes into the receipt of a transaction that ends so.
fn text(
    error: AnnotatedEntryPointExecutionError, validate: bool, class_hash: ClassHash, contract: u64,
    selector: EntryPointSelector,
) -> String {
    let error = Box::new(error);
    let storage_address = address(contract);
    let error = if validate {
        TransactionExecutionError::ValidateTransactionError { error, class_hash, storage_address, selector }
    } else {
        TransactionExecutionError::ExecutionError { error, class_hash, storage_address, selector }
    };
    gen_tx_execution_error_trace(&error).to_string()
}

/// The texts of a case, for a class metered by steps and for one metered by gas.
fn print_text(case: &Case, rules: &VersionedConstants, block: &BlockInfo, steps: usize) {
    println!("text {}", case.name);
    print_call(case);
    println!("steps {steps}");
    for by_gas in [false, true] {
        let hash = world(rules, by_gas).contracts[&address(case.contract)];
        let text = match run(case, rules, block, by_gas, Some(steps)) {
            Ok(_) => String::new(),
            Err(error) => {
                crate::text(error, case.validate, hash, case.contract, selector_from_name(case.entry))
            },
        };
        println!("{} {}", if by_gas { "by_gas" } else { "by_steps" }, text.len());
        println!("{text}");
    }
}

fn print_case(case: &Case, rules: &VersionedConstants, block: &BlockInfo) {
    println!("case {}", case.name);
    print_call(case);
    let chain = Felt::from_bytes_be_slice(b"SN_TEST");
    print_tx(&case.tx, chain);
    let result = "the call has a result";
    let info = run(case, rules, block, true, None).expect(result);
    println!("gas {GAS} {}", info.execution.gas_consumed);
    println!("failed {}", u8::from(info.execution.failed));
    print_felts("result", &info.execution.retdata.0);
    // Without what Blockifier adds for the work of the OS in each syscall.
    let info = run(case, rules, block, false, None).expect(result);
    let mut own = info.resources.vm_resources.clone();
    for call in info.iter() {
        own -= &rules.get_additional_os_syscall_resources(&call.syscalls_usage);
    }
    let own = own.filter_unused_builtins();
    println!("steps {} {}", own.n_steps, own.n_memory_holes);
    println!("builtins {}", own.builtin_instance_counter.len());
    for (name, count) in &own.builtin_instance_counter {
        println!("{} {count}", name.to_str());
    }
    println!("by_steps {}", u8::from(info.execution.failed));
    print_felts("result", &info.execution.retdata.0);
}

/// Calls that end a transaction, with their limit of steps.
fn failures() -> Vec<(Case<'static>, usize)> {
    const NOBODY: u64 = 0x999;
    const UNDECLARED: u64 = 0xdead;
    let info = selector_from_name("info").0;
    let selector = |name: &str| selector_from_name(name).0;
    // The arguments of entry point "call": a contract, a selector and a list.
    let calls = |to: u64, name: &str, data: &[Felt]| {
        [&[felt(to), selector(name), felt(data.len() as u64)], data].concat()
    };
    let nobody = calls(NOBODY, "info", &[]);
    let mut deep = nobody.clone();
    for _ in 0..51 {
        deep = calls(CONTRACT, "call", &deep);
    }
    let far = Felt::from(2u64).pow(200u64) + felt(12345u64);
    // A list in the arguments: its length and its elements.
    let many = |n: u64| std::iter::once(n).chain(0..n).map(felt).collect::<Vec<_>>();
    let empty = many(0);
    let some = 1_000_000;
    let plain: Vec<(&str, &str, bool, Vec<Felt>, usize)> = vec![
        ("no_contract", "call", false, nobody.clone(), some),
        ("no_contract_below", "call", false, calls(OTHER, "call", &nobody), some),
        ("no_contract_meta", "meta", false, vec![felt(NOBODY), felt(0u64), felt(0u64)], some),
        ("no_class", "library", false, vec![felt(UNDECLARED), info], some),
        ("no_class_below", "call", false,
         calls(OTHER, "library", &[felt(UNDECLARED), info]), some),
        ("too_deep", "call", false, deep, some),
        ("open_functions", "dive", false, vec![felt(3u64), felt(NOBODY)], some),
        ("open_functions_most", "dive", false, vec![felt(20u64), felt(NOBODY)], some),
        ("open_functions_more", "dive", false, vec![felt(30u64), felt(NOBODY)], some),
        ("open_functions_below", "call", false,
         calls(OTHER, "dive", &[felt(5u64), felt(NOBODY)]), some),
        ("steps", "pedersen", false, vec![felt(1000u64)], 5000),
        ("steps_below", "call", false, calls(OTHER, "pedersen", &[felt(1000u64)]), 5000),
        ("deploy_no_class", "deploy", false, vec![felt(UNDECLARED), felt(1u64), felt(1u64)], some),
        ("deploy_twice", "deploy", false, vec![felt(CLASS), felt(1u64), felt(2u64)], some),
        ("deploy_panics", "deploy", false, vec![felt(CLASS), felt(0u64), felt(1u64)], some),
        ("deploy_calls_nobody", "deploy", false,
         vec![felt(CLASS), felt(NOBODY), felt(1u64)], some),
        ("message", "send", false, vec![far], some),
        ("event_keys", "emit", false, [many(51), empty.clone()].concat(), some),
        ("event_data", "emit", false, [empty, many(301)].concat(), some),
        ("validate_call", "call", true, calls(OTHER, "info", &[]), some),
        ("validate_deploy", "deploy", true, vec![felt(CLASS), felt(1u64), felt(1u64)], some),
        ("validate_block_hash", "block_hash", true, vec![felt(1225u64)], some),
        ("validate_meta", "meta", true, vec![felt(OTHER), felt(0u64), felt(0u64)], some),
        ("panic", "say", false, vec![felt(1u64)], some),
        ("panic_text", "say", false, vec![felt(0u64)], some),
        ("panic_below", "call", false,
         calls(OTHER, "call", &calls(CONTRACT, "say", &[felt(0u64)])), some),
        ("no_entry_point", "call", false, calls(OTHER, "nothing", &[]), some),
        ("bad_arguments", "info", false, vec![felt(1u64)], some),
    ];
    plain
        .into_iter()
        .map(|(name, entry, validate, data, steps)| {
            let tx = new(false, CONTRACT, false);
            (Case { name, tx, validate, handler: false, contract: CONTRACT, entry, data }, steps)
        })
        .collect()
}

fn main() {
    let block = BlockInfo {
        block_number: BlockNumber(1234),
        block_timestamp: BlockTimestamp(1_700_003_599),
        starknet_version: StarknetVersion::V0_14_4,
        sequencer_address: address(0x5e9u64),
        ..Default::default()
    };
    // reference writes HAND.CASM.JSON HAND.JSON SECURITY.JSON NAMED.JSON CASES
    let files: Vec<String> = std::env::args().skip(1).collect();
    if files.first().is_some_and(|x| x == "writes") {
        let rules = VersionedConstants::get(&StarknetVersion::V0_14_4).unwrap();
        return writes::print(&files[1..], rules, &block);
    }
    // reference play.casm.json COUNT SEED
    let numbers: Vec<u64> = std::env::args().skip(2).map(|n| n.parse().unwrap()).collect();
    if let [count, seed] = numbers[..] {
        let class = std::fs::read_to_string(std::env::args().nth(1).unwrap()).unwrap();
        let rules = VersionedConstants::get(&StarknetVersion::V0_14_4).unwrap();
        return play::print(&class, count, seed, rules, &block);
    }
    let execute = selector_from_name("__execute__").0;
    let info = selector_from_name("info").0;
    let mut cases = vec![];
    let mut add = |name, tx, validate, handler, contract, entry, data: Vec<Felt>| {
        cases.push(Case { name, tx, validate, handler, contract, entry, data });
    };
    let none = || vec![felt(0u64)];
    // The account sees itself, in every kind of transaction.
    for (name, tx) in [
        ("invoke_0", old(0, false, CONTRACT, false)),
        ("invoke_1", old(1, false, CONTRACT, false)),
        ("invoke_1_empty", old(1, false, CONTRACT, true)),
        ("declare_2", old(2, false, CONTRACT, false)),
        ("invoke_3", new(false, CONTRACT, false)),
        ("invoke_3_empty", new(false, CONTRACT, true)),
        ("simulated_0", old(0, true, CONTRACT, false)),
        ("simulated_1", old(1, true, CONTRACT, false)),
        ("simulated_3", new(true, CONTRACT, false)),
    ] {
        add(name, tx.clone(), true, false, CONTRACT, "__validate__", none());
        add(name, tx, false, false, CONTRACT, "__execute__", none());
    }
    for (name, contract) in [("bound_account", BOUND), ("data_gas_account", DATA_GAS)] {
        for tx in [new(false, contract, false), new(true, contract, false), old(1, false, contract, false)] {
            add(name, tx.clone(), true, false, contract, "__validate__", none());
            add(name, tx, false, false, contract, "__execute__", none());
        }
    }
    let mut handled = common(0, false, CONTRACT, true);
    handled.nonce = Nonce(felt(34u64));
    let handled = TransactionInfo::Deprecated(DeprecatedTransactionInfo {
        common_fields: handled,
        max_fee: Fee(0),
    });
    add("l1_handler", handled, false, true, CONTRACT, "handle", vec![felt(9u64)]);
    // Calls of other contracts, by all kinds of transactions.
    for tx in [
        old(1, false, CONTRACT, false),
        old(1, true, CONTRACT, false),
        new(false, CONTRACT, false),
        new(true, CONTRACT, false),
    ] {
        let to = |n: u64| vec![felt(n), info];
        let none = vec![felt(0u64)];
        for other in [OTHER, BOUND, DATA_GAS] {
            add("nested_call", tx.clone(), false, false, CONTRACT, "call", [to(other), none.clone()].concat());
        }
        add("library_call", tx.clone(), false, false, CONTRACT, "library", to(CLASS));
        // The other contract as the account of a version 0 transaction, by itself
        // and with calls of its own.
        for inner in [
            vec![], to(CONTRACT), to(BOUND), to(DATA_GAS), vec![felt(CLASS), info, felt(0u64)],
        ] {
            let signature = vec![felt(2u64), felt(61u64), felt(62u64)];
            let data = [vec![felt(OTHER), felt(inner.len() as u64)], inner, signature].concat();
            add("meta_tx_v0", tx.clone(), false, false, CONTRACT, "meta", data);
        }
        // Starknet does not allow this one since 0.14.
        let direct = vec![felt(OTHER), execute, felt(1u64), felt(0u64)];
        add("direct_execute", tx, false, false, CONTRACT, "call", direct);
    }
    let tx = || new(false, CONTRACT, false);
    for number in [0u64, 1224, 1225] {
        add("block_hash", tx(), false, false, CONTRACT, "block_hash", vec![felt(number)]);
    }
    for entry in ["pedersen", "bitwise", "ec_op", "poseidon", "add_mod", "mul_mod", "blake"] {
        for n in [1u64, 5] {
            add(entry, tx(), false, false, CONTRACT, entry, vec![felt(n)]);
        }
    }
    println!("# Made by tests/starknet/reference. tests/starknet/README.md explains it.");
    let new = StarknetVersion::V0_14_4;
    let old = StarknetVersion::V0_13_3;
    // The old version had neither MetaTxV0 nor the special accounts.
    let in_old = |case: &&Case| {
        let special = [felt(BOUND), felt(DATA_GAS)];
        case.entry != "meta" && case.contract < BOUND && !case.data.first().is_some_and(|to| special.contains(to))
    };
    for (name, rules, cases) in [
        ("starknet_0_14_4", changed(new, |_| ()), cases.iter().collect::<Vec<_>>()),
        ("primes", changed(new, primes), cases.iter().collect()),
        ("starknet_0_13_3_by_gas", changed(old, by_gas), cases.iter().filter(in_old).collect()),
    ] {
        println!("rules {name}");
        print_rules(&rules);
        println!("block 1234 1700003599 0x5e9");
        println!("cases {}", cases.len());
        for case in cases {
            print_case(case, &rules, &block);
        }
    }
    let texts = failures();
    println!("texts {}", texts.len());
    // Since 0.14.3 calls metered by gas do not say where they stood.
    for version in [StarknetVersion::V0_14_2, new] {
        let rules = changed(version, |_| ());
        println!("rules {}", version.to_string());
        print_rules(&rules);
        println!("strip {}", u8::from(rules.strip_vm_frames_in_sierra_gas));
        for (case, steps) in &texts {
            print_text(case, &rules, &block, *steps);
        }
    }
    println!("versions {}", VERSIONS.len());
    for (name, version) in VERSIONS {
        println!("rules {name}");
        print_rules(VersionedConstants::get(&version).unwrap());
    }
}
