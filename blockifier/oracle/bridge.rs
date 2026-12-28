// Integration check for a Rust consumer passing native starknet_api values.
// The same transaction and block constructors drive the Rust oracle.
#[path = "bridge/check.rs"]
mod check;
#[allow(dead_code)]
#[path = "bridge/node.rs"]
mod node;
#[allow(dead_code)]
#[path = "bridge/starknet.rs"]
mod starknet;
#[path = "bridge/trees.rs"]
mod trees;

#[allow(dead_code)]
mod fixture {
    include!("../main.rs");
    use super::{check, starknet, trees};
    use blockifier::{
        blockifier::transaction_executor::TransactionExecutor, execution::call_info::OpcodeName,
        transaction::transaction_execution::Transaction,
    };
    use blockifier_c::{self as bf, casm, Class, Engine, Felt as Word};
    use cairo_vm::types::builtin_name::BuiltinName;
    use starknet_api::block::{BlockHash, BlockHashAndNumber};

    use starknet_api::{state::StorageKey, transaction::fields::TransactionSignature};
    use starknet_crypto::{get_public_key, rfc6979_generate_k, sign};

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

    // An independent account is deployed and signs a V3 declaration
    // in the same candidate. These are synthetic Sierra identities and
    // billable lengths. Use the actual V2 hashes of the fixture CASMs.
    fn accounts(paths: &[String], key: Felt, pricing: bf::Pricing, version: StarknetVersion) {
        use starknet_api::{
            contract_class::{
                compiled_class_hash::{HashVersion, HashableCompiledClass},
                ClassInfo, ContractClass,
            },
            executable_transaction::{
                DeclareTransaction as Declare, DeployAccountTransaction as Deploy,
            },
            transaction::{
                fields::ContractAddressSalt, DeclareTransaction, DeclareTransactionV3,
                DeployAccountTransaction, DeployAccountTransactionV3,
            },
        };
        let engine = Engine::new().unwrap();
        let mut registry = super::node::Registry::new(&engine, pricing);
        let mut session = bf::Session::new(&engine).unwrap();
        let hash = |h: u64| ClassHash(Felt::from(h));
        let mut ctx = versioned_context(ChainId::Mainnet, version);
        ctx.bouncer_config = BouncerConfig::default();
        let chain = &ctx.chain_info().chain_id;
        let signature = |h: TransactionHash| {
            let k = rfc6979_generate_k(&h.0, &key, None);
            let pair = sign(&key, &h.0, &k).unwrap();
            TransactionSignature(vec![pair.r, pair.s].into())
        };
        let mut bounds = resource_bounds();
        let ValidResourceBounds::AllResources(ref mut gas) = bounds else {
            unreachable!()
        };
        gas.l2_gas.max_amount = GasAmount(500_000_000);
        let mut deploy = Deploy::create(
            DeployAccountTransaction::V3(DeployAccountTransactionV3 {
                class_hash: hash(0x1111),
                contract_address_salt: ContractAddressSalt(Felt::from(42_u64)),
                constructor_calldata: vec![get_public_key(&key)].into(),
                signature: Default::default(),
                nonce: Nonce(Felt::ZERO),
                resource_bounds: bounds,
                nonce_data_availability_mode: DataAvailabilityMode::L1,
                fee_data_availability_mode: DataAvailabilityMode::L1,
                paymaster_data: Default::default(),
                tip: Default::default(),
            }),
            chain,
        )
        .unwrap();
        let DeployAccountTransaction::V3(raw) = &mut deploy.tx else {
            unreachable!()
        };
        raw.signature = signature(deploy.tx_hash);
        let sender = deploy.contract_address;
        let mut state = initial_state(
            &paths[1],
            &paths[2],
            Some((sender, hash(0x1111), hash(0x2222))),
        );
        for (h, i, minor) in [(hash(0x1111), 1, 10), (hash(0x2222), 2, 7)] {
            let RunnableCompiledClass::V1(class) = &state.class_hash_to_class[&h] else {
                unreachable!()
            };
            let digest = class.hash(&HashVersion::V2);
            state.compiled_hashes.insert(h, digest);
            registry
                .insert_verified(
                    h,
                    digest,
                    [1, minor, 0],
                    &serde_json::from_slice(&fs::read(&paths[i]).unwrap()).unwrap(),
                )
                .unwrap();
        }
        let casm: serde_json::Value =
            serde_json::from_slice(&fs::read(&paths[1]).unwrap()).unwrap();
        let version = SierraVersion::new(1, 10, 0);
        let class = ContractClass::V1((
            serde_json::from_value(casm.clone()).unwrap(),
            version.clone(),
        ));
        let digest = class.compiled_class_hash();
        // Reject a mismatched digest or fork profile before caching the image.
        let other = match pricing {
            bf::Pricing::Public => bf::Pricing::Chained,
            bf::Pricing::Chained => bf::Pricing::Public,
        };
        let mut wrong = super::node::Registry::new(&engine, other);
        assert_eq!(
            wrong
                .insert_verified(hash(0x3333), digest, [1, 10, 0], &casm)
                .unwrap_err(),
            "CASM pricing does not match linked Blockifier"
        );
        assert_eq!(
            registry
                .insert_verified(
                    hash(0x3333),
                    starknet_api::core::CompiledClassHash(Felt::ONE),
                    [1, 10, 0],
                    &casm
                )
                .unwrap_err(),
            "CASM V2 digest mismatch"
        );
        let info = ClassInfo::new(&class, 512, 128, version).unwrap();
        registry
            .insert_verified(hash(0x3333), digest, [1, 10, 0], &casm)
            .unwrap();
        let mut declare = Declare::create(
            DeclareTransaction::V3(DeclareTransactionV3 {
                class_hash: hash(0x3333),
                compiled_class_hash: digest,
                sender_address: sender,
                resource_bounds: bounds,
                tip: Default::default(),
                signature: Default::default(),
                nonce: Nonce(Felt::ONE),
                nonce_data_availability_mode: DataAvailabilityMode::L1,
                fee_data_availability_mode: DataAvailabilityMode::L1,
                paymaster_data: Default::default(),
                account_deployment_data: Default::default(),
            }),
            info,
            chain,
        )
        .unwrap();
        let DeclareTransaction::V3(raw) = &mut declare.tx else {
            unreachable!()
        };
        raw.signature = signature(declare.tx_hash);
        let history = BlockHashAndNumber {
            number: BlockNumber(9990),
            hash: BlockHash(Felt::ONE),
        };
        let mut payload = [Account::DeployAccount(deploy), Account::Declare(declare)];
        // Retag the same CASM within the same metering regime. Both metadata
        // copies agree with each other, but differ from the installed image.
        let other_version = SierraVersion::new(1, 10, 1);
        let retagged =
            CompiledClassV1::try_from_json_string(&casm.to_string(), other_version.clone())
                .unwrap();
        assert_eq!(retagged.hash(&HashVersion::V2), digest);
        assert_eq!(
            registry.bind_v1(hash(0x3333), &retagged).unwrap_err(),
            "migration identity mismatch"
        );
        let mut changed = payload.clone();
        let Account::Declare(d) = &mut changed[1] else {
            unreachable!()
        };
        let ContractClass::V1((_, version)) = &mut d.class_info.contract_class else {
            unreachable!()
        };
        *version = other_version.clone();
        d.class_info.sierra_version = other_version;
        assert!(matches!(
            registry.execute(
                &mut session,
                state.clone(),
                &ctx,
                Some(&history),
                &changed,
                2
            ),
            Err(starknet::Error::UnsupportedTransaction(1))
        ));
        let mut oracle = TransactionExecutor::pre_process_and_create(
            state.clone(),
            ctx.clone(),
            Some(history.clone()),
            Default::default(),
        )
        .unwrap();
        let infos: Vec<_> = payload
            .iter()
            .cloned()
            .map(|tx| {
                oracle
                    .execute(&Transaction::Account(
                        AccountTransaction::new_with_default_flags(tx),
                    ))
                    .unwrap()
                    .0
            })
            .collect();
        let expected = oracle.finalize().unwrap();
        let output = registry
            .execute(
                &mut session,
                state.clone(),
                &ctx,
                Some(&history),
                &payload,
                2,
            )
            .unwrap();
        // The same payload in a block whose version has no candidate rules here.
        let old = versioned_context(ChainId::Mainnet, StarknetVersion::V0_14_3);
        let Err(starknet::Error::UnsupportedVersion(name)) =
            registry.execute(&mut session, state.clone(), &old, Some(&history), &payload, 2)
        else {
            panic!("a block of 0.14.3 was not refused by its version")
        };
        assert!(name.to_string().ends_with(" 0.14.3"));
        assert_eq!(output.summary.state_diff, expected.state_diff);
        assert_eq!(
            output.summary.compressed_state_diff,
            expected.compressed_state_diff
        );
        assert_eq!(output.summary.initial_reads, expected.initial_reads);
        assert_eq!(output.summary.bouncer_weights, expected.bouncer_weights);
        assert_eq!(
            output.summary.casm_hash_computation_data_sierra_gas,
            expected.casm_hash_computation_data_sierra_gas
        );
        assert_eq!(
            output.summary.casm_hash_computation_data_proving_gas,
            expected.casm_hash_computation_data_proving_gas
        );
        for delta in [
            &output.report.candidate.diff,
            &output.report.candidate.compressed,
        ] {
            let declarations: Vec<_> = delta
                .iter()
                .filter_map(|d| {
                    if let bf::Key::Declared(h) = d.key {
                        Some((h, d.before, d.after))
                    } else {
                        None
                    }
                })
                .collect();
            assert_eq!(
                declarations,
                vec![(starknet::felt(hash(0x3333).0), Word::ZERO, Word::ONE)]
            );
        }
        check::report(&output.report, &infos, expected);
        // The least gas with which Blockifier accepts either transaction, and one unit
        // less. Neither can be reverted, so there the block ends.
        let with = |i: usize, amount: u64| {
            let mut bounds = bounds;
            let ValidResourceBounds::AllResources(ref mut gas) = bounds else {
                unreachable!()
            };
            gas.l2_gas.max_amount = GasAmount(amount);
            let mut out = payload.clone();
            match &mut out[i] {
                Account::DeployAccount(d) => {
                    let DeployAccountTransaction::V3(raw) = &mut d.tx else {
                        unreachable!()
                    };
                    raw.resource_bounds = bounds;
                    *d = Deploy::create(d.tx.clone(), chain).unwrap();
                    let DeployAccountTransaction::V3(raw) = &mut d.tx else {
                        unreachable!()
                    };
                    raw.signature = signature(d.tx_hash);
                }
                Account::Declare(d) => {
                    let DeclareTransaction::V3(raw) = &mut d.tx else {
                        unreachable!()
                    };
                    raw.resource_bounds = bounds;
                    *d = Declare::create(d.tx.clone(), d.class_info.clone(), chain).unwrap();
                    let DeclareTransaction::V3(raw) = &mut d.tx else {
                        unreachable!()
                    };
                    raw.signature = signature(d.tx_hash);
                }
                _ => unreachable!(),
            }
            out
        };
        let theirs = |batch: &[Account]| {
            let mut oracle = TransactionExecutor::pre_process_and_create(
                state.clone(),
                ctx.clone(),
                Some(history.clone()),
                Default::default(),
            )
            .unwrap();
            let mut infos = vec![];
            for tx in batch {
                let tx = AccountTransaction::new_with_default_flags(tx.clone());
                match oracle.execute(&Transaction::Account(tx)) {
                    Ok((info, _)) => infos.push(info),
                    Err(_) => return Err(infos.len()),
                }
            }
            Ok((infos, oracle.finalize().unwrap()))
        };
        for i in 0..2 {
            let (mut low, mut high) = (0, 500_000_000);
            while high - low > 1 {
                let middle = (low + high) / 2;
                match theirs(&with(i, middle)) {
                    Ok(_) => high = middle,
                    Err(at) => {
                        assert_eq!(at, i);
                        low = middle;
                    }
                }
            }
            let mut ours = |amount| {
                let batch = with(i, amount);
                registry.execute(&mut session, state.clone(), &ctx, Some(&history), &batch, 2)
            };
            let (infos, summary) = theirs(&with(i, high)).unwrap();
            check::report(&ours(high).unwrap().report, &infos, summary);
            assert!(matches!(
                ours(low),
                Err(starknet::Error::Execution(bf::Error {
                    index,
                    reason: bf::Failure::Rejected
                })) if index == i
            ));
        }
        // A real CASM entry is exposed as an L1 handler in a synthetic
        // class. Its single argument stores the L1 sender. An extra word
        // makes the ABI decoder panic, testing a reverted incoming message.
        use starknet_api::{
            executable_transaction::{L1HandlerTransaction as Handler, Transaction as Envelope},
            transaction::{fields::Fee, L1HandlerTransaction, TransactionVersion},
        };
        let mut image = casm.clone();
        let selector = selector_from_name("receive_from_l1");
        let mut entry = image["entry_points_by_type"]["CONSTRUCTOR"][0].clone();
        entry["selector"] = serde_json::json!(selector.0.to_hex_string());
        image["entry_points_by_type"]["L1_HANDLER"] = serde_json::json!([entry]);
        let handler_class =
            CompiledClassV1::try_from_json_string(&image.to_string(), SierraVersion::new(1, 10, 0))
                .unwrap();
        let digest = handler_class.hash(&HashVersion::V2);
        let recipient: ContractAddress = 0x555_u64.into();
        let h = hash(0x4444);
        state.address_to_class_hash.insert(recipient, h);
        state.compiled_hashes.insert(h, digest);
        state
            .class_hash_to_class
            .insert(h, RunnableCompiledClass::V1(handler_class));
        registry
            .insert_verified(h, digest, [1, 10, 0], &image)
            .unwrap();
        let handler = |contract_address, nonce: u64, words: Vec<Felt>| {
            Envelope::L1Handler(
                Handler::create(
                    L1HandlerTransaction {
                        version: TransactionVersion::ZERO,
                        nonce: Nonce(nonce.into()),
                        contract_address,
                        entry_point_selector: selector,
                        calldata: words.into(),
                    },
                    chain,
                    Fee(1),
                )
                .unwrap(),
            )
        };
        let mut batch = [
            Envelope::Account(payload[0].clone()),
            handler(recipient, 42, vec![Felt::from(9_u64)]),
            Envelope::Account(payload[1].clone()),
            handler(recipient, 43, vec![Felt::from(8_u64), Felt::ONE]),
            handler(0x777_u64.into(), 44, vec![Felt::ONE]),
        ];
        for n in [1, 4] {
            let mut oracle = TransactionExecutor::pre_process_and_create(
                state.clone(),
                ctx.clone(),
                Some(history.clone()),
                Default::default(),
            )
            .unwrap();
            let infos: Vec<_> = batch
                .iter()
                .cloned()
                .map(|tx| {
                    let tx = match tx {
                        Envelope::Account(t) => {
                            Transaction::Account(AccountTransaction::new_with_default_flags(t))
                        }
                        Envelope::L1Handler(t) => Transaction::L1Handler(t),
                    };
                    oracle.execute(&tx).unwrap().0
                })
                .collect();
            assert!(!infos[1].is_reverted() && infos[3].is_reverted() && infos[4].is_reverted());
            let expected = oracle.finalize().unwrap();
            let mut out = registry
                .execute(&mut session, state.clone(), &ctx, Some(&history), &batch, n)
                .unwrap();
            assert_eq!(
                out.summary.casm_hash_computation_data_sierra_gas,
                expected.casm_hash_computation_data_sierra_gas
            );
            assert_eq!(
                out.summary.casm_hash_computation_data_proving_gas,
                expected.casm_hash_computation_data_proving_gas
            );
            let hashes: Vec<_> = batch
                .iter()
                .map(|t| match t {
                    Envelope::Account(a) => a.tx_hash(),
                    Envelope::L1Handler(h) => h.tx_hash,
                })
                .collect();
            assert_eq!(out.check_native(&hashes, &infos), Ok(()));
            assert_eq!(out.check_native(&hashes[..4], &infos), Err(4));
            out.report.candidate.receipts[0].da.data ^= 1;
            assert_eq!(out.check_native(&hashes, &infos), Err(0));
            out.report.candidate.receipts[0].da.data ^= 1;
            out.report.candidate.receipts[0].usage.vm.steps ^= 1;
            assert_eq!(out.check_native(&hashes, &infos), Err(0));
            out.report.candidate.receipts[0].usage.vm.steps ^= 1;
            out.report.candidate.receipts[0].usage.storage_updates ^= 1;
            assert_eq!(out.check_native(&hashes, &infos), Err(0));
            out.report.candidate.receipts[0].usage.storage_updates ^= 1;
            out.report.candidate.receipts[1].usage.messages ^= 1;
            assert_eq!(out.check_native(&hashes, &infos), Err(1));
            out.report.candidate.receipts[1].usage.messages ^= 1;
            out.report.candidate.receipts[2].usage.code_bytes ^= 1;
            assert_eq!(out.check_native(&hashes, &infos), Err(2));
            out.report.candidate.receipts[2].usage.code_bytes ^= 1;
            out.report.candidate.receipts[1].calls[0].parent = Some(0);
            assert_eq!(out.check_native(&hashes, &infos), Err(1));
            out.report.candidate.receipts[1].calls[0].parent = None;
            out.report.candidate.receipts[2].events[0].call ^= 1;
            assert_eq!(out.check_native(&hashes, &infos), Err(2));
            out.report.candidate.receipts[2].events[0].call ^= 1;
            let text = out.report.reverts[0].text.take();
            assert_eq!(out.check_native(&hashes, &infos), Err(3));
            out.report.reverts[0].text = text;
            assert_eq!(out.check_native(&hashes, &infos), Ok(()));
            check::report(&out.report, &infos, expected);
        }
        let Envelope::L1Handler(bad) = &mut batch[3] else {
            unreachable!()
        };
        bad.tx_hash = Default::default();
        assert!(matches!(
            registry.execute(&mut session, state.clone(), &ctx, Some(&history), &batch, 4),
            Err(starknet::Error::HashMismatch(3))
        ));
        let Envelope::L1Handler(bad) = &mut batch[3] else {
            unreachable!()
        };
        bad.paid_fee_on_l1 = Fee(0);
        assert!(matches!(
            registry.execute(&mut session, state.clone(), &ctx, Some(&history), &batch, 4),
            Err(starknet::Error::UnsupportedTransaction(3))
        ));
        let Account::Declare(d) = &mut payload[1] else {
            unreachable!()
        };
        let DeclareTransaction::V3(raw) = &mut d.tx else {
            unreachable!()
        };
        raw.compiled_class_hash = Default::default();
        assert!(matches!(
            registry.execute(&mut session, state, &ctx, Some(&history), &payload, 2),
            Err(starknet::Error::UnsupportedTransaction(1))
        ));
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
        if args[1] == "--trees" {
            let [count, seed] = [3, 4].map(|i| args[i].parse().unwrap());
            let version = StarknetVersion::try_from(args[5].clone()).unwrap();
            return trees::run(&args[2], count, seed, versioned_context(ChainId::Mainnet, version));
        }
        let use_host = args.last().unwrap() == "--use-rust-costs";
        let chained = args.last().unwrap() == "--chained-os";
        let n = args.len() - usize::from(use_host || chained);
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
        let engine = Engine::new().unwrap();
        let load = |path: &str| {
            let raw = serde_json::from_slice(&fs::read(path).unwrap()).unwrap();
            let pricing = if chained {
                bf::Pricing::Chained
            } else {
                bf::Pricing::Public
            };
            casm::compile_for(&engine, &raw, pricing).unwrap()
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
        let check = |valid: &bf::Candidate, receipts: Vec<TransactionExecutionInfo>, result| {
            for (i, receipt) in valid.receipts.iter().enumerate() {
                assert_eq!(receipt.reverted, i % 4 == 3);
                assert!(receipt.messages.is_empty());
            }
            check::candidate(valid, &receipts, result);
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
        if let Some(key) = key {
            let pricing = if chained {
                bf::Pricing::Chained
            } else {
                bf::Pricing::Public
            };
            for version in [StarknetVersion::V0_14_4, StarknetVersion::V0_14_5] {
                accounts(&args, key, pricing, version);
            }
        }
        println!("Typed V3 candidate matched Rust. Tampered hash and nonce replay rejected.");
    }
}

fn main() {
    // Fifty calls deep, the Rust executor needs more than a usual stack.
    let run = std::thread::Builder::new()
        .stack_size(1 << 29)
        .spawn(fixture::run);
    if run.unwrap().join().is_err() {
        std::process::exit(1);
    }
}
