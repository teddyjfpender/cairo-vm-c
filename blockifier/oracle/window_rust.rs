//! Independent Rust Blockifier baseline for oracle/window.py. Consume only
//! parent openings, authenticated classes, block metadata and transactions.
//! With --verify-c WORKERS [--chained-os] run the same block through the
//! typed C adapter and compare its entire candidate on every timed pair.
//! Parallel read auditing is opt-in and reports verified Rust-only reads.

#[cfg(feature = "window-c")]
#[path = "bridge/capture.rs"]
mod capture;
#[cfg(feature = "window-c")]
#[path = "bridge/full.rs"]
mod full;
#[cfg(feature = "window-c")]
#[path = "bridge/receipt_pair.rs"]
mod receipt_pair;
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
    blockifier::{
        config::TransactionExecutorConfig,
        transaction_executor::{BlockExecutionSummary, TransactionExecutor},
    },
    blockifier_versioned_constants::VersionedConstants,
    bouncer::BouncerConfig,
    concurrency::worker_pool::WorkerPool,
    context::{BlockContext, ChainInfo, FeeTokenAddresses},
    execution::contract_class::{CompiledClassV0, CompiledClassV1, RunnableCompiledClass},
    state::{
        cached_state::{CachedState, StateMaps},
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
    sync::Arc,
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

// The driver authenticates the class bytes. Require the explicit null
// version for decoded Cairo 0 classes in both registries. A missing field
// or a zero compiled hash alone must never select the legacy loader.
fn class_metadata(row: &Value) -> (ClassHash, CompiledClassHash, Option<[u64; 3]>) {
    assert_eq!(row.as_array().unwrap().len(), 5);
    let hash = ClassHash(felt(&row[0]));
    let compiled = CompiledClassHash(felt(&row[1]));
    assert_ne!(hash.0, Felt::ZERO);
    let version = if row[4].is_null() {
        assert_eq!(compiled.0, Felt::ZERO);
        assert_eq!(row[2], false);
        assert!(row[3]["program"].is_object());
        None
    } else {
        assert_ne!(compiled.0, Felt::ZERO);
        let version = [0, 1, 2].map(|i| row[4][i].as_u64().unwrap());
        assert_eq!(row[2], version >= [1, 7, 0]);
        Some(version)
    };
    (hash, compiled, version)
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

// The Rust worker pool requires an owned, static reader. Both engines
// borrow the same immutable openings. Advance only with exclusive access.
#[derive(Clone)]
struct Reader(Arc<Parent>);
impl std::ops::Deref for Reader {
    type Target = Parent;
    fn deref(&self) -> &Parent {
        &self.0
    }
}
impl StateReader for Reader {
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
            // Legacy classes have a zero parent leaf and no V2 digest.
            .or_else(|| match self.state.class_hash_to_class.get(&h) {
                Some(RunnableCompiledClass::V0(_)) => Some(CompiledClassHash(Felt::ZERO)),
                _ => None,
            })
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
            p.insert_class(row);
        }
        p
    }

    fn insert_class(&mut self, row: &Value) {
        let (h, compiled, version) = class_metadata(row);
        let raw = row[3].to_string();
        let class = match version {
            Some([a, b, c]) => {
                assert!(self.hashes.insert(h, compiled).is_none());
                CompiledClassV1::try_from_json_string(&raw, SierraVersion::new(a, b, c))
                    .map(RunnableCompiledClass::V1)
            }
            None => CompiledClassV0::try_from_json_string(&raw).map(RunnableCompiledClass::V0),
        }
        .unwrap_or_else(|e| panic!("class {h:?}: {e}"));
        assert!(self.state.class_hash_to_class.insert(h, class).is_none());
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

#[test]
fn legacy_parent_has_no_migration_digest() {
    let row = json!(["0x1", "0x0", false, {
        "entry_points_by_type": {"CONSTRUCTOR": [], "EXTERNAL": [], "L1_HANDLER": []},
        "program": {
            "prime": "0x800000000000011000000000000000000000000000000000000000000000001",
            "builtins": [], "data": [], "hints": {}, "identifiers": {},
            "main_scope": "__main__", "reference_manager": {"references": []}
        }
    }, null]);
    let mut state = Parent::default();
    state.insert_class(&row);
    let parent = Reader(Arc::new(state));
    let hash = ClassHash(Felt::ONE);
    let class = parent.get_compiled_class(hash).unwrap();
    assert!(matches!(class, RunnableCompiledClass::V0(_)));
    assert_eq!(parent.get_compiled_class_hash(hash).unwrap().0, Felt::ZERO);
    assert!(parent.get_compiled_class_hash_v2(hash, &class).is_err());
    assert!(parent
        .get_compiled_class_hash(ClassHash(Felt::TWO))
        .is_err());
    for (index, value) in [(1, json!("0x1")), (2, json!(true)), (4, json!([1, 7, 0]))] {
        let mut bad = row.clone();
        bad[index] = value;
        assert!(std::panic::catch_unwind(|| class_metadata(&bad)).is_err());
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
    #[cfg_attr(not(feature = "window-c"), allow(dead_code))]
    witness: Option<StateMaps>,
}

type Pool<R> = Arc<WorkerPool<CachedState<R>>>;

fn execute<R: StateReader + Clone + Send + Sync + 'static>(
    pool: Option<&Pool<R>>,
    config: &TransactionExecutorConfig,
    parent: &R,
    ctx: &BlockContext,
    old: &BlockHashAndNumber,
    txs: &[InvokeTransaction],
    capture: bool,
) -> RustOutput {
    let batch = txs.to_vec();
    let block = ctx.clone();
    let number = block.block_info().block_number.0;
    let history = old.clone();
    let start = Instant::now();
    let mut executor = TransactionExecutor::pre_process_and_create_with_pool(
        parent.clone(),
        block,
        Some(history),
        config.clone(),
        pool.cloned(),
    )
    .unwrap();
    let mut infos = Vec::with_capacity(batch.len());
    let mut hashes = Vec::with_capacity(batch.len());
    let mut convert = |tx| {
        let invoke = Invoke::create(tx, &ChainId::Mainnet).unwrap();
        hashes.push(invoke.tx_hash);
        Transaction::Account(AccountTransaction::new_with_default_flags(Account::Invoke(
            invoke,
        )))
    };
    if pool.is_some() {
        let ready: Vec<_> = batch.into_iter().map(convert).collect();
        let results = executor.execute_txs(&ready, None);
        assert_eq!(results.len(), ready.len(), "short parallel block {number}");
        for (i, result) in results.into_iter().enumerate() {
            infos.push(
                result
                    .unwrap_or_else(|e| panic!("block {number}, transaction {i}: {e:?}"))
                    .0,
            );
        }
    } else {
        for (i, tx) in batch.into_iter().enumerate() {
            let (info, _) = executor
                .execute(&convert(tx))
                .unwrap_or_else(|e| panic!("block {number}, transaction {i}: {e:?}"));
            infos.push(info);
        }
    }
    // SNOS takes two live snapshots: the first discovers the keys,
    // the second includes the metadata reads forced through the cache.
    let witness = capture.then(|| {
        let state = executor.block_state.as_ref().unwrap();
        let raw = state.get_initial_reads().unwrap();
        let mut addresses = raw.get_contract_addresses();
        for id in [1u64, 2] {
            addresses.insert(Felt::from(id).try_into().unwrap());
        }
        for address in addresses {
            state.get_nonce_at(address).unwrap();
            state.get_class_hash_at(address).unwrap();
        }
        for &hash in raw.declared_contracts.keys() {
            state.get_compiled_class_hash(hash).unwrap();
        }
        let mut reads = state.get_initial_reads().unwrap();
        reads.declared_contracts.clear();
        reads
    });
    let summary = executor.finalize().unwrap();
    drop(executor);
    RustOutput {
        ns: start.elapsed().as_nanos() as u64,
        hashes,
        infos,
        summary,
        witness,
    }
}

#[cfg(feature = "window-c")]
mod paired {
    use super::*;
    use blockifier_c as bf;

    fn extra<K: Copy + Eq + std::hash::Hash, V: Eq + std::fmt::Debug>(
        reference: &HashMap<K, V>,
        reads: &HashMap<K, V>,
        get: impl Fn(K) -> StateResult<V>,
    ) -> usize {
        for (key, value) in reference {
            assert_eq!(
                reads.get(key),
                Some(value),
                "missing or changed parallel read"
            );
        }
        for (&key, value) in reads {
            if !reference.contains_key(&key) {
                assert_eq!(*value, get(key).unwrap(), "unverified speculative read");
            }
        }
        reads.len() - reference.len()
    }

    #[test]
    fn parallel_read_audit() {
        let reference = HashMap::from([(1, 7)]);
        let check = |values: &[(u32, u32)]| {
            extra(
                &reference,
                &values.iter().copied().collect(),
                |key| match key {
                    2 => Ok(9),
                    _ => Err(StateError::StateReadError("no opening".into())),
                },
            )
        };
        assert_eq!(check(&[(1, 7)]), 0);
        assert_eq!(check(&[(1, 7), (2, 9)]), 1);
        for (why, bad) in [
            ("missing serial key", vec![(2, 9)]),
            ("changed serial value", vec![(1, 8)]),
            ("wrong speculative value", vec![(1, 7), (2, 0)]),
            ("absent opening", vec![(1, 7), (3, 0)]),
        ] {
            assert!(std::panic::catch_unwind(|| check(&bad)).is_err(), "{why}");
        }
    }

    // Keep exact comparison as the default. In audit mode perform a third,
    // untimed serial Rust execution. Its read set must equal C's exactly.
    // Accept only a parallel Rust superset verified against the same parent.
    // Additional storage accesses can induce extra contract and class trie
    // reads in get_os_initial_reads. Report their counts separately.
    pub fn audit_reads(
        parent: &Reader,
        reference: StateMaps,
        c: &StateMaps,
        parallel: &mut StateMaps,
    ) -> [usize; 4] {
        assert_eq!(c, &reference, "C reads differ from serial Rust");
        let counts = read_extras(parent, &reference, parallel);
        // Normalize only the untimed comparison of finalization reads.
        *parallel = reference;
        counts
    }

    pub fn read_extras(parent: &Reader, reference: &StateMaps, parallel: &StateMaps) -> [usize; 4] {
        assert_eq!(parallel.declared_contracts, reference.declared_contracts);
        [
            extra(&reference.storage, &parallel.storage, |(a, k)| {
                parent.get_storage_at(a, k)
            }),
            extra(&reference.nonces, &parallel.nonces, |a| {
                parent.get_nonce_at(a)
            }),
            extra(&reference.class_hashes, &parallel.class_hashes, |a| {
                parent.get_class_hash_at(a)
            }),
            extra(
                &reference.compiled_class_hashes,
                &parallel.compiled_class_hashes,
                |h| parent.get_compiled_class_hash(h),
            ),
        ]
    }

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
        pub(super) classes: node::Registry<'a>,
        pub(super) session: bf::Session<'a>,
        pub(super) workers: usize,
    }

    impl<'a> Runner<'a> {
        pub fn new(engine: &'a bf::Engine, init: &Value, workers: usize, chained: bool) -> Self {
            let pricing = if chained {
                bf::Pricing::Chained
            } else {
                bf::Pricing::Public
            };
            let classes = node::Registry::new(engine, pricing);
            let mut runner = Self {
                classes,
                workers,
                session: {
                    let mut session = bf::Session::new(engine).unwrap();
                    session.capture_execution_reads(init["capture"] == true);
                    session.full_receipts(init["full_receipts"] == true || init["execution_only"] == true);
                    session
                },
            };
            for row in init["classes"].as_array().unwrap() {
                runner.insert_class(row);
            }
            runner
        }

        pub fn insert_class(&mut self, row: &Value) {
            let (h, compiled, version) = class_metadata(row);
            match version {
                Some(v) => self.classes.insert_verified(h, compiled, v, &row[3]),
                None => self.classes.insert_legacy_verified(h, &row[3]),
            }
            .unwrap_or_else(|e| panic!("class {h:?}: {e}"));
        }

        // PR #1185's two archive controls, outside both clocks. Changing
        // both readers together would leave a differential check blind.
        pub fn controls(
            &mut self,
            parent: &Reader,
            ctx: &BlockContext,
            old: &BlockHashAndNumber,
            payload: &[Account],
            reference: &RustOutput,
        ) {
            use starknet_api::abi::abi_utils::get_fee_token_var_address;
            let Account::Invoke(tx) = &payload[0] else { panic!() };
            let InvokeTransaction::V3(tx) = &tx.tx else { panic!() };
            let slot = (ctx.chain_info().fee_token_addresses.strk_fee_token_address,
                        get_fee_token_var_address(tx.sender_address));
            let mut corrupt = (**parent).clone();
            let balance = corrupt.state.storage_view.get_mut(&slot).unwrap();
            *balance += Felt::ONE;
            let forged = Reader(Arc::new(corrupt));
            let (_, wrong) = self.execute(&forged, ctx, old, payload);
            assert_ne!(wrong.summary.state_diff, reference.summary.state_diff,
                       "one-unit balance corruption escaped");
            let mut missing = Arc::try_unwrap(forged.0).ok().unwrap();
            missing.state.storage_view.remove(&slot).unwrap();
            let missing = Reader(Arc::new(missing));
            assert!(missing.get_storage_at(slot.0, slot.1).is_err());
            assert!(self.classes.execute(
                &mut self.session, missing, ctx, Some(old), payload, self.workers,
            ).is_err(), "unopened balance escaped");
        }

        // Counterfactual, never used to advance the archive parent. Exercise
        // both V1 rejection before registration and exact V2 migration.
        pub fn migration(
            &mut self,
            parent: &Reader,
            ctx: &BlockContext,
            old: &BlockHashAndNumber,
            payload: &[Account],
            txs: &[InvokeTransaction],
        ) {
            use starknet_api::contract_class::compiled_class_hash::{
                HashVersion, HashableCompiledClass,
            };
            let mut changed = (**parent).clone();
            let token = ctx.chain_info().fee_token_addresses.strk_fee_token_address;
            let hash = parent.get_class_hash_at(token).unwrap();
            let RunnableCompiledClass::V1(class) = parent.get_compiled_class(hash).unwrap() else {
                panic!()
            };
            let previous = class.hash(&HashVersion::V1);
            changed.previous.insert(hash, previous);
            let changed = Reader(Arc::new(changed));
            assert!(self
                .classes
                .execute(
                    &mut self.session,
                    changed.clone(),
                    ctx,
                    Some(old),
                    payload,
                    self.workers
                )
                .is_err());
            assert_eq!(self.classes.bind_v1(hash, &class).unwrap(), previous);
            let r = super::execute(None, &Default::default(), &changed, ctx, old, txs, false);
            assert_eq!(
                r.summary.compiled_class_hashes_for_migration,
                vec![(parent.hashes[&hash], previous)]
            );
            let (_, c) = self.execute(&changed, ctx, old, payload);
            compare(c.report, c.summary, r);
        }

        pub fn execute<R: StateReader + Sync + Clone>(
            &mut self,
            parent: &R,
            ctx: &BlockContext,
            old: &BlockHashAndNumber,
            payload: &[Account],
        ) -> (u64, node::Output) {
            let start = Instant::now();
            let candidate = self
                .classes
                .execute(
                    &mut self.session,
                    parent.clone(),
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
    let mut args: Vec<_> = std::env::args().skip(1).collect();
    #[cfg(feature = "window-c")]
    if args.first().map(String::as_str) == Some("--signed-full") {
        return receipt_pair::signed::run(&args);
    }
    let directory = if args.len() >= 2 && args[args.len() - 2] == "--capture-dir" {
        let path = std::path::PathBuf::from(args.pop().unwrap());
        args.pop();
        Some(path)
    } else {
        None
    };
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
        _ => panic!("usage: window_rust [--verify-c WORKERS [--chained-os] [--capture-dir DIR]]"),
    };
    let mut lines = io::stdin()
        .lock()
        .lines()
        .map(|line| serde_json::from_str::<Value>(&line.unwrap()).unwrap());
    let mut init = lines.next().unwrap();
    let mut initial = Parent::open(&init);
    let rust_workers = init.get("rust_workers").map_or(1, |w| w.as_u64().unwrap());
    assert!((1..=64).contains(&rust_workers));
    let audit_reads = init["audit_reads"] == true;
    let capture = directory.is_some();
    let full = init["full_receipts"] == true;
    let owned = init["owned_receipts"] == true;
    assert!(!owned || full);
    let execution_only = init["execution_only"] == true;
    assert!(!execution_only || (!capture && !full));
    if full || execution_only {
        assert!(workers > 0 && workers == rust_workers as usize);
        assert!(rust_workers == 1 || audit_reads);
    }
    init["capture"] = (capture || full).into();
    assert!(!capture || (workers > 0 && (rust_workers == 1 || audit_reads)));
    assert!(!audit_reads || (workers > 0 && rust_workers > 1));
    let mut config = TransactionExecutorConfig::default();
    config.concurrency_config.enabled = rust_workers > 1;
    config.concurrency_config.n_workers = rust_workers as usize;
    config.concurrency_config.chunk_size = 64;
    let pool =
        (rust_workers > 1).then(|| Arc::new(WorkerPool::start(&config.get_worker_pool_config())));
    let rounds = init["rounds"].as_u64().unwrap();
    assert!((1..=1000).contains(&rounds));
    assert!(!capture || rounds == 1, "one publication per block");
    #[cfg(feature = "window-c")]
    let engine = (workers != 0).then(|| blockifier_c::Engine::new().unwrap());
    #[cfg(feature = "window-c")]
    let mut runner = engine
        .as_ref()
        .map(|e| paired::Runner::new(e, &init, workers, chained));
    // Build both registries before either clock starts. In streaming
    // mode the expanded JSON for only one class needs to stay live.
    if let Some(count) = init.get("streamed_classes") {
        assert!(init["classes"].as_array().unwrap().is_empty());
        for _ in 0..count.as_u64().unwrap() {
            let row = lines.next().expect("missing class");
            initial.insert_class(&row);
            #[cfg(feature = "window-c")]
            if let Some(candidate) = &mut runner {
                candidate.insert_class(&row);
            }
        }
    }
    let mut parent = Reader(Arc::new(initial));
    drop(init);
    while let Some(row) = lines.next() {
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
        #[allow(unused_mut)]
        let mut full_samples = Vec::<Value>::new();
        let mut retries = 0;
        let mut speculative = Vec::<[usize; 4]>::new();
        let mut last = None;
        #[cfg(feature = "window-c")]
        let mut c_times = Vec::new();
        #[cfg(feature = "window-c")]
        let mut staged = None;
        for round in 0..rounds {
            #[cfg(feature = "window-c")]
            if full {
                let anchor: capture::Anchor = serde_json::from_value(row["anchor"].clone()).unwrap();
                let pair = receipt_pair::measure(
                    runner.as_mut().unwrap(), pool.as_ref(), &config, &parent,
                    &ctx, &old, &txs, &payload, anchor, (number + round) % 2 == 0, owned,
                );
                let serial = audit_reads.then(|| execute(
                    None, &Default::default(), &parent, &ctx, &old, &txs, true,
                ));
                let strict = serial.as_ref().unwrap_or(&pair.rust);
                let extra = if audit_reads {
                    assert_eq!(pair.c_capture.reads(), strict.witness.as_ref().unwrap());
                    assert_eq!(pair.rust.infos, strict.infos);
                    assert_eq!(pair.rust.hashes, strict.hashes);
                    paired::read_extras(&parent, pair.c_capture.reads(), pair.rust_capture.reads())
                } else {
                    assert_eq!(pair.c_capture.reads(), pair.rust_capture.reads());
                    [0; 4]
                };
                if number == 20_061_000 && round == 0 {
                    runner.as_mut().unwrap().controls(&parent, &ctx, &old, &payload, strict);
                }
                full_samples.push(pair.sample(extra));
                times.push(pair.rust.ns);
                c_times.push(pair.c_ns);
                if round + 1 == rounds {
                    // Independent archive checks consume the C-origin records.
                    let receipts = pair.c_hashes.iter().zip(&pair.c_infos).map(receipt).collect();
                    last = Some((receipts, leaves(pair.c.summary.state_diff.clone())));
                }
                if capture {
                    let shadow = capture::Retained::retain(
                        anchor, anchor, &pair.c, &parent, capture::Native {
                            hashes: &strict.hashes, infos: &strict.infos,
                            hydrated: strict.witness.as_ref().unwrap(), excluded: 0,
                        },
                    ).unwrap();
                    staged = Some(pair.c_capture.checked(shadow));
                }
                let mut result = pair.rust;
                if let Some(serial) = serial {
                    speculative.push(paired::audit_reads(
                        &parent, serial.summary.initial_reads, &pair.c.summary.initial_reads,
                        &mut result.summary.initial_reads,
                    ));
                }
                retries = pair.c.report.stats.retries;
                paired::compare(pair.c.report, pair.c.summary, result);
                continue;
            }
            let rust = || {
                execute(
                    pool.as_ref(),
                    &config,
                    &parent,
                    &ctx,
                    &old,
                    &txs,
                    capture && !audit_reads,
                )
            };
            #[cfg(feature = "window-c")]
            let (result, other) = if let Some(runner) = &mut runner {
                let mut c = || {
                    if execution_only {
                        let (ns, candidate, records) =
                            receipt_pair::execute_typed(runner, &parent, &ctx, &old, &payload);
                        (ns, candidate, Some(records))
                    } else {
                        let (ns, candidate) = runner.execute(&parent, &ctx, &old, &payload);
                        (ns, candidate, None)
                    }
                };
                let (result, (ns, candidate, records)) = if (number + round) % 2 == 0 {
                    (rust(), c())
                } else {
                    let first = c();
                    (rust(), first)
                };
                if let Some((hashes, infos)) = records {
                    receipt_pair::check(txs.len(), number, &candidate, &hashes, &infos, &result);
                    if number == 20_061_000 && round == 0 {
                        runner.controls(&parent, &ctx, &old, &payload, &result);
                    }
                }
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
            if let Some(c) = other {
                let serial = audit_reads.then(|| {
                    execute(
                        None,
                        &Default::default(),
                        &parent,
                        &ctx,
                        &old,
                        &txs,
                        capture,
                    )
                });
                if capture {
                    let strict = serial.as_ref().unwrap_or(&result);
                    let native = capture::Native {
                        hashes: &strict.hashes,
                        infos: &strict.infos,
                        hydrated: strict.witness.as_ref().unwrap(),
                        excluded: 0,
                    };
                    let anchor: capture::Anchor =
                        serde_json::from_value(row["anchor"].clone()).unwrap();
                    staged = Some(
                        capture::Retained::retain(anchor, anchor, &c, &parent, native)
                            .unwrap_or_else(|e| panic!("capture at {number}: {e}")),
                    );
                    // Advance using C's own normalized effects. The Python
                    // process independently checks these against the trie.
                    last.as_mut().unwrap().1 = leaves(c.summary.state_diff.clone());
                }
                let node::Output { report, summary } = c;
                retries = report.stats.retries;
                let mut result = result;
                if let Some(serial) = serial {
                    speculative.push(paired::audit_reads(
                        &parent,
                        serial.summary.initial_reads,
                        &summary.initial_reads,
                        &mut result.summary.initial_reads,
                    ));
                }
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
        let diff = Arc::get_mut(&mut parent.0)
            .expect("worker retained parent")
            .apply(changes);
        #[cfg(not(feature = "window-c"))]
        let c_times: Vec<u64> = Vec::new();
        println!(
            "{}",
            json!({"number":number,"receipts":receipts,"diff":diff,"ns":times,"full_samples":full_samples,"execution_only":execution_only,
                            "workers":rust_workers,"speculative":speculative,"migration_checked":row["check_migration"] == true,"retries":retries,"c_ns":c_times,"c_workers":workers,"chained_os":chained})
        );
        #[cfg(feature = "window-c")]
        if let Some(dir) = &directory {
            // The independent verifier sends the archive anchor and order
            // only after checking all commitments, state root and block hash.
            // An aborted verifier cannot publish the candidate it rejected.
            let ack = lines.next().expect("missing verified anchor");
            let anchor: capture::Anchor = serde_json::from_value(ack["verified"].clone()).unwrap();
            let order: Vec<_> = ack["order"].as_array().unwrap().iter().map(felt).collect();
            let bound = staged
                .take()
                .unwrap()
                .bind(&anchor, anchor, &order)
                .unwrap();
            let path = bound.publish(dir).unwrap();
            println!(
                "{}",
                json!({"stored":number,"bytes":path.metadata().unwrap().len()})
            );
        }
    }
    if let Some(pool) = pool {
        Arc::into_inner(pool)
            .expect("executor retained worker pool")
            .join();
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

/// Replay the verified input stream through the native producer's live
/// observation port. This is compiled only by the node integration tests.
/// No candidate outputs are in this input and no stored capture drives
/// execution. Advance the parent exclusively from serial Rust effects.
#[cfg(all(test, not(feature = "window-c")))]
pub(crate) fn replay_live(
    input: impl BufRead,
    mut observe: impl FnMut(
        &Value,
        &dyn StateReader,
        &dyn Fn() -> StateResult<StateMaps>,
        &[(Felt, &TransactionExecutionInfo)],
    ),
) {
    let mut lines = input
        .lines()
        .map(|line| serde_json::from_str::<Value>(&line.unwrap()).unwrap());
    let mut parent = Reader(Arc::new(Parent::open(&lines.next().unwrap())));
    for number in 20_061_000..=20_061_099 {
        let row = lines.next().expect("truncated replay input");
        let ctx = context(&row);
        assert_eq!(ctx.block_info().block_number.0, number);
        let old = BlockHashAndNumber {
            number: BlockNumber(number - 10),
            hash: BlockHash(felt(&row["delayed"])),
        };
        let mut executor = TransactionExecutor::pre_process_and_create(
            parent.clone(),
            ctx,
            Some(old),
            TransactionExecutorConfig::default(),
        )
        .unwrap();
        let mut records = Vec::new();
        for input in row["transactions"].as_array().unwrap() {
            let tx = Invoke::create(transaction(input), &ChainId::Mainnet).unwrap();
            let hash = tx.tx_hash.0;
            let tx = Transaction::Account(AccountTransaction::new_with_default_flags(
                Account::Invoke(tx),
            ));
            records.push((hash, executor.execute(&tx).unwrap().0));
        }
        let included: Vec<_> = records.iter().map(|(h, info)| (*h, info)).collect();
        let state = executor.block_state.as_ref().unwrap();
        observe(
            &row["anchor"],
            state,
            &|| state.get_initial_reads(),
            &included,
        );
        let summary = executor.finalize().unwrap();
        drop(executor);
        Arc::get_mut(&mut parent.0)
            .unwrap()
            .apply(leaves(summary.state_diff));
    }
    assert!(lines.next().is_none(), "unexpected replay suffix");
}
