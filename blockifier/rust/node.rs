//! In-process backend for a node with a pinned Blockifier StateReader.
//! Include alongside starknet.rs. The caller authenticates the class bytes,
//! compiled V2 hash and Sierra version before populating the registry.
//! Use only with standard constants of the pinned files and authenticated V2 classes.
//! Construct a clean BlockContext without application-specific overrides.
//! What an application changed in Blockifier itself cannot be seen from here.
use super::starknet::{self, felt, Error};
use blockifier::{
    blockifier::transaction_executor::BlockExecutionSummary,
    blockifier_versioned_constants::VersionedConstants,
    bouncer::{BouncerConfig, BouncerWeights, CasmHashComputationData},
    context::BlockContext,
    state::{cached_state::StateMaps, errors::StateError, state_api::StateReader},
};
use blockifier_c::{self as bf, Felt as Word};
use sha2::{Digest, Sha256};
use starknet_api::{
    block::{BlockHashAndNumber, StarknetVersion},
    contract_class::{ContractClass, SierraVersion},
    core::{ClassHash, CompiledClassHash, Nonce},
    executable_transaction::AccountTransaction,
    execution_resources::GasAmount,
    transaction::DeclareTransaction,
    versioned_constants_logic::VersionedConstantsTrait,
};
use starknet_types_core::felt::Felt;
use std::{collections::HashMap, sync::OnceLock};

fn field(v: Word) -> Felt {
    Felt::from_bytes_be(&v.to_bytes_be())
}

/// Whether the node's Blockifier has the constants from which the C tables were made.
/// A version that is not released has other numbers from one commit to the next under
/// the same name. The second file of 0.14.4 differs only in the limit of 1,000 events,
/// and the C executor stops at the same number.
fn pinned(version: &StarknetVersion) -> bool {
    static KNOWN: OnceLock<[bool; 2]> = OnceLock::new();
    let known = KNOWN.get_or_init(|| {
        let has = |version, pins: &[&str]| {
            VersionedConstants::json_str(&version).is_ok_and(|text| {
                let digest = Sha256::digest(text.as_bytes());
                let hex: String = digest.iter().map(|b| format!("{b:02x}")).collect();
                pins.contains(&hex.as_str())
            })
        };
        [
            has(
                StarknetVersion::V0_14_4,
                &[
                    "667326aa18078a851ba874e8316c9375a23efab5c0a8f7eceb530617ca046038",
                    "10b3e75f1413fb232525a7ee58375bc0e7b867a12828d9574ec84b05d7e3c6d3",
                ],
            ),
            has(
                StarknetVersion::V0_14_5,
                &["fdec494fd9f2e35d426e251171350411a2bbcf419fb713caf6dab96df581d333"],
            ),
        ]
    });
    match version {
        StarknetVersion::V0_14_4 => known[0],
        StarknetVersion::V0_14_5 => known[1],
        _ => false,
    }
}

/// Effects and the native finalization object are returned together. The
/// caller must check the expected commitments before publishing either.
pub struct Output {
    pub report: bf::CandidateReport,
    pub summary: BlockExecutionSummary,
}

struct Image<'a> {
    class: bf::Class<'a>,
    hash: bf::Resources,
    compiled: Word,
    v1: Option<Word>,
    migration: bf::Resources,
    version: [u64; 3],
}

impl Image<'_> {
    // CASM digests do not commit to the source Sierra version.
    fn matches_version(&self, supplied: &SierraVersion) -> bool {
        let [a, b, c] = self.version;
        *supplied == SierraVersion::new(a, b, c)
    }
}

pub struct Registry<'a> {
    engine: &'a bf::Engine,
    pricing: bf::Pricing,
    entries: HashMap<Word, Image<'a>>,
    large: usize,
}

impl<'a> Registry<'a> {
    pub fn new(engine: &'a bf::Engine, pricing: bf::Pricing) -> Self {
        Self {
            engine,
            pricing,
            entries: HashMap::new(),
            large: 0,
        }
    }

    /// What [`bf::Parent::large`] says for every block: how much address space a second
    /// worker may take for a transaction that needs more than the usual limits. It is 0,
    /// so none, until a node says otherwise.
    pub fn allow_large(&mut self, bytes: usize) {
        self.large = bytes;
    }

    /// A cache belongs to a single engine and OS cost model. Supply V2
    /// here even for an image that still has its V1 hash in storage.
    pub fn insert_verified(
        &mut self,
        hash: ClassHash,
        compiled: CompiledClassHash,
        version: [u64; 3],
        raw: &serde_json::Value,
    ) -> Result<(), String> {
        let key = felt(hash.0);
        if hash.0 == Felt::ZERO || compiled.0 == Felt::ZERO || self.entries.contains_key(&key) {
            return Err("invalid or duplicate class identity".into());
        }
        let (class, cost, migration) = bf::casm::compile_for(self.engine, raw, self.pricing)?;
        // Only on installation. Bind the exact CASM to the expected digest
        // and reject a pricing model inconsistent with the linked executor.
        // The hot path uses the cached C estimates, never the Rust estimator.
        use blockifier::execution::{
            call_info::OpcodeName,
            contract_class::{CompiledClassV1, RunnableCompiledClass},
        };
        use cairo_vm::types::builtin_name::BuiltinName;
        use starknet_api::contract_class::compiled_class_hash::{
            HashVersion, HashableCompiledClass,
        };
        let [a, b, c] = version;
        let parsed =
            CompiledClassV1::try_from_json_string(&raw.to_string(), SierraVersion::new(a, b, c))
                .map_err(|e| format!("invalid CASM: {e}"))?;
        if parsed.hash(&HashVersion::V2) != compiled {
            return Err("CASM V2 digest mismatch".into());
        }
        let expected = RunnableCompiledClass::V1(parsed).estimate_casm_hash_computation_resources();
        let vm = &expected.vm_resources;
        if cost.steps != vm.n_steps as u64
            || cost.holes != vm.n_memory_holes as u64
            || cost.builtins[2]
                != vm
                    .builtin_instance_counter
                    .get(&BuiltinName::range_check)
                    .copied()
                    .unwrap_or(0) as u64
            || cost.blake
                != expected
                    .opcode_instance_counter
                    .get(&OpcodeName::blake)
                    .copied()
                    .unwrap_or(0) as u64
        {
            return Err("CASM pricing does not match linked Blockifier".into());
        }
        self.entries.insert(
            key,
            Image {
                class,
                hash: cost,
                compiled: felt(compiled.0),
                v1: None,
                migration,
                version,
            },
        );
        Ok(())
    }

    /// Permit migration only for this exact CASM and its two digests.
    /// Do this once at installation. A later parent may already contain V2.
    pub fn bind_v1(
        &mut self,
        hash: ClassHash,
        class: &blockifier::execution::contract_class::CompiledClassV1,
    ) -> Result<CompiledClassHash, String> {
        use starknet_api::contract_class::compiled_class_hash::{
            HashVersion, HashableCompiledClass,
        };
        let image = self
            .entries
            .get_mut(&felt(hash.0))
            .ok_or("class not installed")?;
        if image.class.is_legacy() || !image.matches_version(&class.sierra_version) {
            return Err("migration identity mismatch".into());
        }
        let previous = class.hash(&HashVersion::V1);
        if previous.0 == Felt::ZERO
            || felt(previous.0) == image.compiled
            || felt(class.hash(&HashVersion::V2).0) != image.compiled
        {
            return Err("migration identity mismatch".into());
        }
        image.v1 = Some(felt(previous.0));
        Ok(previous)
    }

    /// Load an authenticated, decompressed Cairo 0 program. A zero compiled
    /// hash alone cannot distinguish an undeclared class from a legacy one.
    pub fn insert_legacy_verified(
        &mut self,
        hash: ClassHash,
        raw: &serde_json::Value,
    ) -> Result<(), String> {
        let key = felt(hash.0);
        if hash.0 == Felt::ZERO || self.entries.contains_key(&key) {
            return Err("invalid or duplicate class identity".into());
        }
        let (class, cost, _) = bf::legacy::compile_with_costs(self.engine, raw)?;
        self.entries.insert(
            key,
            Image {
                class,
                hash: cost,
                compiled: Word::default(),
                v1: None,
                migration: bf::Resources::default(),
                version: [0, 0, 0],
            },
        );
        Ok(())
    }

    /// Execute without modifying the node. Bind the history height and the
    /// hash of each envelope. For mixed payloads the caller must authenticate
    /// L1 messages, their order and fees with its L1 provider first. On error
    /// discard the entire candidate.
    pub fn execute<R: StateReader + Sync>(
        &self,
        session: &mut bf::Session<'_>,
        reader: R,
        ctx: &BlockContext,
        old: Option<&BlockHashAndNumber>,
        payload: &[impl starknet::Envelope],
        workers: usize,
    ) -> Result<Output, Error> {
        let info = ctx.block_info();
        let chain = ctx.chain_info();
        if !std::ptr::eq(session.engine(), self.engine)
            || chain.is_l3
            || info.block_number.0.checked_sub(10) != old.map(|o| o.number.0)
        {
            return Err(Error::UnsupportedBlock);
        }
        starknet::version(info)?;
        if !pinned(&info.starknet_version) {
            return Err(Error::UnsupportedBlock);
        }
        let standard =
            VersionedConstants::get(&info.starknet_version).map_err(|_| Error::UnsupportedBlock)?;
        let rules = ctx.versioned_constants();
        if !std::sync::Arc::ptr_eq(&rules.os_constants, &standard.os_constants)
            || !std::sync::Arc::ptr_eq(&rules.os_resources, &standard.os_resources)
            || !std::ptr::eq(
                rules.vm_resource_fee_cost(),
                standard.vm_resource_fee_cost(),
            )
            || rules.tx_event_limits != standard.tx_event_limits
            || rules.deprecated_l2_resource_gas_costs != standard.deprecated_l2_resource_gas_costs
            || rules.archival_data_gas_costs != standard.archival_data_gas_costs
            || rules.allocation_cost != standard.allocation_cost
            || rules.segment_arena_cells != standard.segment_arena_cells
            || rules.comprehensive_state_diff != standard.comprehensive_state_diff
            || rules.block_direct_execute_call != standard.block_direct_execute_call
            || rules.ignore_inner_event_resources != standard.ignore_inner_event_resources
            || rules.strip_vm_frames_in_sierra_gas != standard.strip_vm_frames_in_sierra_gas
            || rules.block_casm_hash_v1_declares != standard.block_casm_hash_v1_declares
            || !rules.enable_stateful_compression
            || rules.min_sierra_version_for_sierra_gas != standard.min_sierra_version_for_sierra_gas
            || rules.max_recursion_depth != standard.max_recursion_depth
            || rules.invoke_tx_max_n_steps != standard.invoke_tx_max_n_steps
            || rules.validate_max_n_steps != standard.validate_max_n_steps
            || rules.enable_reverts != standard.enable_reverts
            || rules.enable_tip != standard.enable_tip
            || rules.ignore_user_l2_gas_bound != standard.ignore_user_l2_gas_bound
            || rules.disable_deploy_in_validation_mode != standard.disable_deploy_in_validation_mode
        {
            return Err(Error::UnsupportedBlock);
        }
        // This registry is scoped to one proposal. A declaration is first
        // visible through BF_DECLARED after its transaction commits. The
        // gateway has checked Sierra, ABI and the class hash. Rebind the
        // exact compiled payload to its V2 hash and calculate billable bytes.
        let mut pending = HashMap::new();
        for (i, tx) in payload.iter().enumerate() {
            let starknet::EnvelopeRef::Account(AccountTransaction::Declare(tx)) = tx.as_envelope()
            else {
                continue;
            };
            let reject = Error::UnsupportedTransaction(i);
            let DeclareTransaction::V3(envelope) = &tx.tx else {
                return Err(reject);
            };
            let class_info = &tx.class_info;
            let ContractClass::V1((_, version)) = &class_info.contract_class else {
                return Err(reject);
            };
            let key = felt(envelope.class_hash.0);
            let image = self.entries.get(&key).ok_or(reject)?;
            if image.class.is_legacy()
                || class_info.sierra_program_length == 0
                || *version != class_info.sierra_version
                || !image.matches_version(version)
                || image.compiled != felt(envelope.compiled_class_hash.0)
                || class_info.contract_class.compiled_class_hash() != envelope.compiled_class_hash
            {
                return Err(reject);
            }
            let bytes = class_info
                .bytecode_length()
                .checked_add(class_info.sierra_program_length)
                .and_then(|n| n.checked_mul(32))
                .and_then(|n| n.checked_add(class_info.abi_length))
                .ok_or(reject)?;
            if pending.insert(key, bytes).is_some() {
                return Err(reject);
            }
        }
        let tokens = &chain.fee_token_addresses;
        let b = starknet::block(
            info,
            &chain.chain_id,
            tokens.strk_fee_token_address,
            tokens.eth_fee_token_address,
        )?;
        let parent = Snapshot {
            reader,
            registry: self,
            pending,
            migrate: rules.enable_casm_hash_migration,
        };
        let cfg = config(&ctx.bouncer_config);
        let report = starknet::execute_verified_report(
            session,
            &parent,
            &b,
            old.map(|o| o.hash.0),
            &cfg,
            payload,
            workers,
        )?;
        if report.reverts.iter().any(|r| r.text.is_none()) {
            return Err(Error::UnsupportedBlock);
        }
        let summary = self
            .finalize(ctx, &cfg, &report.candidate)
            .ok_or(Error::UnsupportedBlock)?;
        Ok(Output { report, summary })
    }

    fn finalize(
        &self,
        ctx: &BlockContext,
        cfg: &bf::Config,
        c: &bf::Candidate,
    ) -> Option<BlockExecutionSummary> {
        // The bouncer charges a class only on the first surviving execution.
        // Reverted transaction bodies contribute reverted work, but their
        // classes do not become part of this set (see bouncer.c, attempt).
        const EXECUTE: i32 = 5;
        let mut sierra = CasmHashComputationData::default();
        let mut proving = CasmHashComputationData::default();
        let (mut s, mut p) = (c.weights.sierra_gas, c.weights.proving_gas);
        for receipt in &c.receipts {
            for call in &receipt.calls {
                if receipt.reverted && call.phase == EXECUTE {
                    continue;
                }
                let h = ClassHash(field(call.class_hash));
                if sierra
                    .class_hash_to_casm_hash_computation_gas
                    .contains_key(&h)
                {
                    continue;
                }
                let resource = &self.entries.get(&call.class_hash)?.hash;
                let (cs, cp) = cfg.class_gas(resource)?;
                sierra
                    .class_hash_to_casm_hash_computation_gas
                    .insert(h, GasAmount(cs));
                proving
                    .class_hash_to_casm_hash_computation_gas
                    .insert(h, GasAmount(cp));
                s = s.checked_sub(cs)?;
                p = p.checked_sub(cp)?;
            }
        }
        sierra.gas_without_casm_hash_computation = GasAmount(s);
        proving.gas_without_casm_hash_computation = GasAmount(p);
        let diff = |d: &[bf::Change]| maps(d.iter().map(|x| (x.key, x.after)));
        Some(BlockExecutionSummary {
            state_diff: diff(&c.diff)?.into(),
            compressed_state_diff: Some(diff(&c.compressed)?.into()),
            initial_reads: maps(c.os_reads.iter().copied())?,
            bouncer_weights: weights(c.weights),
            casm_hash_computation_data_sierra_gas: sierra,
            casm_hash_computation_data_proving_gas: proving,
            compiled_class_hashes_for_migration: c
                .diff
                .iter()
                .filter_map(|d| match d.key {
                    bf::Key::CompiledHash(_) if d.before != Word::ZERO => Some((
                        CompiledClassHash(field(d.after)),
                        CompiledClassHash(field(d.before)),
                    )),
                    _ => None,
                })
                .collect(),
            block_info: ctx.block_info().clone(),
        })
    }
}

struct Snapshot<'a, R> {
    reader: R,
    registry: &'a Registry<'a>,
    pending: HashMap<Word, usize>,
    migrate: bool,
}

impl<'a, R: StateReader> bf::Parent<'a> for Snapshot<'a, R> {
    fn read(&self, key: bf::Key) -> Option<Word> {
        use bf::Key::*;
        let db = &self.reader;
        Some(match key {
            Storage(a, k) => felt(
                db.get_storage_at(field(a).try_into().ok()?, field(k).try_into().ok()?)
                    .ok()?,
            ),
            Nonce(a) => felt(db.get_nonce_at(field(a).try_into().ok()?).ok()?.0),
            ClassHash(a) => felt(db.get_class_hash_at(field(a).try_into().ok()?).ok()?.0),
            CompiledHash(h) => felt(
                db.get_compiled_class_hash(starknet_api::core::ClassHash(field(h)))
                    .ok()?
                    .0,
            ),
            Declared(h) => {
                let hash = starknet_api::core::ClassHash(field(h));
                match db.get_compiled_class(hash) {
                    Ok(_) => Word::from(1u64),
                    Err(StateError::UndeclaredClassHash(missing)) if missing == hash => {
                        Word::default()
                    }
                    Err(_) => return None,
                }
            }
        })
    }
    fn large(&self) -> usize {
        self.registry.large
    }
    fn resolve(&self, hash: Word) -> Option<bf::Resolved<'a>> {
        let image = self.registry.entries.get(&hash)?;
        let key = ClassHash(field(hash));
        let expected = self.reader.get_compiled_class_hash(key).ok()?;
        let code_bytes = self.pending.get(&hash).copied().unwrap_or(0);
        let mut migration = None;
        let mut compiled_hash = image.compiled;
        if code_bytes != 0 {
            if expected.0 != Felt::ZERO
                || !matches!(self.reader.get_compiled_class(key),
                Err(StateError::UndeclaredClassHash(missing)) if missing == key)
            {
                return None;
            }
        } else if image.class.is_legacy() {
            if expected.0 != Felt::ZERO
                || !matches!(
                    self.reader.get_compiled_class(key).ok()?,
                    blockifier::execution::contract_class::RunnableCompiledClass::V0(_)
                )
            {
                return None;
            }
        } else if felt(expected.0) != image.compiled {
            if !self.migrate || image.v1 != Some(felt(expected.0)) {
                return None;
            }
            compiled_hash = felt(expected.0);
            migration = Some((image.compiled, image.migration));
        }
        Some(bf::Resolved {
            class: &image.class,
            compiled_hash,
            hash: image.hash,
            sierra: image.version >= [1, 7, 0],
            code_bytes,
            migration,
        })
    }
}

fn config(source: &BouncerConfig) -> bf::Config {
    let w = &source.block_max_capacity;
    let b = &source.builtin_instance_limits;
    bf::Config {
        capacity: bf::Weights {
            l1_gas: w.l1_gas as u64,
            message_words: w.message_segment_length as u64,
            events: w.n_events as u64,
            diff_size: w.state_diff_size as u64,
            sierra_gas: w.sierra_gas.0,
            transactions: w.n_txs as u64,
            proving_gas: w.proving_gas.0,
            receipt_l2_gas: w.receipt_l2_gas.0,
        },
        // Indexed by CvmBuiltin (0, 1 and 9 have no instance limit).
        instances: [
            0,
            0,
            b.range_check.get(),
            b.range_check96.get(),
            b.bitwise.get(),
            b.pedersen.get(),
            b.poseidon.get(),
            b.ecop.get(),
            b.keccak.get(),
            0,
            b.ecdsa.get(),
            b.add_mod.get(),
            b.mul_mod.get(),
        ],
        blake_instances: b.blake.get(),
    }
}

pub fn weights(w: bf::Weights) -> BouncerWeights {
    BouncerWeights {
        l1_gas: w.l1_gas as usize,
        message_segment_length: w.message_words as usize,
        n_events: w.events as usize,
        state_diff_size: w.diff_size as usize,
        sierra_gas: GasAmount(w.sierra_gas),
        n_txs: w.transactions as usize,
        proving_gas: GasAmount(w.proving_gas),
        receipt_l2_gas: GasAmount(w.receipt_l2_gas),
    }
}

/// Convert either the normal or the compressed delta for commitment, or
/// the ordered initial reads for the OS. Refuse invalid keys or duplicates.
pub fn maps(entries: impl IntoIterator<Item = (bf::Key, Word)>) -> Option<StateMaps> {
    let mut m = StateMaps::default();
    for (key, word) in entries {
        let value = field(word);
        let seen = match key {
            bf::Key::Storage(a, k) => m
                .storage
                .insert(
                    (field(a).try_into().ok()?, field(k).try_into().ok()?),
                    value,
                )
                .is_some(),
            bf::Key::Nonce(a) => m
                .nonces
                .insert(field(a).try_into().ok()?, Nonce(value))
                .is_some(),
            bf::Key::ClassHash(a) => m
                .class_hashes
                .insert(field(a).try_into().ok()?, ClassHash(value))
                .is_some(),
            bf::Key::CompiledHash(h) => m
                .compiled_class_hashes
                .insert(ClassHash(field(h)), CompiledClassHash(value))
                .is_some(),
            bf::Key::Declared(h) if value == Felt::ONE => m
                .declared_contracts
                .insert(ClassHash(field(h)), true)
                .is_some(),
            bf::Key::Declared(_) => return None,
        };
        if seen {
            return None;
        }
    }
    Some(m)
}

impl Output {
    /// Parent witness for the producer's SNOS execution capture. Call with
    /// the same pinned reader as execute. The delayed hash was written by
    /// preprocessing before the first transaction, so that cell is only
    /// backfilled at finalization in Blockifier. Alias allocation also
    /// happens after capture. Keep ordinary accesses to either contract.
    pub fn capture_reads(&self, parent: &impl StateReader) -> Result<StateMaps, StateError> {
        use bf::Key::{Declared, Storage};
        let invalid = || StateError::StateReadError("invalid or absent execution capture".into());
        let raw = self
            .report
            .candidate
            .execution_reads
            .as_ref()
            .ok_or_else(invalid)?;
        let delayed = self
            .summary
            .block_info
            .block_number
            .0
            .checked_sub(10)
            .map(|n| Storage(Word::ONE, Word::from(n)));
        let mut witness = maps(
            raw.iter()
                .copied()
                .filter(|&(key, _)| Some(key) != delayed && !matches!(key, Declared(_))),
        )
        .ok_or_else(invalid)?;
        let mut addresses = witness.get_contract_addresses();
        for id in [1u64, 2] {
            addresses.insert(Felt::from(id).try_into().map_err(|_| invalid())?);
        }
        // Reuse the hydrated, pinned values from finalization. Empty blocks
        // can have no alias contract access, so the two reserved addresses
        // may require additional metadata from the same snapshot.
        let reads = &self.summary.initial_reads;
        for a in addresses {
            let hash = match reads.class_hashes.get(&a) {
                Some(v) => *v,
                None => parent.get_class_hash_at(a)?,
            };
            let nonce = match reads.nonces.get(&a) {
                Some(v) => *v,
                None => parent.get_nonce_at(a)?,
            };
            if witness
                .class_hashes
                .insert(a, hash)
                .is_some_and(|x| x != hash)
                || witness.nonces.insert(a, nonce).is_some_and(|x| x != nonce)
            {
                return Err(invalid());
            }
        }
        for &(key, _) in raw {
            if let Declared(hash) = key {
                let h = ClassHash(field(hash));
                let value = *reads.compiled_class_hashes.get(&h).ok_or_else(invalid)?;
                if witness
                    .compiled_class_hashes
                    .insert(h, value)
                    .is_some_and(|x| x != value)
                {
                    return Err(invalid());
                }
            }
        }
        Ok(witness)
    }
}

/// Match the ordinary effects and call information available in both
/// executors. Native-only fields, including the per-call storage tracker,
/// must still come from the producer; never synthesize them from a receipt.
impl Output {
    /// Return the index of the first mismatched transaction, or the end
    /// of the common prefix if a receipt, result or hash is missing.
    pub fn check_native(
        &self,
        hashes: &[starknet_api::transaction::TransactionHash],
        infos: &[blockifier::transaction::objects::TransactionExecutionInfo],
    ) -> Result<(), usize> {
        let receipts = &self.report.candidate.receipts;
        let mut reverts = self.report.reverts.iter();
        for (i, ((receipt, hash), info)) in receipts.iter().zip(hashes).zip(infos).enumerate() {
            let gas = info.receipt.gas;
            let da = info.receipt.da_gas;
            if receipt.hash != felt(hash.0)
                || receipt.reverted != info.is_reverted()
                || receipt.fee != felt(info.receipt.fee.0.into())
                || [receipt.gas.l1, receipt.gas.l2, receipt.gas.data]
                    != [gas.l1_gas.0, gas.l2_gas.0, gas.l1_data_gas.0]
                || [receipt.da.l1, receipt.da.l2, receipt.da.data]
                    != [da.l1_gas.0, da.l2_gas.0, da.l1_data_gas.0]
                || !matching_fee_inputs(&receipt.usage, info)
                || !matching_resources(&receipt.usage, info)
                || !matching_calls(receipt, info)
            {
                return Err(i);
            }
            if let Some(reason) = &info.revert_error {
                let actual = reverts.next().ok_or(i)?;
                if actual.index != i || actual.text.as_deref() != Some(reason.to_string().as_str())
                {
                    return Err(i);
                }
            }
        }
        if receipts.len() != hashes.len()
            || receipts.len() != infos.len()
            || reverts.next().is_some()
        {
            return Err(receipts.len().min(hashes.len()).min(infos.len()));
        }
        Ok(())
    }
}

// A matching final fee need not imply matching inputs. Check the native
// pre-fee-transfer resource summary, including reverted transactions.
fn matching_fee_inputs(
    usage: &bf::Usage,
    info: &blockifier::transaction::objects::TransactionExecutionInfo,
) -> bool {
    const BF_FEE_L1_HANDLER: i32 = 3;
    let r = &info.receipt.resources.starknet_resources;
    let data = &r.archival_data;
    let messages = &r.messages;
    let state = &r.state.state_changes_for_fee;
    let counts = &state.state_changes_count;
    let outbound = &messages.l2_to_l1_payload_lengths;
    usage.calldata == data.extended_calldata_length as u64
        && usage.signature == data.signature_length as u64
        && usage.code_bytes == data.code_size as u64
        && usage.proof == u64::from(data.has_client_side_proof)
        && usage.event_keys == data.event_summary.total_event_keys
        && usage.event_data == data.event_summary.total_event_data_size
        && usage.messages == outbound.len() as u64
        && Some(usage.payload_words)
            == outbound
                .iter()
                .try_fold(0u64, |sum, &n| sum.checked_add(n as u64))
        && messages.l1_handler_payload_size.map(|n| n as u64)
            == (usage.kind == BF_FEE_L1_HANDLER).then_some(usage.calldata)
        && usage.modified_contracts == counts.n_modified_contracts as u64
        && usage.storage_updates == counts.n_storage_updates as u64
        && usage.class_updates == counts.n_class_hash_updates as u64
        && usage.compiled_updates == counts.n_compiled_class_hash_updates as u64
        && usage.allocated == state.n_allocated_keys as u64
}

fn matching_resources(
    usage: &bf::Usage,
    info: &blockifier::transaction::objects::TransactionExecutionInfo,
) -> bool {
    use blockifier::execution::call_info::OpcodeName;
    use cairo_vm::types::builtin_name::BuiltinName;
    let r = &info.receipt.resources.computation;
    let ext = &r.tx_extended_vm_resources;
    let vm = &ext.vm_resources;
    let count = |name| vm.builtin_instance_counter.get(&name).copied().unwrap_or(0) as u64;
    // Segment arena is charged as ten OS steps per instance, not a
    // separately priced prover builtin.
    let steps = count(BuiltinName::segment_arena)
        .checked_mul(10)
        .and_then(|n| n.checked_add(vm.n_steps as u64));
    usage.sierra == r.sierra_gas.0
        && usage.reverted_sierra == r.reverted_sierra_gas.0
        && usage.reverted_steps == r.n_reverted_steps as u64
        && Some(usage.vm.steps) == steps
        && usage.vm.holes == vm.n_memory_holes as u64
        && usage.vm.blake
            == ext
                .opcode_instance_counter
                .get(&OpcodeName::blake)
                .copied()
                .unwrap_or(0) as u64
        && [
            (2, BuiltinName::range_check),
            (3, BuiltinName::range_check96),
            (4, BuiltinName::bitwise),
            (5, BuiltinName::pedersen),
            (6, BuiltinName::poseidon),
            (7, BuiltinName::ec_op),
            (8, BuiltinName::keccak),
            (10, BuiltinName::ecdsa),
            (11, BuiltinName::add_mod),
            (12, BuiltinName::mul_mod),
        ]
        .into_iter()
        .all(|(index, name)| usage.vm.builtins[index] == count(name))
}

fn matching_calls(
    receipt: &bf::Receipt,
    info: &blockifier::transaction::objects::TransactionExecutionInfo,
) -> bool {
    use blockifier::execution::{contract_class::TrackedResource, entry_point::CallType};
    use starknet_api::contract_class::EntryPointType;
    // BfPhase order is constructor, validation, execution, fee transfer.
    // Blockifier discards the execution subtree of a paid revert. Retain
    // the C diagnostics, but never treat those calls as surviving effects.
    let mut calls = receipt.calls.iter().enumerate().peekable();
    let mut events = receipt.events.iter();
    let mut messages = receipt.messages.iter();
    let mut stack = Vec::new();
    let mut emitted = Vec::new();
    let mut sent = Vec::new();
    let constructor = info
        .execute_call_info
        .as_ref()
        .is_some_and(|c| c.call.entry_point_type == EntryPointType::Constructor);
    for (phase, root) in [
        (3, info.execute_call_info.as_ref().filter(|_| constructor)),
        (4, info.validate_call_info.as_ref()),
        (5, info.execute_call_info.as_ref().filter(|_| !constructor)),
        (7, info.fee_transfer_call_info.as_ref()),
    ] {
        if phase == 5 && receipt.reverted && root.is_none() {
            while calls.next_if(|(_, call)| call.phase == phase).is_some() {}
        }
        let Some(root) = root else { continue };
        stack.push((root, None));
        while let Some((native, parent)) = stack.pop() {
            let Some((index, actual)) = calls.next() else {
                return false;
            };
            let c = &native.call;
            let result = &native.execution;
            let kind = match c.entry_point_type {
                EntryPointType::External => 1,
                EntryPointType::Constructor => 2,
                EntryPointType::L1Handler => 3,
            };
            if actual.phase != phase
                || actual.parent != parent
                || actual.kind != kind
                || actual.contract != felt(c.storage_address.into())
                || actual.caller != felt(c.caller_address.into())
                || actual.selector != felt(c.entry_point_selector.0)
                || c.class_hash.is_some_and(|h| actual.class_hash != felt(h.0))
                || actual.delegate != (c.call_type == CallType::Delegate)
                || actual.sierra != (native.tracked_resource == TrackedResource::SierraGas)
                || actual.failed != result.failed
                || actual.gas.checked_sub(actual.gas_left) != Some(result.gas_consumed)
                || (actual.sierra && actual.gas != c.initial_gas)
                || !actual
                    .result
                    .iter()
                    .copied()
                    .eq(result.retdata.0.iter().copied().map(felt))
            {
                return false;
            }
            stack.extend(
                native
                    .inner_calls
                    .iter()
                    .rev()
                    .map(|child| (child, Some(index))),
            );
            emitted.extend(
                result
                    .events
                    .iter()
                    .map(|e| (e.order, index, actual.contract, &e.event)),
            );
            sent.extend(
                result
                    .l2_to_l1_messages
                    .iter()
                    .map(|m| (m.order, index, actual.contract, &m.message)),
            );
        }
        // Order counters restart with each root. Sort borrowed effects
        // within that phase, retaining the originating call index.
        emitted.sort_unstable_by_key(|x| x.0);
        for (position, (order, index, contract, e)) in emitted.drain(..).enumerate() {
            let Some(actual) = events.next() else {
                return false;
            };
            if order != position
                || actual.call != index
                || actual.contract != contract
                || !actual
                    .keys
                    .iter()
                    .copied()
                    .eq(e.keys.iter().map(|k| felt(k.0)))
                || !actual
                    .data
                    .iter()
                    .copied()
                    .eq(e.data.0.iter().copied().map(felt))
            {
                return false;
            }
        }
        sent.sort_unstable_by_key(|x| x.0);
        for (position, (order, index, contract, m)) in sent.drain(..).enumerate() {
            let Some(actual) = messages.next() else {
                return false;
            };
            if order != position
                || actual.call != index
                || actual.from != contract
                || actual.to != felt(m.to_address.into())
                || !actual
                    .payload
                    .iter()
                    .copied()
                    .eq(m.payload.0.iter().copied().map(felt))
            {
                return false;
            }
        }
    }
    calls.next().is_none() && events.next().is_none() && messages.next().is_none()
}
