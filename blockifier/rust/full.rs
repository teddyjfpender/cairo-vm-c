//! Translate an ordered C report into native transaction records. No reference
//! execution, archive receipt, or state reader is an input. This profile is
//! limited to paid Invoke V3, Cairo 1, standard 0.14.4 and Cairo 1 panics.
use blockifier::{
    blockifier_versioned_constants::VersionedConstants,
    context::BlockContext,
    execution::{
        call_info::{
            CallExecution, CallInfo, ExtendedExecutionResources, MessageToL1,
            OpcodeName, OrderedEvent, OrderedL2ToL1Message, Retdata, StorageAccessTracker,
        },
        contract_class::TrackedResource,
        entry_point::{CallEntryPoint, CallType},
        stack_trace::{
            extract_trailing_cairo1_revert_trace, Cairo1RevertHeader, EntryPointErrorFrame,
            ErrorStack, ErrorStackHeader, PreambleType,
        },
        syscalls::vm_syscall_utils::{SyscallSelector as S, SyscallUsage, SyscallUsageMap},
    },
    fee::{
        receipt::TransactionReceipt,
        resources::{ComputationResources, StarknetResources, StateResources, TransactionResources},
    },
    state::cached_state::{StateChangesCount, StateChangesCountForFee},
    transaction::objects::{RevertError, TransactionExecutionInfo},
};
use blockifier_c as bf;
use cairo_vm::types::builtin_name::BuiltinName;
use starknet_api::{
    block::{BlockHash, BlockNumber},
    contract_class::EntryPointType,
    core::{ClassHash, EntryPointSelector},
    executable_transaction::TransactionType,
    execution_resources::{GasAmount, GasVector},
    transaction::{fields::Fee, EventContent, EventData, EventKey, L2ToL1Payload, TransactionHash},
};
use starknet_types_core::felt::Felt;

fn field(v: bf::Felt) -> Felt {
    Felt::from_bytes_be(&v.to_bytes_be())
}

fn words(v: &[bf::Felt]) -> Vec<Felt> {
    v.iter().copied().map(field).collect()
}

fn gas(g: bf::Gas) -> GasVector {
    GasVector {
        l1_gas: GasAmount(g.l1),
        l1_data_gas: GasAmount(g.data),
        l2_gas: GasAmount(g.l2),
    }
}

// CvmSys order in engine.h. Keep the mapping explicit, including selectors
// absent from the archive. Cairo 0 has different implicit read semantics.
fn syscalls(f: &bf::Frame) -> SyscallUsageMap {
    let selectors = [
        S::CallContract, S::Deploy, S::EmitEvent, S::GetBlockHash, S::GetClassHashAt,
        S::GetExecutionInfo, S::Keccak, S::LibraryCall, S::MetaTxV0, S::ReplaceClass,
        S::Secp256k1Add, S::Secp256k1GetPointFromX, S::Secp256k1GetXy,
        S::Secp256k1Mul, S::Secp256k1New, S::Secp256r1Add, S::Secp256r1GetPointFromX,
        S::Secp256r1GetXy, S::Secp256r1Mul, S::Secp256r1New, S::SendMessageToL1,
        S::Sha256ProcessBlock, S::Sha512ProcessBlock, S::StorageRead, S::StorageWrite,
    ];
    assert!(!f.legacy, "Cairo 0 is outside the full receipt profile");
    let mut map = SyscallUsageMap::with_capacity(f.syscalls.len());
    for s in &f.syscalls {
        let selector = selectors[s.selector];
        let usage = if selector == S::Keccak {
            SyscallUsage::new(s.items, 0)
        } else {
            SyscallUsage::new(s.count, s.items)
        };
        assert!(map.insert(selector, usage).is_none());
    }
    map
}

fn frame(c: &bf::Call, f: &bf::Frame, vc: &VersionedConstants) -> CallInfo {
    use BuiltinName::*;
    assert_eq!(c.failed, f.panicked, "non-panic VM stop outside the full profile");
    let usage = syscalls(f);
    let mut local = ExtendedExecutionResources::default();
    let vm = &mut local.vm_resources;
    vm.n_steps = f.own.steps as usize;
    // Sierra frames contribute only their primitive counters, never holes.
    if !c.sierra {
        assert_ne!(f.own.holes, u64::MAX);
        vm.n_memory_holes = f.own.holes as usize;
    }
    assert_eq!(&f.own.builtins[..2], &[0, 0]);
    let names = [range_check, range_check96, bitwise, pedersen, poseidon, ec_op,
                 keccak, segment_arena, ecdsa, add_mod, mul_mod];
    for (name, &count) in names.into_iter().zip(&f.own.builtins[2..]) {
        if count > 0 {
            let scale = if name == segment_arena && vc.segment_arena_cells { 3 } else { 1 };
            vm.builtin_instance_counter.insert(name, count as usize * scale);
        }
    }
    if f.own.blake > 0 {
        local.opcode_instance_counter.insert(OpcodeName::blake, f.own.blake as usize);
    }
    *vm += &vc.get_additional_os_syscall_resources(&usage);
    vm.builtin_instance_counter.retain(|_, n| *n != 0);
    let counters = local.prover_cairo_primitives();
    let storage_address = field(c.contract).try_into().unwrap();
    let code_address = match (c.parent, f.via) {
        (None, _) | (Some(_), 7) => None,
        (Some(_), 0 | 1 | 8) => Some(storage_address),
        _ => panic!("unsupported inner call"),
    };
    assert_eq!(c.delegate, c.parent.is_some() && f.via == 7);
    let call = CallEntryPoint {
        class_hash: Some(ClassHash(field(c.class_hash))),
        code_address,
        entry_point_type: match c.kind {
            1 => EntryPointType::External,
            2 => EntryPointType::Constructor,
            _ => panic!("unsupported entry point"),
        },
        entry_point_selector: EntryPointSelector(field(c.selector)),
        calldata: words(&f.args).into(),
        storage_address,
        caller_address: field(c.caller).try_into().unwrap(),
        call_type: if c.delegate { CallType::Delegate } else { CallType::Call },
        initial_gas: f.initial_gas,
    };
    let execution = CallExecution {
        retdata: Retdata(words(&c.result)),
        failed: c.failed,
        gas_consumed: c.gas.checked_sub(c.gas_left).unwrap(),
        ..Default::default()
    };
    let (tracked, resources) = if c.sierra {
        (TrackedResource::SierraGas, ExtendedExecutionResources::default())
    } else {
        (TrackedResource::CairoSteps, local)
    };
    CallInfo::new(call, execution, Vec::new(), resources, tracked,
                  StorageAccessTracker::default(), counters, usage)
}

fn track(t: &mut StorageAccessTracker, a: &bf::Access) {
    match a.kind {
        0 | 1 => {
            t.accessed_storage_keys.insert(field(a.key).try_into().unwrap());
            if a.kind == 0 {
                t.storage_read_values.push(field(a.value));
            }
        }
        2 => {
            t.accessed_contract_addresses.insert(field(a.contract).try_into().unwrap());
            t.read_class_hash_values.push(ClassHash(field(a.value)));
        }
        3 | 4 => {} // Deploy and ReplaceClass are effects, not GetClassHashAt.
        5 => {
            t.accessed_blocks.insert(BlockNumber(field(a.key).try_into().unwrap()));
            t.read_block_hash_values.push(BlockHash(field(a.value)));
        }
        _ => panic!("unknown VM access"),
    }
}

fn panic_error(root: &CallInfo) -> RevertError {
    assert!(root.execution.failed, "unsupported non-panic revert");
    let first = EntryPointErrorFrame {
        depth: 0,
        preamble_type: PreambleType::CallContract,
        storage_address: root.call.storage_address,
        class_hash: root.call.class_hash.unwrap(),
        selector: Some(root.call.entry_point_selector),
    };
    let trace = extract_trailing_cairo1_revert_trace(root, Cairo1RevertHeader::Execution);
    ErrorStack {
        header: ErrorStackHeader::Execution,
        stack: vec![first.into(), trace.into()],
    }.into()
}

fn transaction(r: &bf::Receipt, d: &bf::Detail, ctx: &BlockContext) -> TransactionExecutionInfo {
    let vc = ctx.versioned_constants();
    assert_eq!(r.calls.len(), d.frames.len());
    assert_eq!(r.usage.kind, 0, "expected Invoke");
    let mut nodes: Vec<_> = r.calls.iter().zip(&d.frames)
        .map(|(c, f)| frame(c, f, vc)).collect();
    for a in &d.accesses {
        track(&mut nodes[a.call].storage_access_tracker, a);
    }
    // Counters restart for each phase, independent of the depth of emission.
    let mut events = [0; 8];
    let mut messages = [0; 8];
    for e in &r.events {
        let c = &r.calls[e.call];
        assert_eq!(e.contract, c.contract);
        let next = &mut events[c.phase as usize];
        nodes[e.call].execution.events.push(OrderedEvent {
            order: *next,
            event: EventContent {
                keys: e.keys.iter().map(|k| EventKey(field(*k))).collect(),
                data: EventData(words(&e.data)),
            },
        });
        *next += 1;
    }
    for m in &r.messages {
        let c = &r.calls[m.call];
        assert_eq!(m.from, c.contract);
        let next = &mut messages[c.phase as usize];
        nodes[m.call].execution.l2_to_l1_messages.push(OrderedL2ToL1Message {
            order: *next,
            message: MessageToL1 {
                to_address: field(m.to).into(),
                payload: L2ToL1Payload(words(&m.payload)),
            },
        });
        *next += 1;
    }

    // Preorder means every parent remains in the vector until all of its
    // children are complete. Roll up charged VM work, never local counters.
    let mut info = TransactionExecutionInfo::default();
    while let Some(mut node) = nodes.pop() {
        let c = &r.calls[nodes.len()];
        node.inner_calls.reverse();
        if let Some(parent) = c.parent {
            assert_eq!(r.calls[parent].phase, c.phase);
            let up = &mut nodes[parent];
            up.resources += &node.resources;
            up.inner_calls.push(node);
        } else {
            let slot = match c.phase {
                4 => &mut info.validate_call_info,
                5 => &mut info.execute_call_info,
                7 => &mut info.fee_transfer_call_info,
                _ => panic!("unsupported root phase"),
            };
            assert!(slot.replace(node).is_none());
        }
    }
    assert!(info.validate_call_info.is_some() && info.fee_transfer_call_info.is_some());
    if r.reverted {
        info.revert_error = Some(panic_error(&info.execute_call_info.take().unwrap()));
    } else {
        assert!(!info.execute_call_info.as_ref().unwrap().execution.failed);
    }

    let u = &r.usage;
    let state = StateResources {
        state_changes_for_fee: StateChangesCountForFee {
            state_changes_count: StateChangesCount {
                n_storage_updates: u.storage_updates as usize,
                n_class_hash_updates: u.class_updates as usize,
                n_compiled_class_hash_updates: u.compiled_updates as usize,
                n_modified_contracts: u.modified_contracts as usize,
            },
            n_allocated_keys: u.allocated as usize,
        },
    };
    let summary = CallInfo::summarize_many(
        info.validate_call_info.iter().chain(&info.execute_call_info), vc,
    );
    let charged = summary.charged_resources.extended_vm_resources.filter_unused_cairo_primitives();
    let starknet_resources = StarknetResources::new(
        u.calldata as usize, u.signature as usize, u.code_bytes as usize,
        state, None, summary, u.proof != 0,
    );
    let os_vm_resources = vc.get_additional_os_tx_resources(
        TransactionType::InvokeFunction, &starknet_resources, ctx.block_info().use_kzg_da,
    ).filter_unused_builtins();
    info.receipt = TransactionReceipt {
        fee: Fee(field(r.fee).try_into().unwrap()),
        gas: gas(r.gas),
        da_gas: gas(r.da),
        resources: TransactionResources {
            starknet_resources,
            computation: ComputationResources {
                tx_extended_vm_resources: charged,
                os_vm_resources,
                n_reverted_steps: u.reverted_steps as usize,
                sierra_gas: GasAmount(u.sierra),
                reverted_sierra_gas: GasAmount(u.reverted_sierra),
            },
        },
    };
    info
}

pub fn records(
    candidate: &bf::Candidate,
    ctx: &BlockContext,
) -> (Vec<TransactionHash>, Vec<TransactionExecutionInfo>) {
    let details = candidate.details.as_ref().expect("full receipts disabled");
    assert_eq!(candidate.receipts.len(), details.len());
    candidate.receipts.iter().zip(details).map(|(r, d)| {
        (TransactionHash(field(r.hash)), transaction(r, d, ctx))
    }).unzip()
}
