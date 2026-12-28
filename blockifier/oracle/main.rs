// Paired Invoke V3 benchmark for the Blockifier C executor. The Rust binary
// has no C dependencies. Pass the same two CASM artifacts to both drivers.
use std::{env, fs, hint::black_box, time::Instant};

use blockifier::{
    blockifier_versioned_constants::VersionedConstants,
    bouncer::BouncerConfig,
    context::{BlockContext, ChainInfo, FeeTokenAddresses},
    execution::contract_class::{CompiledClassV1, RunnableCompiledClass},
    state::{cached_state::CachedState, state_api::StateReader},
    transaction::{
        account_transaction::AccountTransaction, objects::TransactionExecutionInfo,
        transactions::ExecutableTransaction,
    },
};
use oracle::DictStateReader;
use starknet_api::{
    abi::abi_utils::{get_fee_token_var_address, selector_from_name},
    block::{BlockInfo, BlockNumber, BlockTimestamp, GasPrice, GasPrices, StarknetVersion},
    contract_class::SierraVersion,
    core::{ChainId, ClassHash, ContractAddress, Nonce},
    data_availability::DataAvailabilityMode,
    executable_transaction::{AccountTransaction as Account, InvokeTransaction as Invoke},
    execution_resources::GasAmount,
    transaction::{
        fields::{AllResourceBounds, ResourceBounds, ValidResourceBounds},
        InvokeTransaction, InvokeTransactionV3, TransactionHash,
    },
    versioned_constants_logic::VersionedConstantsTrait,
};
use starknet_types_core::felt::Felt;

const SENDER: u64 = 0x100;
const RECIPIENT: u64 = 0x200;
const SEQUENCER: u64 = 0x300;
const STRK: u64 = 0x400;
const INITIAL: u64 = 1_000_000_000_000_000;

fn context(chain_id: ChainId) -> BlockContext {
    versioned_context(chain_id, StarknetVersion::V0_14_4)
}

fn versioned_context(chain_id: ChainId, version: StarknetVersion) -> BlockContext {
    let block = BlockInfo {
        block_number: BlockNumber(10000),
        block_timestamp: BlockTimestamp(1700000000),
        starknet_version: version,
        sequencer_address: SEQUENCER.into(),
        gas_prices: GasPrices::default(), // NonzeroGasPrice::default() = 1.
        use_kzg_da: true,
    };
    let chain = ChainInfo {
        chain_id,
        fee_token_addresses: FeeTokenAddresses {
            strk_fee_token_address: STRK.into(),
            eth_fee_token_address: 0x500_u64.into(),
        },
        is_l3: false,
    };
    let constants = VersionedConstants::get(&version).unwrap().clone();
    BlockContext::new(block, chain, constants, BouncerConfig::max())
}

fn initial_state(
    account: &str,
    token: &str,
    deploy: Option<(ContractAddress, ClassHash, ClassHash)>,
) -> DictStateReader {
    let mut state = DictStateReader::default();
    let (sender, account_hash, token_hash) = deploy.unwrap_or((
        SENDER.into(),
        ClassHash(Felt::from(0x1111_u64)),
        ClassHash(Felt::from(0x2222_u64)),
    ));
    if deploy.is_none() {
        state.address_to_class_hash.insert(sender, account_hash);
    }
    state.address_to_class_hash.insert(STRK.into(), token_hash);
    let account_minor = if deploy.is_some() { 10 } else { 9 };
    for (key, path, minor) in [
        (account_hash, account, account_minor),
        (token_hash, token, 7),
    ] {
        let class = CompiledClassV1::try_from_json_string(
            &fs::read_to_string(path).unwrap(),
            SierraVersion::new(1, minor, 0),
        )
        .unwrap();
        state
            .class_hash_to_class
            .insert(key, RunnableCompiledClass::V1(class));
    }
    state.storage_view.insert(
        (STRK.into(), get_fee_token_var_address(sender)),
        Felt::from(INITIAL),
    );
    state
}

fn resource_bounds() -> ValidResourceBounds {
    let bounds = |limit| ResourceBounds {
        max_amount: GasAmount(limit),
        max_price_per_unit: GasPrice(1),
    };
    ValidResourceBounds::AllResources(AllResourceBounds {
        l1_gas: bounds(100_000),
        l2_gas: bounds(100_000_000),
        l1_data_gas: bounds(100_000),
    })
}

fn transaction(index: usize) -> InvokeTransaction {
    let amount = if index % 4 == 3 { INITIAL + 1 } else { 7 };
    let target = if index % 4 == 3 && env::var_os("BF_TEST_UNDEPLOYED").is_some() {
        0x777_u64
    } else {
        STRK
    };
    InvokeTransaction::V3(InvokeTransactionV3 {
        sender_address: SENDER.into(),
        nonce: Nonce(Felt::from(index as u64)),
        calldata: vec![
            Felt::from(target),
            selector_from_name("transfer").0,
            Felt::from(3_u64),
            Felt::from(RECIPIENT),
            Felt::from(amount),
            Felt::ZERO,
        ]
        .into(),
        resource_bounds: resource_bounds(),
        tip: Default::default(),
        signature: Default::default(),
        nonce_data_availability_mode: DataAvailabilityMode::L1,
        fee_data_availability_mode: DataAvailabilityMode::L1,
        paymaster_data: Default::default(),
        account_deployment_data: Default::default(),
        proof_facts: Default::default(),
    })
}

fn dump(
    index: usize,
    hash: TransactionHash,
    info: &TransactionExecutionInfo,
    reverted: bool,
    event_count: usize,
) {
    let receipt = &info.receipt;
    let gas = receipt.gas;
    let da = receipt.da_gas;
    let events = info.accumulated_sorted_events();
    assert!(info.validate_call_info.is_some() && info.fee_transfer_call_info.is_some());
    assert_eq!(
        info.is_reverted(),
        reverted,
        "transaction {index}: {:?}",
        info.revert_error
    );
    assert_eq!(events.len(), event_count);
    assert!(info.accumulated_sorted_l2_to_l1_messages().is_empty());
    print!(
        "{{\"tx\":{index},\"hash\":\"{hash}\",\"reverted\":{},\"fee\":{},",
        info.is_reverted(),
        receipt.fee.0
    );
    print!(
        "\"gas\":[{},{},{}],\"da\":[{},{},{}],\"events\":[",
        gas.l1_gas.0, gas.l2_gas.0, gas.l1_data_gas.0, da.l1_gas.0, da.l2_gas.0, da.l1_data_gas.0
    );
    for (i, event) in events.iter().enumerate() {
        let keys: Vec<_> = event
            .content
            .keys
            .iter()
            .map(|k| k.0.to_hex_string())
            .collect();
        let data: Vec<_> = event
            .content
            .data
            .0
            .iter()
            .map(Felt::to_hex_string)
            .collect();
        if i > 0 {
            print!(",");
        }
        print!(
            "[\"{}\",{keys:?},{data:?}]",
            Felt::from(event.from_address).to_hex_string()
        );
    }
    println!("]}}");
}

fn balances(state: &CachedState<DictStateReader>, sender: ContractAddress) -> [u64; 3] {
    [sender, RECIPIENT.into(), SEQUENCER.into()].map(|address| {
        let (low, high) = state.get_fee_token_balance(address, STRK.into()).unwrap();
        assert_eq!(high, Felt::ZERO);
        u64::try_from(low).unwrap()
    })
}

// The separate signed fixture exercises constructor validation, a
// successful transfer, and rollback of the first call in a failed multicall.
fn signed(account: &str, token: &str, vectors: &str, rounds: usize, version: StarknetVersion) {
    use starknet_api::{
        executable_transaction::DeployAccountTransaction as Deploy,
        transaction::{
            fields::{ContractAddressSalt, TransactionSignature},
            DeployAccountTransaction, DeployAccountTransactionV3,
        },
    };
    let raw = fs::read_to_string(vectors).unwrap();
    let read = |name: &str| {
        let prefix = format!("#define {name} \"");
        let value = raw
            .lines()
            .find_map(|line| line.strip_prefix(&prefix))
            .unwrap();
        Felt::from_hex(value.strip_suffix('"').unwrap()).unwrap()
    };
    let signature = |name: &str| {
        TransactionSignature(vec![read(&format!("{name}_R")), read(&format!("{name}_S"))].into())
    };

    let ctx = versioned_context(ChainId::Other("BF_SIGNED_TEST".into()), version);
    let chain = &ctx.chain_info().chain_id;
    let class_hash = ClassHash(read("ACCOUNT_HASH"));
    let token_hash = ClassHash(read("TOKEN_HASH"));
    let sender = ContractAddress::try_from(read("SENDER")).unwrap();
    let initial = initial_state(account, token, Some((sender, class_hash, token_hash)));
    let deploy = DeployAccountTransaction::V3(DeployAccountTransactionV3 {
        class_hash,
        contract_address_salt: ContractAddressSalt(Felt::from(42_u64)),
        constructor_calldata: vec![read("PUBLIC_KEY")].into(),
        signature: signature("DEPLOY"),
        nonce: Nonce(Felt::ZERO),
        resource_bounds: resource_bounds(),
        nonce_data_availability_mode: DataAvailabilityMode::L1,
        fee_data_availability_mode: DataAvailabilityMode::L1,
        paymaster_data: Default::default(),
        tip: Default::default(),
    });
    let mut invokes = Vec::with_capacity(2);
    for (name, amounts) in [("PAY", vec![7]), ("REVERT", vec![13, INITIAL + 1])] {
        let mut data = vec![Felt::from(amounts.len())];
        for amount in amounts {
            data.extend([
                Felt::from(STRK),
                selector_from_name("transfer").0,
                Felt::from(3_u64),
                Felt::from(RECIPIENT),
                Felt::from(amount),
                Felt::ZERO,
            ]);
        }
        let InvokeTransaction::V3(mut tx) = transaction(invokes.len() + 1) else {
            unreachable!()
        };
        tx.sender_address = sender;
        tx.signature = signature(name);
        tx.calldata = data.into();
        invokes.push(InvokeTransaction::V3(tx));
    }
    for round in 0..=rounds {
        let mut state = CachedState::new(initial.clone());
        let raw_deploy = deploy.clone();
        let batch = invokes.clone();
        let mut fees = 0_u128;
        let start = Instant::now();
        let first = Account::DeployAccount(Deploy::create(raw_deploy, chain).unwrap());
        let calls = batch
            .into_iter()
            .map(|raw| Account::Invoke(Invoke::create(raw, chain).unwrap()));
        for (i, tx) in std::iter::once(first).chain(calls).enumerate() {
            let hash = tx.tx_hash();
            let info = AccountTransaction::new_with_default_flags(tx)
                .execute(&mut state, &ctx)
                .unwrap();
            if round == 0 {
                assert_eq!(hash.0, read(["DEPLOY_HASH", "PAY_HASH", "REVERT_HASH"][i]));
                dump(i, hash, &info, i == 2, if i == 1 { 2 } else { 1 });
            }
            fees += info.receipt.fee.0;
            black_box(&info);
        }
        let ns = start.elapsed().as_nanos();
        let values = balances(&state, sender);
        assert_eq!(state.get_nonce_at(sender).unwrap().0, Felt::from(3_u64));
        assert_eq!(state.get_class_hash_at(sender).unwrap(), class_hash);
        assert_eq!(values[1], 7);
        assert_eq!(values[2] as u128, fees);
        assert_eq!(values.iter().sum::<u64>(), INITIAL);
        if round == 0 {
            println!("{{\"nonce\":3,\"balances\":{values:?}}}");
        } else {
            println!("{{\"round\":{round},\"ns\":{ns}}}");
        }
    }
}

fn main() {
    let args: Vec<_> = env::args().collect();
    if args.get(1).map(String::as_str) == Some("--signed") {
        assert!(
            (5..=7).contains(&args.len()),
            "usage: compare --signed account.casm.json erc20.casm.json vectors.h [rounds [version]]"
        );
        let rounds = args.get(5).map_or(0, |v| v.parse().unwrap());
        let version = args.get(6).map_or(StarknetVersion::V0_14_4, |v| {
            StarknetVersion::try_from(v.as_str()).unwrap()
        });
        return signed(&args[2], &args[3], &args[4], rounds, version);
    }
    assert_eq!(
        args.len(),
        5,
        "usage: compare account.casm.json erc20.casm.json count rounds"
    );
    let count: usize = args[3].parse().unwrap();
    let rounds: usize = args[4].parse().unwrap();
    assert!((1..=100000).contains(&count));
    let ctx = context(ChainId::Mainnet);
    let initial = initial_state(&args[1], &args[2], None);
    let inputs: Vec<_> = (0..count).map(transaction).collect();
    for round in 0..=rounds {
        let mut state = CachedState::new(initial.clone());
        let batch = inputs.clone();
        let mut fees = 0_u128;
        let start = Instant::now();
        for (i, raw) in batch.into_iter().enumerate() {
            // Compute the transaction hash inside the timed boundary.
            let tx = Invoke::create(raw, &ctx.chain_info().chain_id).unwrap();
            let hash = tx.tx_hash;
            let tx = AccountTransaction::new_with_default_flags(Account::Invoke(tx));
            let info = tx.execute(&mut state, &ctx).unwrap();
            fees += info.receipt.fee.0;
            if round == 0 {
                dump(i, hash, &info, i % 4 == 3, if i % 4 == 3 { 1 } else { 2 });
            }
            black_box(&info);
        }
        let ns = start.elapsed().as_nanos();
        let nonce = state.get_nonce_at(ContractAddress::from(SENDER)).unwrap();
        assert_eq!(nonce.0, Felt::from(count as u64));
        let values = balances(&state, SENDER.into());
        assert_eq!(values.iter().sum::<u64>(), INITIAL);
        assert_eq!(values[1], (count - count / 4) as u64 * 7);
        assert_eq!(values[2] as u128, fees);
        let diff = state.to_state_diff().unwrap().state_maps;
        assert_eq!(diff.storage.len(), 3);
        assert_eq!(diff.nonces.len(), 1);
        assert!(diff.class_hashes.is_empty() && diff.compiled_class_hashes.is_empty());
        if round == 0 {
            println!("{{\"nonce\":{count},\"balances\":{values:?}}}");
        } else {
            println!("{{\"round\":{round},\"ns\":{ns}}}");
        }
    }
}
