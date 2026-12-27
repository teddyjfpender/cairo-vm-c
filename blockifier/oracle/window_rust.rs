//! Independent Rust Blockifier baseline for oracle/window.py. Consume only
//! parent openings, authenticated classes, block metadata and transactions.
//! With --verify-c WORKERS [--chained-os] run the same block through the
//! typed C adapter and compare its entire candidate on every timed pair.

#[cfg(feature = "window-c")]
#[path = "bridge/check.rs"]
mod check;
#[cfg(feature = "window-c")]
#[path = "bridge/node.rs"]
#[allow(dead_code)]
mod node;
#[cfg(feature = "window-c")]
#[path = "bridge/starknet.rs"]
#[allow(dead_code)]
mod starknet;

use blockifier::{
    blockifier::transaction_executor::{BlockExecutionSummary, TransactionExecutor},
    blockifier_versioned_constants::VersionedConstants,
    bouncer::BouncerConfig,
    context::{BlockContext, ChainInfo, FeeTokenAddresses},
    execution::contract_class::{CompiledClassV1, RunnableCompiledClass},
    state::{
        cached_state::StateMaps,
        errors::StateError,
        state_api::{StateReader, StateResult},
    },
    transaction::{
        account_transaction::AccountTransaction, objects::TransactionExecutionInfo,
        transaction_execution::Transaction,
    },
};
use oracle::{leaves, DictStateReader};
use serde_json::{json, Value};
use starknet_api::{
    block::{
        BlockHash, BlockHashAndNumber, BlockInfo, BlockNumber, BlockTimestamp, GasPrice,
        GasPriceVector, GasPrices, NonzeroGasPrice, StarknetVersion,
    },
    contract_class::SierraVersion,
    core::{ChainId, ClassHash, CompiledClassHash, ContractAddress, Nonce},
    data_availability::DataAvailabilityMode,
    executable_transaction::{AccountTransaction as Account, InvokeTransaction as Invoke},
    execution_resources::GasAmount,
    state::StorageKey,
    transaction::{
        fields::{
            AllResourceBounds, ResourceBounds, Tip, TransactionSignature, ValidResourceBounds,
        },
        InvokeTransaction, InvokeTransactionV3, TransactionHash,
    },
    versioned_constants_logic::VersionedConstantsTrait,
};
use starknet_types_core::felt::Felt;
use std::{
    collections::HashMap,
    io::{self, BufRead},
    time::Instant,
};

fn felt(v: &Value) -> Felt {
    Felt::from_hex(v.as_str().unwrap()).unwrap()
}

fn addr(v: &Value) -> ContractAddress {
    felt(v).try_into().unwrap()
}

fn hex(v: &Value) -> u128 {
    u128::from_str_radix(v.as_str().unwrap().strip_prefix("0x").unwrap(), 16).unwrap()
}

// DictStateReader normally treats missing leaves as zero and computes V2
// during execution. Require explicit openings and use the preverified V2
// hashes supplied by the same parent witness as the C runner.
#[derive(Clone, Default)]
struct Parent {
    state: DictStateReader,
    hashes: HashMap<ClassHash, CompiledClassHash>,
    previous: HashMap<ClassHash, CompiledClassHash>,
}

impl StateReader for &Parent {
    fn get_storage_at(&self, a: ContractAddress, k: StorageKey) -> StateResult<Felt> {
        self.state
            .storage_view
            .get(&(a, k))
            .copied()
            .ok_or_else(|| StateError::StateReadError(format!("missing storage {a:?} {k:?}")))
    }
    fn get_nonce_at(&self, a: ContractAddress) -> StateResult<Nonce> {
        self.state
            .address_to_nonce
            .get(&a)
            .copied()
            .ok_or_else(|| StateError::StateReadError(format!("missing nonce {a:?}")))
    }
    fn get_class_hash_at(&self, a: ContractAddress) -> StateResult<ClassHash> {
        self.state
            .address_to_class_hash
            .get(&a)
            .copied()
            .ok_or_else(|| StateError::StateReadError(format!("missing class hash {a:?}")))
    }
    fn get_compiled_class(&self, h: ClassHash) -> StateResult<RunnableCompiledClass> {
        self.state.get_compiled_class(h)
    }
    fn get_compiled_class_hash(&self, h: ClassHash) -> StateResult<CompiledClassHash> {
        self.previous
            .get(&h)
            .or_else(|| self.hashes.get(&h))
            .copied()
            .ok_or(StateError::UndeclaredClassHash(h))
    }
    fn get_compiled_class_hash_v2(
        &self,
        h: ClassHash,
        _: &RunnableCompiledClass,
    ) -> StateResult<CompiledClassHash> {
        self.hashes
            .get(&h)
            .copied()
            .ok_or(StateError::UndeclaredClassHash(h))
    }
}

impl Parent {
    fn open(init: &Value) -> Self {
        let mut p = Self::default();
        for row in init["reads"].as_array().unwrap() {
            let a = addr(&row[1]);
            let value = felt(&row[3]);
            let previous = match row[0].as_str().unwrap() {
                "S" => p
                    .state
                    .storage_view
                    .insert((a, felt(&row[2]).try_into().unwrap()), value),
                "N" => p
                    .state
                    .address_to_nonce
                    .insert(a, Nonce(value))
                    .map(|v| v.0),
                "H" => p
                    .state
                    .address_to_class_hash
                    .insert(a, ClassHash(value))
                    .map(|v| v.0),
                _ => panic!("unsupported key"),
            };
            if let Some(old) = previous {
                assert_eq!(value, old);
            }
        }
        for row in init["classes"].as_array().unwrap() {
            let h = ClassHash(felt(&row[0]));
            let version = &row[4];
            let [a, b, c] = [0, 1, 2].map(|i| version[i].as_u64().unwrap());
            assert_eq!(row[2], [a, b, c] >= [1, 7, 0]);
            let class = CompiledClassV1::try_from_json_string(
                &row[3].to_string(),
                SierraVersion::new(a, b, c),
            )
            .unwrap_or_else(|e| panic!("class {h:?}: {e}"));
            assert!(p
                .state
                .class_hash_to_class
                .insert(h, RunnableCompiledClass::V1(class))
                .is_none());
            assert!(p
                .hashes
                .insert(h, CompiledClassHash(felt(&row[1])))
                .is_none());
        }
        p
    }

    fn apply(&mut self, changes: StateMaps) -> Vec<Value> {
        assert!(changes.compiled_class_hashes.is_empty() && changes.declared_contracts.is_empty());
        let mut diff = Vec::new();
        for ((a, k), v) in changes.storage {
            assert!(self.state.storage_view.insert((a, k), v).is_some());
            diff.push(json!([
                "S",
                Felt::from(a).to_hex_string(),
                Felt::from(k).to_hex_string(),
                v.to_hex_string()
            ]));
        }
        for (a, v) in changes.nonces {
            assert!(self.state.address_to_nonce.insert(a, v).is_some());
            diff.push(json!([
                "N",
                Felt::from(a).to_hex_string(),
                "0x0",
                v.0.to_hex_string()
            ]));
        }
        for (a, v) in changes.class_hashes {
            assert!(self.state.address_to_class_hash.insert(a, v).is_some());
            diff.push(json!([
                "H",
                Felt::from(a).to_hex_string(),
                "0x0",
                v.0.to_hex_string()
            ]));
        }
        diff
    }
}

fn context(row: &Value) -> BlockContext {
    assert_eq!(row["starknet_version"], "0.14.4");
    assert_eq!(row["l1_da_mode"], "BLOB");
    let version = StarknetVersion::V0_14_4;
    let prices = |unit: &str| {
        let price = |k: &str| NonzeroGasPrice::new(GasPrice(hex(&row[k][unit]))).unwrap();
        GasPriceVector {
            l1_gas_price: price("l1_gas_price"),
            l2_gas_price: price("l2_gas_price"),
            l1_data_gas_price: price("l1_data_gas_price"),
        }
    };
    let block = BlockInfo {
        block_number: BlockNumber(row["block_number"].as_u64().unwrap()),
        block_timestamp: BlockTimestamp(row["timestamp"].as_u64().unwrap()),
        starknet_version: version,
        sequencer_address: addr(&row["sequencer_address"]),
        gas_prices: GasPrices {
            strk_gas_prices: prices("price_in_fri"),
            eth_gas_prices: prices("price_in_wei"),
        },
        use_kzg_da: true,
    };
    let chain = ChainInfo {
        chain_id: ChainId::Mainnet,
        fee_token_addresses: FeeTokenAddresses {
            strk_fee_token_address: addr(&json!(
                "0x4718f5a0fc34cc1af16a1cdee98ffb20c31f5cd61d6ab07201858f4287c938d"
            )),
            eth_fee_token_address: addr(&json!(
                "0x49d36570d4e46f48e99674bd3fcc84644ddd6b96f7c741b1562b82f9e004dc7"
            )),
        },
        is_l3: false,
    };
    BlockContext::new(
        block,
        chain,
        VersionedConstants::get(&version).unwrap().clone(),
        BouncerConfig::default(),
    )
}

fn transaction(v: &Value) -> InvokeTransaction {
    assert_eq!(v["type"], "INVOKE");
    assert_eq!(v["version"], "0x3");
    assert_eq!(v["nonce_data_availability_mode"], "L1");
    assert_eq!(v["fee_data_availability_mode"], "L1");
    assert_eq!(v["account_deployment_data"], json!([]));
    assert_eq!(v["paymaster_data"], json!([]));
    if let Some(facts) = v.get("proof_facts") {
        assert_eq!(facts, &json!([]));
    }
    let words = |k: &str| {
        v[k].as_array()
            .unwrap()
            .iter()
            .map(felt)
            .collect::<Vec<_>>()
    };
    let bounds = |k: &str| {
        let r = &v["resource_bounds"][k];
        ResourceBounds {
            max_amount: GasAmount(hex(&r["max_amount"]).try_into().unwrap()),
            max_price_per_unit: GasPrice(hex(&r["max_price_per_unit"])),
        }
    };
    InvokeTransaction::V3(InvokeTransactionV3 {
        sender_address: addr(&v["sender_address"]),
        nonce: Nonce(felt(&v["nonce"])),
        calldata: words("calldata").into(),
        resource_bounds: ValidResourceBounds::AllResources(AllResourceBounds {
            l1_gas: bounds("l1_gas"),
            l2_gas: bounds("l2_gas"),
            l1_data_gas: bounds("l1_data_gas"),
        }),
        tip: Tip(hex(&v["tip"]).try_into().unwrap()),
        signature: TransactionSignature(words("signature").into()),
        nonce_data_availability_mode: DataAvailabilityMode::L1,
        fee_data_availability_mode: DataAvailabilityMode::L1,
        paymaster_data: Default::default(),
        account_deployment_data: Default::default(),
        proof_facts: Default::default(),
    })
}

fn receipt((hash, info): (&TransactionHash, &TransactionExecutionInfo)) -> Value {
    let events: Vec<_> = info
        .accumulated_sorted_events()
        .iter()
        .map(|e| {
            let keys: Vec<_> = e.content.keys.iter().map(|k| k.0.to_hex_string()).collect();
            let data: Vec<_> = e.content.data.0.iter().map(Felt::to_hex_string).collect();
            json!({
                "from_address": Felt::from(e.from_address).to_hex_string(),
                "keys": keys,
                "data": data,
            })
        })
        .collect();
    assert!(info.accumulated_sorted_l2_to_l1_messages().is_empty());
    let r = &info.receipt;
    let mut out = json!({
        "transaction_hash": hash.0.to_hex_string(),
        "events":events,"messages_sent":[],
        "execution_status":if info.is_reverted() {"REVERTED"} else {"SUCCEEDED"},
        "actual_fee":{"amount":format!("{:#x}",r.fee.0),"unit":"FRI"},
        "execution_resources":{"l1_gas":r.gas.l1_gas.0,"l2_gas":r.gas.l2_gas.0,"l1_data_gas":r.gas.l1_data_gas.0}
    });
    if let Some(reason) = &info.revert_error {
        out["revert_reason"] = reason.to_string().into();
    }
    out
}

struct RustOutput {
    ns: u64,
    hashes: Vec<TransactionHash>,
    infos: Vec<TransactionExecutionInfo>,
    summary: BlockExecutionSummary,
}

fn execute(
    parent: &Parent,
    ctx: &BlockContext,
    old: &BlockHashAndNumber,
    txs: &[InvokeTransaction],
) -> RustOutput {
    let batch = txs.to_vec();
    let block = ctx.clone();
    let number = block.block_info().block_number.0;
    let history = old.clone();
    let start = Instant::now();
    let mut executor = TransactionExecutor::pre_process_and_create(
        parent,
        block,
        Some(history),
        Default::default(),
    )
    .unwrap();
    let mut infos = Vec::with_capacity(batch.len());
    let mut hashes = Vec::with_capacity(batch.len());
    for (i, tx) in batch.into_iter().enumerate() {
        let invoke = Invoke::create(tx, &ChainId::Mainnet).unwrap();
        hashes.push(invoke.tx_hash);
        let account = AccountTransaction::new_with_default_flags(Account::Invoke(invoke));
        let (info, _) = executor
            .execute(&Transaction::Account(account))
            .unwrap_or_else(|e| panic!("block {number}, transaction {i}: {e:?}"));
        infos.push(info);
    }
    let summary = executor.finalize().unwrap();
    drop(executor);
    RustOutput {
        ns: start.elapsed().as_nanos() as u64,
        hashes,
        infos,
        summary,
    }
}

#[cfg(feature = "window-c")]
mod paired {
    use super::*;
    use blockifier_c as bf;

    pub fn compare(
        report: bf::CandidateReport,
        mut summary: BlockExecutionSummary,
        mut result: RustOutput,
    ) {
        for (c, tx) in report.candidate.receipts.iter().zip(&result.hashes) {
            assert_eq!(c.hash, starknet::felt(tx.0));
        }
        assert_eq!(summary.block_info, result.summary.block_info);
        assert_eq!(summary.state_diff, result.summary.state_diff);
        assert_eq!(
            summary.compressed_state_diff,
            result.summary.compressed_state_diff
        );
        assert_eq!(summary.initial_reads, result.summary.initial_reads);
        assert_eq!(summary.bouncer_weights, result.summary.bouncer_weights);
        assert_eq!(
            summary.casm_hash_computation_data_sierra_gas,
            result.summary.casm_hash_computation_data_sierra_gas
        );
        assert_eq!(
            summary.casm_hash_computation_data_proving_gas,
            result.summary.casm_hash_computation_data_proving_gas
        );
        // Rust materializes this vector from a HashMap.
        summary.compiled_class_hashes_for_migration.sort_unstable();
        result
            .summary
            .compiled_class_hashes_for_migration
            .sort_unstable();
        assert_eq!(
            summary.compiled_class_hashes_for_migration,
            result.summary.compiled_class_hashes_for_migration
        );
        check::report(&report, &result.infos, result.summary);
    }

    pub struct Runner<'a> {
        classes: node::Registry<'a>,
        session: bf::Session<'a>,
        workers: usize,
    }

    impl<'a> Runner<'a> {
        pub fn new(engine: &'a bf::Engine, init: &Value, workers: usize, chained: bool) -> Self {
            let pricing = if chained {
                bf::Pricing::Chained
            } else {
                bf::Pricing::Public
            };
            let mut classes = node::Registry::new(engine, pricing);
            for row in init["classes"].as_array().unwrap() {
                let version = [0, 1, 2].map(|i| row[4][i].as_u64().unwrap());
                classes
                    .insert_verified(
                        ClassHash(felt(&row[0])),
                        CompiledClassHash(felt(&row[1])),
                        version,
                        &row[3],
                    )
                    .unwrap();
            }
            Self {
                classes,
                workers,
                session: bf::Session::new(engine).unwrap(),
            }
        }

        // Counterfactual, never used to advance the archive parent. Exercise
        // both V1 rejection before registration and exact V2 migration.
        pub fn migration(
            &mut self,
            parent: &Parent,
            ctx: &BlockContext,
            old: &BlockHashAndNumber,
            payload: &[Account],
            txs: &[InvokeTransaction],
        ) {
            use starknet_api::contract_class::compiled_class_hash::{
                HashVersion, HashableCompiledClass,
            };
            let mut changed = parent.clone();
            let token = ctx.chain_info().fee_token_addresses.strk_fee_token_address;
            let hash = parent.get_class_hash_at(token).unwrap();
            let RunnableCompiledClass::V1(class) = parent.get_compiled_class(hash).unwrap() else {
                panic!()
            };
            let previous = class.hash(&HashVersion::V1);
            changed.previous.insert(hash, previous);
            assert!(self
                .classes
                .execute(
                    &mut self.session,
                    &changed,
                    ctx,
                    Some(old),
                    payload,
                    self.workers
                )
                .is_err());
            assert_eq!(self.classes.bind_v1(hash, &class).unwrap(), previous);
            let r = super::execute(&changed, ctx, old, txs);
            assert_eq!(
                r.summary.compiled_class_hashes_for_migration,
                vec![(parent.hashes[&hash], previous)]
            );
            let (_, c) = self.execute(&changed, ctx, old, payload);
            compare(c.report, c.summary, r);
        }

        pub fn execute(
            &mut self,
            parent: &Parent,
            ctx: &BlockContext,
            old: &BlockHashAndNumber,
            payload: &[Account],
        ) -> (u64, node::Output) {
            let start = Instant::now();
            let candidate = self
                .classes
                .execute(
                    &mut self.session,
                    parent,
                    ctx,
                    Some(old),
                    payload,
                    self.workers,
                )
                .unwrap_or_else(|e| panic!("block {:?}: {e:?}", ctx.block_info().block_number));
            (start.elapsed().as_nanos() as u64, candidate)
        }
    }
}

fn run() {
    let args: Vec<_> = std::env::args().skip(1).collect();
    let (workers, chained) = match args.as_slice() {
        [] => (0, false),
        [flag, n, ..]
            if flag == "--verify-c"
                && (args.len() == 2 || args.len() == 3 && args[2] == "--chained-os") =>
        {
            assert!(
                cfg!(feature = "window-c"),
                "build with the window-c feature"
            );
            let workers = n.parse::<usize>().unwrap();
            assert!((1..=64).contains(&workers));
            (workers, args.len() == 3)
        }
        _ => panic!("usage: window_rust [--verify-c WORKERS [--chained-os]]"),
    };
    let mut lines = io::stdin()
        .lock()
        .lines()
        .map(|line| serde_json::from_str::<Value>(&line.unwrap()).unwrap());
    let init = lines.next().unwrap();
    let mut parent = Parent::open(&init);
    let rounds = init["rounds"].as_u64().unwrap();
    assert!((1..=1000).contains(&rounds));
    #[cfg(feature = "window-c")]
    let engine = (workers != 0).then(|| blockifier_c::Engine::new().unwrap());
    #[cfg(feature = "window-c")]
    let mut runner = engine
        .as_ref()
        .map(|e| paired::Runner::new(e, &init, workers, chained));
    drop(init);
    for row in lines {
        let ctx = context(&row);
        let number = ctx.block_info().block_number.0;
        let old = BlockHashAndNumber {
            number: BlockNumber(number - 10),
            hash: BlockHash(felt(&row["delayed"])),
        };
        let txs: Vec<_> = row["transactions"]
            .as_array()
            .unwrap()
            .iter()
            .map(transaction)
            .collect();
        // Build the typed input once outside both clocks. The C executor
        // recomputes the hashes inside its timer, as the Rust run does.
        #[cfg(feature = "window-c")]
        let payload: Vec<_> = if runner.is_some() {
            txs.iter()
                .cloned()
                .map(|tx| Account::Invoke(Invoke::create(tx, &ChainId::Mainnet).unwrap()))
                .collect()
        } else {
            Vec::new()
        };
        let mut times = Vec::new();
        let mut retries = 0;
        let mut last = None;
        #[cfg(feature = "window-c")]
        let mut c_times = Vec::new();
        for round in 0..rounds {
            let rust = || execute(&parent, &ctx, &old, &txs);
            #[cfg(feature = "window-c")]
            let (result, other) = if let Some(runner) = &mut runner {
                let mut c = || runner.execute(&parent, &ctx, &old, &payload);
                let (result, (ns, candidate)) = if (number + round) % 2 == 0 {
                    (rust(), c())
                } else {
                    let first = c();
                    (rust(), first)
                };
                c_times.push(ns);
                (result, Some(candidate))
            } else {
                (rust(), None)
            };
            #[cfg(not(feature = "window-c"))]
            let result = rust();
            times.push(result.ns);
            if round + 1 == rounds {
                let receipts: Vec<_> = result
                    .hashes
                    .iter()
                    .zip(&result.infos)
                    .map(receipt)
                    .collect();
                last = Some((receipts, leaves(result.summary.state_diff.clone())));
            }
            #[cfg(feature = "window-c")]
            if let Some(node::Output { report, summary }) = other {
                retries = report.stats.retries;
                paired::compare(report, summary, result);
            }
        }
        #[cfg(feature = "window-c")]
        if row["check_migration"] == true {
            runner
                .as_mut()
                .unwrap()
                .migration(&parent, &ctx, &old, &payload, &txs);
        }
        let (receipts, changes) = last.unwrap();
        let diff = parent.apply(changes);
        #[cfg(not(feature = "window-c"))]
        let c_times: Vec<u64> = Vec::new();
        println!(
            "{}",
            json!({"number":number,"receipts":receipts,"diff":diff,"ns":times,
                            "workers":1,"migration_checked":row["check_migration"] == true,"retries":retries,"c_ns":c_times,"c_workers":workers,"chained_os":chained})
        );
    }
}

fn main() {
    std::thread::Builder::new()
        .stack_size(1 << 29)
        .spawn(run)
        .unwrap()
        .join()
        .unwrap();
}
