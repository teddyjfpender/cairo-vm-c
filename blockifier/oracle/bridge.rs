// Integration check for a Rust consumer passing native starknet_api values.
// The same transaction and block constructors drive the Rust oracle.
#[path = "bridge/casm.rs"]
mod casm;
#[path = "bridge/starknet.rs"]
mod starknet;

#[allow(dead_code)]
mod fixture {
    include!("../main.rs");
    use super::{casm, starknet};
    use blockifier::{
        blockifier::transaction_executor::TransactionExecutor, execution::call_info::OpcodeName,
        transaction::transaction_execution::Transaction,
    };
    use cairo_vm::types::builtin_name::BuiltinName;
    use cairo_vm_c::{blockifier as bf, Class, Engine, Felt as Word};
    use starknet_api::block::{BlockHash, BlockHashAndNumber};

    use blockifier::state::cached_state::StateMaps;
    use starknet_api::{state::StorageKey, transaction::fields::TransactionSignature};
    use starknet_crypto::{get_public_key, rfc6979_generate_k, sign};

    fn compare_map(m: StateMaps, changes: &[(bf::Key, Word)]) {
        use bf::Key::*;
        use starknet::felt;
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
        assert_eq!(changes.len(), expected.len());
        for item in expected {
            assert!(changes.contains(&item), "missing {item:?}");
        }
    }

    fn make_tx(i: usize, chain: &ChainId, key: Option<Felt>) -> Account {
        let Some(key) = key else {
            return Account::Invoke(Invoke::create(transaction(i), chain).unwrap());
        };
        let InvokeTransaction::V3(mut input) = transaction(i) else {
            unreachable!()
        };
        let mut args = vec![Felt::ONE];
        args.extend(input.calldata.0.iter().copied());
        input.calldata = args.into();
        let mut tx = Invoke::create(InvokeTransaction::V3(input), chain).unwrap();
        let k = rfc6979_generate_k(&tx.tx_hash.0, &key, None);
        let signature = sign(&key, &tx.tx_hash.0, &k).unwrap();
        let InvokeTransaction::V3(v) = &mut tx.tx else {
            unreachable!()
        };
        v.signature = TransactionSignature(vec![signature.r, signature.s].into());
        Account::Invoke(tx)
    }

    struct Snapshot<'a> {
        sender_key: Word,
        owner: Option<(Word, Word)>,
        account: &'a Class<'a>,
        token: &'a Class<'a>,
        costs: [bf::Resources; 2],
    }

    impl<'a> bf::Parent<'a> for Snapshot<'a> {
        fn read(&self, key: bf::Key) -> Option<Word> {
            use bf::Key::*;
            Some(match key {
                ClassHash(a) if a == SENDER.into() => 0x1111.into(),
                ClassHash(a) if a == STRK.into() => 0x2222.into(),
                Storage(a, k) if a == SENDER.into() => match self.owner {
                    Some((slot, owner)) if k == slot => owner,
                    _ => 0.into(),
                },
                Storage(a, k) if a == STRK.into() && k == self.sender_key => INITIAL.into(),
                Declared(h) if h == 0x1111.into() || h == 0x2222.into() => 1.into(),
                _ => 0.into(),
            })
        }

        fn resolve(&self, hash: Word) -> Option<bf::Resolved<'a>> {
            let (class, index) = if hash == 0x1111.into() {
                (self.account, 0)
            } else if hash == 0x2222.into() {
                (self.token, 1)
            } else {
                return None;
            };
            Some(bf::Resolved {
                class,
                compiled_hash: Word::default(),
                code_bytes: 0,
                sierra: true,
                hash: self.costs[index],
                migration: None,
            })
        }
    }

    pub fn run() {
        let args: Vec<_> = env::args().collect();
        let use_host = args.last().unwrap() == "--use-rust-costs";
        let n = args.len() - usize::from(use_host);
        assert!(n == 3 || (n == 6 && args[3] == "--signed"));
        let (count, rounds, key) = if n == 6 {
            (
                args[4].parse::<usize>().unwrap(),
                args[5].parse::<usize>().unwrap(),
                Some(Felt::from(0x123456789abcdefu64)),
            ) // Published test key.
        } else {
            (4, 0, None)
        };
        assert!((4..=128).contains(&count) && rounds <= 1000);
        let engine = Engine::new(true).unwrap();
        let load = |path: &str| {
            let raw = serde_json::from_slice(&fs::read(path).unwrap()).unwrap();
            casm::compile_with_costs(&engine, &raw).unwrap()
        };
        let (account, account_cost, _) = load(&args[1]);
        let (token, token_cost, _) = load(&args[2]);
        let mut initial = initial_state(&args[1], &args[2], None);
        let owner = key.map(|secret| {
            let h = ClassHash(Felt::from(0x1111_u64));
            let real = CompiledClassV1::try_from_json_string(
                &fs::read_to_string(&args[1]).unwrap(),
                SierraVersion::new(1, 10, 0),
            )
            .unwrap();
            initial
                .class_hash_to_class
                .insert(h, RunnableCompiledClass::V1(real));
            let slot = selector_from_name("public_key").0;
            let public = get_public_key(&secret);
            initial
                .storage_view
                .insert((SENDER.into(), StorageKey::try_from(slot).unwrap()), public);
            (starknet::felt(slot), starknet::felt(public))
        });
        let mut costs = [account_cost, token_cost];
        for (cost, key) in costs.iter_mut().zip([0x1111_u64, 0x2222]) {
            let class = &initial.class_hash_to_class[&ClassHash(Felt::from(key))];
            let resources = class.estimate_casm_hash_computation_resources();
            let vm = resources.vm_resources;
            let steps = vm.n_steps as u64;
            if use_host {
                cost.steps = steps;
            }
            assert_eq!(cost.steps, steps);
            assert_eq!(
                cost.builtins[2],
                vm.builtin_instance_counter[&BuiltinName::range_check] as u64
            );
            assert_eq!(
                cost.blake,
                resources.opcode_instance_counter[&OpcodeName::blake] as u64
            );
        }
        let snapshot = Snapshot {
            account: &account,
            token: &token,
            sender_key: starknet::felt(get_fee_token_var_address(SENDER.into()).into()),
            costs,
            owner,
        };
        let mut ctx = context(ChainId::Mainnet);
        ctx.bouncer_config = BouncerConfig::default();
        let chain = &ctx.chain_info().chain_id;
        let block =
            starknet::block(ctx.block_info(), chain, STRK.into(), 0x500_u64.into()).unwrap();
        let mut payload: Vec<_> = (0..count).map(|i| make_tx(i, chain, key)).collect();
        let config = bf::Config::default();
        let run = |txs: &[Account]| {
            starknet::execute_verified(&engine, &snapshot, &block, Some(Felt::ONE), &config, txs)
        };
        let valid = run(&payload).unwrap();
        let old = BlockHashAndNumber {
            number: BlockNumber(9990),
            hash: BlockHash(Felt::ONE),
        };
        let rust_run = |batch: Vec<Account>, state, context, history| {
            let start = Instant::now();
            let mut executor = TransactionExecutor::pre_process_and_create(
                state,
                context,
                Some(history),
                Default::default(),
            )
            .unwrap();
            let mut receipts = Vec::with_capacity(batch.len());
            for tx in batch {
                let rust_tx = AccountTransaction::new_with_default_flags(tx);
                let (info, _) = executor.execute(&Transaction::Account(rust_tx)).unwrap();
                receipts.push(info);
            }
            let summary = executor.finalize().unwrap();
            drop(executor);
            (start.elapsed().as_nanos(), receipts, summary)
        };
        let check = |valid: &bf::Candidate, receipts: Vec<TransactionExecutionInfo>,
                     result: blockifier::blockifier::transaction_executor::BlockExecutionSummary| {
            assert_eq!(receipts.len(), valid.receipts.len());
            for (i, (info, receipt)) in receipts.iter().zip(&valid.receipts).enumerate() {
                assert_eq!(receipt.reverted, i % 4 == 3);
                assert_eq!(receipt.reverted, info.is_reverted());
                assert_eq!(receipt.fee, starknet::felt(info.receipt.fee.0.into()));
                let gas = info.receipt.gas;
                let da = info.receipt.da_gas;
                assert_eq!(receipt.gas, bf::Gas { l1: gas.l1_gas.0, l2: gas.l2_gas.0, data: gas.l1_data_gas.0 });
                assert_eq!(receipt.da, bf::Gas { l1: da.l1_gas.0, l2: da.l2_gas.0, data: da.l1_data_gas.0 });
                assert!(receipt.messages.is_empty() && info.accumulated_sorted_l2_to_l1_messages().is_empty());
                let events = info.accumulated_sorted_events();
                assert_eq!(receipt.events.len(), events.len());
                for (actual, want) in receipt.events.iter().zip(events) {
                    assert_eq!(actual.contract, starknet::felt(want.from_address.into()));
                    assert_eq!(actual.keys, want.content.keys.iter().map(|k| starknet::felt(k.0)).collect::<Vec<_>>());
                    assert_eq!(actual.data, want.content.data.0.iter().copied().map(starknet::felt).collect::<Vec<_>>());
                }
            }
            let w = result.bouncer_weights;
            assert_eq!(valid.weights.transactions, w.n_txs as u64);
            assert_eq!(valid.weights.events, w.n_events as u64);
            assert_eq!(valid.weights.diff_size, w.state_diff_size as u64);
            assert_eq!(valid.weights.l1_gas, w.l1_gas as u64);
            assert_eq!(valid.weights.message_words, w.message_segment_length as u64);
            assert_eq!(valid.weights.proving_gas, w.proving_gas.0);
            assert_eq!(valid.weights.sierra_gas, w.sierra_gas.0);
            assert_eq!(valid.weights.receipt_l2_gas, w.receipt_l2_gas.0);
            let changes = |rows: &[bf::Change]| rows.iter().map(|x| (x.key, x.after)).collect::<Vec<_>>();
            compare_map(result.state_diff.into(), &changes(&valid.diff));
            compare_map(result.compressed_state_diff.unwrap().into(), &changes(&valid.compressed));
            compare_map(result.initial_reads, &valid.os_reads);
        };
        let (_, receipts, result) =
            rust_run(payload.clone(), initial.clone(), ctx.clone(), old.clone());
        check(&valid, receipts, result);
        // Both paths receive the same already-hashed account envelopes.
        // C also recomputes the hash during admission. Neither clock
        // includes producing the signed inputs or comparing outputs.
        let c_run = || {
            let start = Instant::now();
            let out = run(&payload).unwrap();
            (start.elapsed().as_nanos(), out)
        };
        let rust = || rust_run(payload.clone(), initial.clone(), ctx.clone(), old.clone());
        for round in 0..rounds {
            let ((c, out), (rs, receipts, result)) = if round % 2 == 0 {
                (c_run(), rust())
            } else {
                let rust_first = rust();
                (c_run(), rust_first)
            };
            check(&out, receipts, result);
            println!("round {round} {c} {rs}");
        }
        let Account::Invoke(last) = &mut payload[3] else {
            unreachable!()
        };
        last.tx_hash = TransactionHash(Felt::ZERO);
        assert_eq!(run(&payload).unwrap_err(), starknet::Error::HashMismatch(3));
        // The returned candidate must still own its data after a failed retry.
        assert_eq!(valid.receipts[3].events.len(), 1);
        payload[3] = payload[0].clone();
        assert!(matches!(
            run(&payload),
            Err(starknet::Error::Execution(bf::Error {
                index: 3,
                reason: bf::Failure::Rejected
            }))
        ));
        println!("Typed V3 candidate matched Rust. Tampered hash and nonce replay rejected.");
    }
}

fn main() {
    fixture::run();
}
