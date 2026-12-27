//! Everything that Blockifier says about a candidate, against what C says.
use super::starknet::felt;
use blockifier::{
    blockifier::transaction_executor::BlockExecutionSummary,
    execution::{
        call_info::{CallInfo, OpcodeName},
        contract_class::TrackedResource,
        entry_point::CallType,
    },
    state::cached_state::StateMaps,
    transaction::objects::TransactionExecutionInfo,
};
use blockifier_c::{self as bf, Felt as Word};
use cairo_vm::types::builtin_name::BuiltinName;
use oracle::leaves;
use starknet_api::contract_class::EntryPointType;
use starknet_types_core::felt::Felt;

fn compare_map(m: StateMaps, changes: &[(bf::Key, Word)]) {
    use bf::Key::*;
    let mut expected = Vec::new();
    for ((a, k), v) in m.storage {
        expected.push((Storage(felt(a.into()), felt(k.into())), felt(v)));
    }
    for (a, v) in m.class_hashes {
        expected.push((ClassHash(felt(a.into())), felt(v.0)));
    }
    for (a, v) in m.nonces {
        expected.push((Nonce(felt(a.into())), felt(v.0)));
    }
    for (a, v) in m.compiled_class_hashes {
        expected.push((CompiledHash(felt(a.0)), felt(v.0)));
    }
    assert!(m.declared_contracts.is_empty());
    for item in &expected {
        assert!(changes.contains(item), "missing {item:?}");
    }
    for item in changes {
        assert!(expected.contains(item), "too much {item:?}");
    }
    assert_eq!(changes.len(), expected.len());
}

fn words(list: impl IntoIterator<Item = Felt>) -> Vec<Word> {
    list.into_iter().map(felt).collect()
}

/// A call and all below it, in the order in which they began.
fn flat<'a>(
    call: &'a CallInfo,
    parent: Option<usize>,
    out: &mut Vec<(&'a CallInfo, Option<usize>)>,
) {
    let index = out.len();
    out.push((call, parent));
    for inner in &call.inner_calls {
        flat(inner, Some(index), out);
    }
}

/// The phases of BfPhase that call contracts.
const CONSTRUCT: i32 = 3;
const VALIDATE: i32 = 4;
const EXECUTE: i32 = 5;
const TRANSFER: i32 = 7;

fn calls(info: &Option<CallInfo>, receipt: &bf::Receipt, phase: i32) {
    let first = receipt.calls.iter().position(|c| c.phase == phase);
    let ours: Vec<_> = receipt.calls.iter().filter(|c| c.phase == phase).collect();
    let mut theirs = Vec::new();
    if let Some(info) = info {
        flat(info, None, &mut theirs);
    } else {
        // Blockifier has no calls of a reverted execution.
        assert!(ours.is_empty() || (receipt.reverted && phase == EXECUTE));
        return;
    }
    assert_eq!(ours.len(), theirs.len(), "calls of phase {phase}");
    for (i, (ours, (info, parent))) in ours.iter().zip(theirs).enumerate() {
        let c = &info.call;
        let kind = match c.entry_point_type {
            EntryPointType::External => 1,
            EntryPointType::Constructor => 2,
            EntryPointType::L1Handler => 3,
        };
        let what = format!("call {i} of phase {phase}");
        assert_eq!(ours.parent, parent.map(|p| p + first.unwrap()), "{what}");
        assert_eq!(ours.kind, kind, "{what}");
        assert_eq!(ours.contract, felt(c.storage_address.into()), "{what}");
        assert_eq!(ours.caller, felt(c.caller_address.into()), "{what}");
        assert_eq!(ours.selector, felt(c.entry_point_selector.0), "{what}");
        // Blockifier leaves out the class that it found by the address.
        if let Some(class) = c.class_hash {
            assert_eq!(ours.class_hash, felt(class.0), "{what}");
        }
        assert_eq!(ours.delegate, c.call_type == CallType::Delegate, "{what}");
        assert_eq!(
            ours.sierra,
            info.tracked_resource == TrackedResource::SierraGas,
            "{what}"
        );
        assert_eq!(ours.failed, info.execution.failed, "{what}");
        assert_eq!(
            ours.gas - ours.gas_left,
            info.execution.gas_consumed,
            "gas of {what}"
        );
        if ours.sierra {
            assert_eq!(ours.gas, c.initial_gas, "gas given to {what}");
        }
        assert_eq!(
            ours.result,
            words(info.execution.retdata.0.iter().copied()),
            "{what}"
        );
    }
}

fn resources(info: &TransactionExecutionInfo, usage: &bf::Usage) {
    use BuiltinName::*;
    let r = &info.receipt.resources.computation;
    assert_eq!(usage.sierra, r.sierra_gas.0, "gas of all calls");
    assert_eq!(
        usage.reverted_sierra, r.reverted_sierra_gas.0,
        "gas of the reverted calls"
    );
    assert_eq!(
        usage.reverted_steps, r.n_reverted_steps as u64,
        "steps of the reverted calls"
    );
    let vm = &r.tx_extended_vm_resources.vm_resources;
    let count = |name| vm.builtin_instance_counter.get(&name).copied().unwrap_or(0) as u64;
    assert_eq!(
        usage.vm.steps,
        vm.n_steps as u64 + 10 * count(segment_arena),
        "steps"
    );
    assert_eq!(usage.vm.holes, vm.n_memory_holes as u64, "holes");
    let priced = [
        range_check,
        range_check96,
        bitwise,
        pedersen,
        poseidon,
        ec_op,
        keccak,
    ];
    for (i, name) in priced.into_iter().enumerate() {
        assert_eq!(usage.vm.builtins[i + 2], count(name), "{name}");
    }
    assert_eq!(usage.vm.builtins[11], count(add_mod));
    assert_eq!(usage.vm.builtins[12], count(mul_mod));
    let opcodes = &r.tx_extended_vm_resources.opcode_instance_counter;
    let blake = opcodes.get(&OpcodeName::blake).copied().unwrap_or(0);
    assert_eq!(usage.vm.blake, blake as u64, "blake");
}

pub fn report(
    valid: &bf::CandidateReport,
    receipts: &[TransactionExecutionInfo],
    result: BlockExecutionSummary,
) {
    let expected: Vec<_> = receipts
        .iter()
        .enumerate()
        .filter_map(|(index, info)| {
            info.revert_error.as_ref().map(|error| bf::Revert {
                index,
                text: Some(error.to_string()),
            })
        })
        .collect();
    assert_eq!(valid.reverts, expected, "revert diagnostics");
    candidate(&valid.candidate, receipts, result);
}

pub fn candidate(
    valid: &bf::Candidate,
    receipts: &[TransactionExecutionInfo],
    result: BlockExecutionSummary,
) {
    assert_eq!(receipts.len(), valid.receipts.len());
    for (info, receipt) in receipts.iter().zip(&valid.receipts) {
        assert_eq!(
            receipt.reverted,
            info.is_reverted(),
            "{:?}",
            info.revert_error
        );
        resources(info, &receipt.usage);
        calls(&info.validate_call_info, receipt, VALIDATE);
        let phase = if info
            .execute_call_info
            .as_ref()
            .is_some_and(|c| c.call.entry_point_type == EntryPointType::Constructor)
        {
            CONSTRUCT
        } else {
            EXECUTE
        };
        calls(&info.execute_call_info, receipt, phase);
        assert!(!receipt
            .calls
            .iter()
            .any(|c| c.phase == if phase == EXECUTE { CONSTRUCT } else { EXECUTE }));
        calls(&info.fee_transfer_call_info, receipt, TRANSFER);
        let gas = info.receipt.gas;
        let da = info.receipt.da_gas;
        let gas = [gas.l1_gas.0, gas.l2_gas.0, gas.l1_data_gas.0];
        let da = [da.l1_gas.0, da.l2_gas.0, da.l1_data_gas.0];
        assert_eq!([receipt.gas.l1, receipt.gas.l2, receipt.gas.data], gas);
        assert_eq!([receipt.da.l1, receipt.da.l2, receipt.da.data], da);
        assert_eq!(receipt.fee, felt(info.receipt.fee.0.into()));
        let events = info.accumulated_sorted_events();
        assert_eq!(receipt.events.len(), events.len());
        for (ours, theirs) in receipt.events.iter().zip(events) {
            assert_eq!(ours.contract, felt(theirs.from_address.into()));
            assert_eq!(ours.keys, words(theirs.content.keys.iter().map(|k| k.0)));
            assert_eq!(ours.data, words(theirs.content.data.0.iter().copied()));
        }
        let messages = info.accumulated_sorted_l2_to_l1_messages();
        assert_eq!(receipt.messages.len(), messages.len());
        for (ours, theirs) in receipt.messages.iter().zip(messages) {
            assert_eq!(ours.from, felt(theirs.from_address.into()));
            assert_eq!(ours.to, felt(Felt::from(theirs.to_address)));
            assert_eq!(ours.payload, words(theirs.payload.0.iter().copied()));
        }
    }
    let w = result.bouncer_weights;
    assert_eq!(valid.weights.transactions, w.n_txs as u64);
    assert_eq!(valid.weights.events, w.n_events as u64);
    assert_eq!(valid.weights.diff_size, w.state_diff_size as u64);
    assert_eq!(valid.weights.l1_gas, w.l1_gas as u64);
    assert_eq!(valid.weights.message_words, w.message_segment_length as u64);
    assert_eq!(valid.weights.sierra_gas, w.sierra_gas.0, "gas of the block");
    assert_eq!(valid.weights.proving_gas, w.proving_gas.0, "proving gas");
    assert_eq!(valid.weights.receipt_l2_gas, w.receipt_l2_gas.0);
    // CommitmentStateDiff omits the in-memory declaration flag. It must
    // still have a corresponding new nonzero compiled hash in either diff.
    let changes = |rows: &[bf::Change]| {
        rows.iter()
            .filter_map(|x| {
                if let bf::Key::Declared(h) = x.key {
                    assert_eq!((x.before, x.after), (Word::ZERO, Word::ONE));
                    assert!(rows.iter().any(|r| r.key == bf::Key::CompiledHash(h)
                        && r.before == Word::ZERO
                        && r.after != Word::ZERO));
                    None
                } else {
                    Some((x.key, x.after))
                }
            })
            .collect::<Vec<_>>()
    };
    compare_map(leaves(result.state_diff), &changes(&valid.diff));
    compare_map(
        leaves(result.compressed_state_diff.unwrap()),
        &changes(&valid.compressed),
    );
    compare_map(result.initial_reads, &valid.os_reads);
}
