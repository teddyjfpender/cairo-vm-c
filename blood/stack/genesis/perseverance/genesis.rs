//! Replay the historical mainnet v0 Deploy/Invoke window on Rust Blockifier.
//! There was no account validation or fee transfer. Use Blockifier's deployment
//! and external call APIs, with the same 0.14.4 execution limits as the C peer.
mod roots;
use blockifier::{
    blockifier_versioned_constants::VersionedConstants,
    bouncer::BouncerConfig,
    context::{BlockContext, ChainInfo, TransactionContext},
    execution::{
        call_info::CallInfo,
        contract_class::{CompiledClassV0, RunnableCompiledClass},
        entry_point::{
            CallEntryPoint, ConstructorContext, EntryPointExecutionContext, SierraGasRevertTracker,
        },
        execution_utils::execute_deployment,
    },
    state::{
        cached_state::{CachedState, StateMaps, TransactionalState},
        state_api::State,
    },
    transaction::objects::{CommonAccountFields, DeprecatedTransactionInfo, TransactionInfo},
};
use oracle::DictStateReader;
use serde::Deserialize;
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use starknet_api::{
    block::{BlockInfo, BlockNumber, BlockTimestamp, StarknetVersion},
    contract_class::EntryPointType,
    core::{ChainId, ClassHash, ContractAddress},
    execution_resources::GasAmount,
    transaction::{
        CalculateContractAddress, DeployTransaction, InvokeTransactionV0, TransactionHash,
    },
    versioned_constants_logic::VersionedConstantsTrait,
};
use starknet_types_core::{
    felt::Felt,
    hash::{Pedersen, StarkHash},
};
use std::{sync::Arc, time::Instant};

const CLASS: Felt =
    Felt::from_hex_unchecked("0x10455c752b86932ce552f2b0fe81a880746649b9aee7e0d842bf3f52378f9f8");
const CONSTRUCTOR: Felt =
    Felt::from_hex_unchecked("0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194");

#[derive(Deserialize)]
#[serde(tag = "type", rename_all = "UPPERCASE")]
enum Tx {
    Deploy(DeployTransaction),
    Invoke(InvokeTransactionV0),
}

struct Block {
    timestamp: u64,
    transactions: Vec<Tx>,
}

fn felt(v: &Value) -> Felt {
    Felt::from_hex(v.as_str().unwrap()).unwrap()
}
fn words(v: &Value) -> Vec<Felt> {
    v.as_array().unwrap().iter().map(felt).collect()
}
fn address(v: &Value) -> ContractAddress {
    felt(v).try_into().unwrap()
}

fn context(height: usize, timestamp: u64) -> Arc<BlockContext> {
    let version = StarknetVersion::V0_14_4;
    Arc::new(BlockContext::new(
        BlockInfo {
            block_number: BlockNumber(height as u64),
            block_timestamp: BlockTimestamp(timestamp),
            starknet_version: version,
            ..Default::default()
        },
        ChainInfo {
            chain_id: ChainId::Mainnet,
            fee_token_addresses: Default::default(),
            is_l3: false,
        },
        VersionedConstants::get(&version).unwrap().clone(),
        BouncerConfig::default(),
    ))
}

fn execute(state: &mut dyn State, block: &Arc<BlockContext>, tx: &Tx) -> (Felt, CallInfo) {
    // Pre-0.7.0 hashes omit version and fee. Compute only the historical
    // formula, once. The generic hash validator computes both variants.
    let (sender, prefix, selector, data) = match tx {
        Tx::Deploy(t) => (
            t.calculate_contract_address().unwrap(),
            b"deploy",
            CONSTRUCTOR,
            &t.constructor_calldata,
        ),
        Tx::Invoke(t) => (
            t.contract_address,
            b"invoke",
            t.entry_point_selector.0,
            &t.calldata,
        ),
    };
    let hash = Pedersen::hash_array(&[
        Felt::from_bytes_be_slice(prefix),
        sender.into(),
        selector,
        Pedersen::hash_array(&data.0),
        Felt::from_bytes_be_slice(b"SN_MAIN"),
    ]);
    let ctx = TransactionContext {
        block_context: block.clone(),
        tx_info: TransactionInfo::Deprecated(DeprecatedTransactionInfo {
            common_fields: CommonAccountFields {
                transaction_hash: TransactionHash(hash),
                sender_address: sender,
                ..Default::default()
            },
            max_fee: Default::default(),
        }),
    };
    let mut gas = 1_000_000_000;
    let mut execution = EntryPointExecutionContext::new_invoke(
        Arc::new(ctx),
        false,
        SierraGasRevertTracker::new(GasAmount(gas)),
    );
    let info = match tx {
        Tx::Deploy(t) => execute_deployment(
            state,
            &mut execution,
            ConstructorContext {
                class_hash: t.class_hash,
                code_address: None,
                storage_address: sender,
                caller_address: Default::default(),
            },
            data.clone(),
            &mut gas,
        )
        .unwrap(),
        Tx::Invoke(t) => CallEntryPoint {
            entry_point_type: EntryPointType::External,
            entry_point_selector: t.entry_point_selector,
            calldata: data.clone(),
            storage_address: sender,
            initial_gas: gas,
            ..Default::default()
        }
        .execute(state, &mut execution, &mut gas)
        .unwrap(),
    };
    assert!(!info.execution.failed);
    (hash, info)
}

fn check_call(info: &CallInfo, trace: &Value) -> usize {
    assert!(!info.execution.failed && info.execution.events.is_empty());
    assert_eq!(trace["is_reverted"], false);
    assert_eq!(
        info.call.storage_address,
        address(&trace["contract_address"])
    );
    assert_eq!(info.call.caller_address, address(&trace["caller_address"]));
    assert_eq!(*info.call.calldata.0, words(&trace["calldata"]));
    assert_eq!(info.execution.retdata.0, words(&trace["result"]));
    let nested = trace["calls"].as_array().unwrap();
    assert_eq!(nested.len(), info.inner_calls.len());
    1 + info
        .inner_calls
        .iter()
        .zip(nested)
        .map(|(i, t)| check_call(i, t))
        .sum::<usize>()
}

fn verify_diff(diff: &StateMaps, expected: &Value) {
    assert!(
        diff.nonces.is_empty()
            && diff.compiled_class_hashes.is_empty()
            && diff.declared_contracts.is_empty()
    );
    let deployed = expected["deployed_contracts"].as_array().unwrap();
    assert_eq!(diff.class_hashes.len(), deployed.len());
    for row in deployed {
        assert_eq!(
            diff.class_hashes[&address(&row["address"])],
            ClassHash(felt(&row["class_hash"]))
        );
    }
    let mut n = 0;
    for row in expected["storage_diffs"].as_array().unwrap() {
        let addr = address(&row["address"]);
        for cell in row["storage_entries"].as_array().unwrap() {
            let key = felt(&cell["key"]).try_into().unwrap();
            assert_eq!(diff.storage[&(addr, key)], felt(&cell["value"]));
            n += 1;
        }
    }
    assert_eq!(diff.storage.len(), n);
}

fn replay(
    mut roots: Option<&mut roots::Roots>,
    archive: &Value,
    blocks: &[Block],
    class: &RunnableCompiledClass,
) -> (Value, Vec<u64>) {
    let mut base = DictStateReader::default();
    base.class_hash_to_class
        .insert(ClassHash(CLASS), class.clone());
    let mut state = CachedState::new(base);
    let (mut transactions, mut calls, mut messages, mut steps) = (0, 0, 0, 0);
    let mut elapsed = Vec::new();
    for (height, block) in blocks.iter().enumerate() {
        let start = Instant::now();
        let ctx = context(height, block.timestamp);
        let mut current = TransactionalState::create_transactional(&mut state);
        let mut results = Vec::with_capacity(block.transactions.len());
        for tx in &block.transactions {
            let mut local = TransactionalState::create_transactional(&mut current);
            results.push(execute(&mut local, &ctx, tx));
            local.commit();
        }
        let execution = start.elapsed();
        let diff = current.to_state_diff().unwrap().state_maps;
        let start = Instant::now();
        current.commit();
        elapsed.push((execution + start.elapsed()).as_nanos() as u64);
        // Reference outputs are never inputs to execution.
        let record = &archive[format!("{height:04}.json")];
        verify_diff(&diff, &record["update"]["state_diff"]);
        if let Some(tree) = roots.as_deref_mut() {
            tree.check(height, record, &diff, &results);
        }
        for (i, (hash, info)) in results.iter().enumerate() {
            let item = &record["block"]["transactions"][i];
            let receipt = &item["receipt"];
            let trace = &record["traces"][i];
            assert_eq!(*hash, felt(&receipt["transaction_hash"]));
            assert_eq!(*hash, felt(&trace["transaction_hash"]));
            assert_eq!(receipt["execution_status"], "SUCCEEDED");
            let key = if matches!(block.transactions[i], Tx::Deploy(_)) {
                assert_eq!(
                    info.call.storage_address,
                    address(&receipt["contract_address"])
                );
                "constructor_invocation"
            } else {
                "execute_invocation"
            };
            calls += check_call(info, &trace["trace_root"][key]);
            let expected = receipt["messages_sent"].as_array().unwrap();
            let mut emitted = 0;
            for call in info.iter() {
                for event in &call.execution.l2_to_l1_messages {
                    let msg = &expected[event.order];
                    assert_eq!(call.call.storage_address, address(&msg["from_address"]));
                    assert_eq!(event.message.to_address.0, felt(&msg["to_address"]));
                    assert_eq!(event.message.payload.0, words(&msg["payload"]));
                    emitted += 1;
                }
            }
            assert_eq!(emitted, expected.len());
            transactions += 1;
            messages += emitted;
            // Blockifier's call resources also charge OS syscall steps.
            // Subtract these to count only instructions run by the VM.
            let os = info
                .iter()
                .map(|call| {
                    ctx.versioned_constants()
                        .get_additional_os_syscall_resources(&call.syscalls_usage)
                        .n_steps
                })
                .sum::<usize>();
            steps += info.resources.vm_resources.n_steps.checked_sub(os).unwrap();
        }
    }
    (
        json!({"blocks":blocks.len(),"transactions":transactions,"calls":calls,"messages":messages,"steps":steps}),
        elapsed,
    )
}

fn main() {
    let mut args = std::env::args().skip(1);
    let raw = std::fs::read(args.next().expect("genesis.json.gz")).unwrap();
    let (mut rounds, mut warmup) = (1usize, 0usize);
    while let Some(option) = args.next() {
        let value = args.next().unwrap().parse().unwrap();
        match option.as_str() {
            "--rounds" => rounds = value,
            "--warmup" => warmup = value,
            _ => panic!("unknown option {option}"),
        }
    }
    assert!(rounds <= 10000 && warmup <= 10000);
    assert_eq!(
        format!("{:x}", Sha256::digest(&raw)),
        "d38605d52b1be7c59842288038ee16d32851c8a53bbac151d21a2b10dd9508e8"
    );
    let archive: Value =
        serde_json::from_reader(flate2::read::GzDecoder::new(raw.as_slice())).unwrap();
    let class = RunnableCompiledClass::V0(
        CompiledClassV0::try_from_json_string(&archive["class.json"].to_string()).unwrap(),
    );
    let blocks: Vec<_> = (0..100)
        .map(|h| {
            let record = &archive[format!("{h:04}.json")];
            let block = &record["block"];
            assert_eq!(block["block_number"], h);
            let transactions = block["transactions"]
                .as_array()
                .unwrap()
                .iter()
                .map(|item| {
                    let tx = &item["transaction"];
                    assert_eq!(tx["version"], "0x0");
                    if tx["type"] == "INVOKE" {
                        assert_eq!(tx["max_fee"], "0x0");
                        assert_eq!(tx["signature"], json!([]));
                    }
                    serde_json::from_value(tx.clone()).unwrap()
                })
                .collect();
            Block {
                timestamp: block["timestamp"].as_u64().unwrap(),
                transactions,
            }
        })
        .collect();
    let mut samples = Vec::new();
    let mut rows = Vec::new();
    let mut roots = roots::Roots::default();
    let (mut report, _) = replay(Some(&mut roots), &archive, &blocks, &class);
    for i in 0..warmup + rounds {
        let (stats, times) = replay(None, &archive, &blocks, &class);
        assert_eq!(report, stats);
        if i >= warmup {
            samples.push(times.iter().sum::<u64>());
            rows.push(times);
        }
    }
    report["roots"] = json!(blocks.len());
    report["final_root"] = json!(format!("{:#x}", roots.root));
    report["final_hash"] = json!(format!("{:#x}", roots.block_hash));
    report["traced_transactions"] = report["transactions"].clone();
    report["rounds"] = json!(rounds);
    report["warmup"] = json!(warmup);
    report["samples_ns"] = json!(samples);
    report["blocks_ns"] = json!(rows);
    println!("{report}");
}
