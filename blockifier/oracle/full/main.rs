// Compiled as src/bin/full.rs by ../build.py. Use the same inputs, block
// context and receipt encoding as the per-transaction comparison.
#[allow(dead_code)]
mod fixture {
    include!("../main.rs");

    use blockifier::{
        blockifier::transaction_executor::TransactionExecutor, execution::call_info::OpcodeName,
        state::cached_state::StateMaps, transaction::transaction_execution::Transaction,
    };
    use cairo_vm::types::builtin_name::BuiltinName;
    use oracle::leaves;
    use starknet_api::block::{BlockHash, BlockHashAndNumber};

    fn emit(section: u8, maps: &StateMaps) {
        let leaf = |space: u8, addr: Felt, key: Felt, value: Felt| {
            println!("leaf {section} {space} {addr:#x} {key:#x} {value:#x}");
        };
        for ((a, k), value) in &maps.storage {
            leaf(0, (*a).into(), (*k).into(), *value);
        }
        for (a, value) in &maps.nonces {
            leaf(1, (*a).into(), Felt::ZERO, value.0);
        }
        for (a, value) in &maps.class_hashes {
            leaf(2, (*a).into(), Felt::ZERO, value.0);
        }
        for (hash, value) in &maps.compiled_class_hashes {
            leaf(3, hash.0, Felt::ZERO, value.0);
        }
        assert!(maps.declared_contracts.is_empty());
    }

    // Supply the C class provider with static metadata. Require an exact
    // representation, so a new primitive cannot silently change the cost.
    fn class_costs(initial: &DictStateReader) {
        for hash in [0x1111_u64, 0x2222] {
            let class = &initial.class_hash_to_class[&ClassHash(Felt::from(hash))];
            let costs = class.estimate_casm_hash_computation_resources();
            let builtins = &costs.vm_resources.builtin_instance_counter;
            let opcodes = &costs.opcode_instance_counter;
            assert_eq!(costs.vm_resources.n_memory_holes, 0);
            assert!(builtins.keys().all(|k| *k == BuiltinName::range_check));
            assert!(opcodes.keys().all(|k| *k == OpcodeName::blake));
            println!(
                "class {} {} {} {}",
                hash,
                costs.vm_resources.n_steps,
                builtins.get(&BuiltinName::range_check).unwrap_or(&0),
                opcodes.get(&OpcodeName::blake).unwrap_or(&0)
            );
        }
    }

    pub fn run() {
        let args: Vec<_> = env::args().collect();
        assert_eq!(args.len(), 5);
        let count: usize = args[3].parse().unwrap();
        let rounds: usize = args[4].parse().unwrap();
        assert!((1..=600).contains(&count));
        let mut ctx = context(ChainId::Mainnet);
        ctx.bouncer_config = BouncerConfig::default();
        let initial = initial_state(&args[1], &args[2], None);
        class_costs(&initial);
        let inputs: Vec<_> = (0..count).map(transaction).collect();
        for round in 0..=rounds {
            let batch = inputs.clone();
            let state = initial.clone();
            let block = ctx.clone();
            let old = BlockHashAndNumber {
                number: BlockNumber(9990),
                hash: BlockHash(Felt::ONE),
            };
            let start = Instant::now();
            let mut executor = TransactionExecutor::pre_process_and_create(
                state,
                block,
                Some(old),
                Default::default(),
            )
            .unwrap();
            for (i, raw) in batch.into_iter().enumerate() {
                let tx = Invoke::create(raw, &ctx.chain_info().chain_id).unwrap();
                let hash = tx.tx_hash;
                let tx = AccountTransaction::new_with_default_flags(Account::Invoke(tx));
                let (info, changes) = executor.execute(&Transaction::Account(tx)).unwrap();
                let reverted = i % 4 == 3;
                assert_eq!(info.is_reverted(), reverted);
                if round == 0 {
                    dump(i, hash, &info, reverted, if reverted { 1 } else { 2 });
                }
                black_box((&info, &changes));
            }
            let summary = executor.finalize().unwrap();
            black_box(&summary);
            drop(executor);
            let ns = start.elapsed().as_nanos();
            if round == 0 {
                let w = summary.bouncer_weights;
                println!(
                    "weight {} {} {} {} {} {} {} {}",
                    w.l1_gas,
                    w.message_segment_length,
                    w.n_events,
                    w.state_diff_size,
                    w.sierra_gas.0,
                    w.n_txs,
                    w.proving_gas.0,
                    w.receipt_l2_gas.0
                );
                emit(0, &leaves(summary.state_diff));
                emit(1, &leaves(summary.compressed_state_diff.unwrap()));
                emit(2, &summary.initial_reads);
            } else {
                println!("ns {ns}");
            }
        }
    }
}

fn main() {
    fixture::run();
}
