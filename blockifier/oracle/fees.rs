// Test-only oracle for check_fees.py. Build against the same Blockifier as
// the paired executor. Supply raw counters, never C gas totals or charges.
use blockifier::{
    blockifier_versioned_constants::VersionedConstants,
    execution::{
        call_info::{ExecutionSummary, ExtendedExecutionResources, OpcodeName},
        contract_class::{CompiledClassV1, RunnableCompiledClass},
    },
    fee::resources::{
        ComputationResources, StarknetResources, StateResources, TransactionResources,
    },
    state::cached_state::{StateChangesCount, StateChangesCountForFee},
};
use cairo_vm::types::builtin_name::BuiltinName;
use starknet_api::{
    block::{GasPrice, GasPriceVector, NonzeroGasPrice, StarknetVersion},
    contract_class::SierraVersion,
    executable_transaction::TransactionType,
    execution_resources::GasAmount,
    transaction::fields::{GasVectorComputationMode, Tip},
    versioned_constants_logic::VersionedConstantsTrait,
};
use std::io::{self, BufRead};

fn class_costs() {
    use BuiltinName::{poseidon, range_check};
    let counters = |resources: ExtendedExecutionResources| {
        let vm = resources.vm_resources;
        let opcodes = resources.opcode_instance_counter;
        let builtins = vm.builtin_instance_counter;
        assert_eq!(vm.n_memory_holes, 0);
        assert!(builtins.keys().all(|k| matches!(k, range_check | poseidon)));
        assert!(opcodes.keys().all(|k| *k == OpcodeName::blake));
        format!(
            "{} {} {} {}",
            vm.n_steps,
            builtins.get(&range_check).unwrap_or(&0),
            opcodes.get(&OpcodeName::blake).unwrap_or(&0),
            builtins.get(&poseidon).unwrap_or(&0)
        )
    };
    for line in io::stdin().lock().lines() {
        let raw = line.unwrap();
        // Sierra version does not enter the class resource estimation.
        let class = RunnableCompiledClass::V1(
            CompiledClassV1::try_from_json_string(&raw, SierraVersion::new(1, 9, 0)).unwrap(),
        );
        println!(
            "{} {}",
            counters(class.estimate_casm_hash_computation_resources()),
            counters(class.estimate_compiled_class_hash_migration_resources())
        );
    }
}

fn main() {
    if std::env::args().nth(1).as_deref() == Some("--class-hash") {
        use starknet_api::contract_class::compiled_class_hash::{
            HashVersion, HashableCompiledClass,
        };
        for line in io::stdin().lock().lines() {
            let casm =
                CompiledClassV1::try_from_json_string(&line.unwrap(), SierraVersion::new(1, 9, 0))
                    .unwrap();
            println!("{:#x}", casm.hash(&HashVersion::V2).0);
        }
        return;
    }
    if std::env::args().nth(1).as_deref() == Some("--class-cost") {
        return class_costs();
    }
    let version = match std::env::args().nth(1) {
        Some(s) => StarknetVersion::try_from(s).unwrap(),
        None => StarknetVersion::V0_14_4,
    };
    let constants = VersionedConstants::get(&version).unwrap();
    for line in io::stdin().lock().lines() {
        let line = line.unwrap();
        let mut fields = line.split_ascii_whitespace();
        let mut price =
            || NonzeroGasPrice::new(GasPrice(fields.next().unwrap().parse().unwrap())).unwrap();
        let prices = GasPriceVector {
            l1_gas_price: price(),
            l2_gas_price: price(),
            l1_data_gas_price: price(),
        };
        let mut read = || fields.next().unwrap().parse::<usize>().unwrap();
        let tip = Tip(read() as u64);
        let tip = if constants.enable_tip { tip } else { Tip::ZERO };
        let mode = match read() {
            0 | 3 => GasVectorComputationMode::All,
            1 | 2 => GasVectorComputationMode::NoL2Gas,
            _ => unreachable!(),
        };
        let blob = read() != 0;
        let kind = read();
        let tx = match kind {
            0 => TransactionType::InvokeFunction,
            1 | 4 => TransactionType::Declare,
            2 => TransactionType::DeployAccount,
            3 => TransactionType::L1Handler,
            _ => unreachable!(),
        };
        let calldata = read();
        let signature = read();
        let code = read();
        let proof = read() != 0;
        let mut summary = ExecutionSummary::default();
        summary.event_summary.total_event_keys = read() as u64;
        summary.event_summary.total_event_data_size = read() as u64;
        let messages = read();
        let payload_words = read();
        assert!(messages <= 1000);
        summary.l2_to_l1_payload_lengths = vec![0; messages];
        if messages > 0 {
            summary.l2_to_l1_payload_lengths[0] = payload_words;
        }
        let counts = StateChangesCount {
            n_modified_contracts: read(),
            n_storage_updates: read(),
            n_class_hash_updates: read(),
            n_compiled_class_hash_updates: read(),
        };
        let state = StateResources {
            state_changes_for_fee: StateChangesCountForFee {
                state_changes_count: counts,
                n_allocated_keys: read(),
            },
        };
        let da = state.da_gas_vector(blob);
        let starknet_resources = StarknetResources::new(
            calldata,
            signature,
            code,
            state,
            (kind == 3).then_some(calldata),
            summary,
            proof,
        );
        let os_vm_resources =
            constants.get_additional_os_tx_resources(tx, &starknet_resources, blob);
        let sierra_gas = GasAmount(read() as u64);
        let reverted_sierra_gas = GasAmount(read() as u64);
        let n_reverted_steps = read();
        let mut vm = ExtendedExecutionResources::default();
        vm.vm_resources.n_steps = read();
        vm.vm_resources.n_memory_holes = read();
        vm.opcode_instance_counter.insert(OpcodeName::blake, read());
        use BuiltinName::*;
        for name in [
            output,
            range_check,
            range_check96,
            bitwise,
            pedersen,
            poseidon,
            ec_op,
            keccak,
            segment_arena,
            ecdsa,
            add_mod,
            mul_mod,
        ] {
            let count = read();
            if count > 0 {
                vm.vm_resources.builtin_instance_counter.insert(name, count);
            }
        }
        assert!(fields.next().is_none());
        let computation = ComputationResources {
            tx_extended_vm_resources: vm,
            os_vm_resources,
            n_reverted_steps,
            sierra_gas,
            reverted_sierra_gas,
        };
        let gas = TransactionResources {
            starknet_resources,
            computation,
        }
        .to_gas_vector(constants, blob, &mode);
        let fee = if kind == 3 || kind == 4 {
            0
        } else {
            gas.cost(&prices, tip).0
        };
        println!(
            "{} {} {} {} {} {} {fee}",
            gas.l1_gas.0,
            gas.l2_gas.0,
            gas.l1_data_gas.0,
            da.l1_gas.0,
            da.l2_gas.0,
            da.l1_data_gas.0
        );
    }
}
