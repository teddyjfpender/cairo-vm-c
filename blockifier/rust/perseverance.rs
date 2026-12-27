//! Optional in-node bridge. Include beside node.rs, starknet.rs and
//! capture.rs in Perseverance's node composition, never in mc-db.
//! The existing canonical owner remains the only writer. A failed check
//! before apply rejects the C path. A failed publication after apply
//! requests ordinary SNOS replay without retrying the canonical write.
use super::{
    capture::{Anchor, Native, Retained},
    node::Output,
    starknet::felt,
};
use blockifier::state::{
    cached_state::{CachedState, StateMaps},
    state_api::StateReader,
};
use blockifier_c::{Felt as Word, Key};
use generate_pie::{types::ExecutionCapture, ExecutionCaptureStore};
use mc_db::{ApplicationIdentity, ApplicationInputs, ApplicationReceipt};
use mc_exec::candidate::{CandidateExecution, ExecutionRetainer, IncludedExecution};
use mp_block::MadaraBlockInfo;
use mp_chain_config::{L1DataAvailabilityMode, StarknetVersion};
use mp_receipt::PriceUnit;
use mp_state_update::{MigratedClassItem, StateDiff};
use starknet_api::transaction::TransactionHash;
use starknet_types_core::felt::Felt;
use std::{collections::HashSet, io, path::PathBuf};

fn reject(why: &'static str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, why)
}

/// Pass to mc_exec::candidate::execute_candidate_retaining on the same
/// pinned parent and account payload as Registry::execute. The return
/// value is paired with the native CandidateExecution from that call.
pub struct Observe;

pub struct Witness {
    height: u64,
    hashes: Vec<TransactionHash>,
    hydrated: StateMaps,
}

impl ExecutionRetainer for Observe {
    type Retained = io::Result<Witness>;

    fn retain<S: StateReader>(
        self,
        state: &CachedState<S>,
        included: IncludedExecution<'_>,
    ) -> Self::Retained {
        if included.executed_not_included != 0 || included.block_number == 0 {
            return Err(reject("refused attempts or no parent"));
        }
        let first = state.get_initial_reads().map_err(io::Error::other)?;
        let mut addresses = first.get_contract_addresses();
        for id in [1u64, 2] {
            addresses.insert(
                Felt::from(id)
                    .try_into()
                    .map_err(|_| reject("system address"))?,
            );
        }
        for address in addresses {
            state.get_nonce_at(address).map_err(io::Error::other)?;
            state.get_class_hash_at(address).map_err(io::Error::other)?;
        }
        for hash in first.declared_contracts.into_keys() {
            state
                .get_compiled_class_hash(hash)
                .map_err(io::Error::other)?;
        }
        let mut hydrated = state.get_initial_reads().map_err(io::Error::other)?;
        hydrated.declared_contracts.clear();
        Ok(Witness {
            height: included.block_number,
            hashes: included
                .transactions
                .iter()
                .map(|(hash, _)| TransactionHash(*hash))
                .collect(),
            hydrated,
        })
    }
}

fn field(w: Word) -> Felt {
    Felt::from_bytes_be(&w.to_bytes_be())
}

/// Produce the exact sorted delta accepted by ApplicationInputs. Use
/// the C before-images to distinguish deployment from replacement and
/// migration from declaration. Two classes can share the same CASM digest.
pub fn state_diff(c: &Output) -> StateDiff {
    normalize(c.summary.state_diff.clone(), &c.report.candidate.diff)
}

fn normalize(
    delta: blockifier::state::cached_state::CommitmentStateDiff,
    changes: &[blockifier_c::Change],
) -> StateDiff {
    let mut deployed = HashSet::new();
    let mut migrated = HashSet::new();
    for d in changes {
        match d.key {
            Key::ClassHash(a) if d.before == Word::ZERO => {
                deployed.insert(field(a));
            }
            Key::CompiledHash(h) if d.before != Word::ZERO => {
                migrated.insert(field(h));
            }
            _ => {}
        }
    }
    let mut diff = StateDiff::from_blockifier(delta, &HashSet::new(), &deployed, Vec::new());
    let (old, new): (Vec<_>, Vec<_>) = std::mem::take(&mut diff.declared_classes)
        .into_iter()
        .partition(|item| migrated.contains(&item.class_hash));
    diff.declared_classes = new;
    diff.migrated_compiled_classes = old
        .into_iter()
        .map(|item| MigratedClassItem {
            class_hash: item.class_hash,
            compiled_class_hash: item.compiled_class_hash,
        })
        .collect();
    diff.sort();
    diff
}

fn anchor(header: &MadaraBlockInfo, parent: &MadaraBlockInfo) -> io::Result<Anchor> {
    if parent.header.block_number.checked_add(1) != Some(header.header.block_number)
        || header.header.parent_block_hash != parent.block_hash
    {
        return Err(reject("canonical parent does not link"));
    }
    Ok(Anchor {
        block_number: header.header.block_number,
        block_hash: header.block_hash,
        state_root: header.header.global_state_root,
        parent_hash: parent.block_hash,
        parent_state_root: parent.header.global_state_root,
    })
}

fn receipts_match(c: &Output, inputs: &ApplicationInputs<'_>) -> bool {
    let staged = &inputs.block.transactions;
    let receipts = &c.report.candidate.receipts;
    let mut reasons = c.report.reverts.iter();
    let words = |a: &[Word], b: &[Felt]| a.iter().copied().eq(b.iter().copied().map(felt));
    if staged.len() != receipts.len() {
        return false;
    }
    for (index, (item, actual)) in staged.iter().zip(receipts).enumerate() {
        let r = &item.receipt;
        let status = r.execution_result();
        let reason = status.revert_reason();
        let gas = r.total_gas_consumed();
        let da = r.data_availability();
        if r.actual_fee().unit != PriceUnit::Fri
            || felt(r.actual_fee().amount) != actual.fee
            || felt(*r.transaction_hash()) != actual.hash
            || [gas.l1_gas, gas.l2_gas, gas.l1_data_gas]
                != [
                    actual.gas.l1 as u128,
                    actual.gas.l2 as u128,
                    actual.gas.data as u128,
                ]
            || [da.l1_gas, da.l2_gas, da.l1_data_gas]
                != [
                    actual.da.l1 as u128,
                    actual.da.l2 as u128,
                    actual.da.data as u128,
                ]
            || actual.reverted != reason.is_some()
            || (actual.reverted
                && reasons.next().map(|r| (r.index, r.text.as_deref())) != Some((index, reason)))
            || actual.events.len() != r.events().len()
            || !actual.events.iter().zip(r.events()).all(|(a, b)| {
                a.contract == felt(b.from_address)
                    && words(&a.keys, &b.keys)
                    && words(&a.data, &b.data)
            })
            || actual.messages.len() != r.messages_sent().len()
            || !actual.messages.iter().zip(r.messages_sent()).all(|(a, b)| {
                a.from == felt(b.from_address)
                    && a.to == felt(b.to_address)
                    && words(&a.payload, &b.payload)
            })
        {
            return false;
        }
    }
    reasons.next().is_none()
}

/// Retain privately until the node's journal is Applied. Drop on lost
/// proposal, failure or capture quota exhaustion. A height is not a key.
pub struct Pending(Retained<ApplicationIdentity>);

impl Pending {
    /// Before handing inputs to the unmodified application owner, compare
    /// the normalized C state, weights and receipts with the exact payload
    /// it will persist. The owner still validates the chain and commitments.
    pub fn prepare(
        c: &Output,
        parent: &impl StateReader,
        previous: &MadaraBlockInfo,
        inputs: &ApplicationInputs<'_>,
        native: &CandidateExecution,
        witness: Witness,
    ) -> io::Result<Self> {
        let identity = inputs.identity().map_err(io::Error::other)?;
        let proposed = anchor(inputs.expected, previous)?;
        let header = &inputs.expected.header;
        let block = &c.summary.block_info;
        if witness.height != proposed.block_number
            || !witness
                .hashes
                .iter()
                .map(|h| &h.0)
                .eq(&inputs.expected.tx_hashes)
            || header.protocol_version != StarknetVersion::V0_14_4
            || block.block_timestamp.0 != header.block_timestamp.0
            || Felt::from(block.sequencer_address) != header.sequencer_address
            || block.use_kzg_da != (header.l1_da_mode == L1DataAvailabilityMode::Blob)
            || block.gas_prices != starknet_api::block::GasPrices::from(&header.gas_prices)
            || inputs.weights != Some(&c.summary.bouncer_weights)
            || native.bouncer_weights != c.summary.bouncer_weights
            || native.total_l2_gas_used != inputs.expected.total_l2_gas_used
            || native.state_diff != inputs.block.state_diff
            || state_diff(c) != inputs.block.state_diff
            || !receipts_match(c, inputs)
        {
            return Err(reject(
                "candidate differs from canonical application inputs",
            ));
        }
        Retained::retain(
            identity,
            proposed,
            c,
            parent,
            Native {
                hashes: &witness.hashes,
                infos: &native.execution_infos,
                hydrated: &witness.hydrated,
                excluded: 0,
            },
        )
        .map(Self)
    }

    /// On the node's capture writer thread, after durable application and
    /// the journal's Applied mark. Supply headers read back from mc-db.
    /// Publication uses the node's own codec, writer and retention policy.
    pub fn publish(
        self,
        receipt: &ApplicationReceipt,
        applied: &MadaraBlockInfo,
        parent: &MadaraBlockInfo,
        store: &ExecutionCaptureStore,
    ) -> io::Result<PathBuf> {
        let anchor = anchor(applied, parent)?;
        let bound = self
            .0
            .bind(receipt.identity(), anchor, &applied.tx_hashes)?;
        let capture = ExecutionCapture::decode(&bound.encode()?).map_err(io::Error::other)?;
        let path = store.publish(&capture).map_err(io::Error::other)?;
        if store
            .load(anchor.block_number, anchor.block_hash)
            .map_err(io::Error::other)?
            != capture
        {
            return Err(reject("SNOS capture readback mismatch"));
        }
        Ok(path)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn classify_changes_by_identity_even_when_digests_collide() {
        let change = |key, before: u64, after: u64| blockifier_c::Change {
            key,
            before: Word::from(before),
            after: Word::from(after),
        };
        let rows = [
            change(Key::CompiledHash(5.into()), 77, 99),
            change(Key::CompiledHash(8.into()), 0, 99),
            change(Key::ClassHash(16.into()), 5, 8),
            change(Key::ClassHash(17.into()), 0, 8),
        ];
        let leaves = super::super::node::maps(rows.iter().map(|d| (d.key, d.after))).unwrap();
        let d = normalize(leaves.into(), &rows);
        assert_eq!(d.migrated_compiled_classes.len(), 1);
        assert_eq!(d.migrated_compiled_classes[0].class_hash, Felt::from(5u64));
        assert_eq!(d.declared_classes.len(), 1);
        assert_eq!(d.declared_classes[0].class_hash, Felt::from(8u64));
        assert_eq!(d.deployed_contracts.len(), 1);
        assert_eq!(d.deployed_contracts[0].address, Felt::from(17u64));
        assert_eq!(d.replaced_classes.len(), 1);
        assert_eq!(d.replaced_classes[0].contract_address, Felt::from(16u64));
    }
}
