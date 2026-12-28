// Sequential signed V3 execution on a fresh in-memory Blockifier ledger.
mod fixture;

#[allow(dead_code)]
mod reference {
    // Share the oracle's block context, CASM loader, resource bounds, receipt
    // formatting and state checks without changing its three-transaction CLI.
    include!("../../../blockifier/oracle/main.rs");
    use super::fixture::vector;
    use starknet_api::{
        executable_transaction::DeployAccountTransaction as Deploy,
        transaction::{
            fields::{ContractAddressSalt, TransactionSignature},
            DeployAccountTransaction, DeployAccountTransactionV3,
        },
    };
    use std::collections::BTreeMap;

    struct Block {
        deploy: DeployAccountTransaction,
        invokes: Vec<InvokeTransaction>,
        events: Vec<usize>,
        recipients: BTreeMap<u64, u64>,
    }

    fn parse(path: &str, sender: ContractAddress, class_hash: ClassHash) -> Block {
        let text = fs::read_to_string(path).unwrap();
        let mut words = text.lines().map(|line| {
            let f = Felt::from_hex(line).unwrap();
            assert_eq!(format!("{f:#x}"), line, "noncanonical input");
            f
        });
        let mut next = || words.next().expect("truncated block");
        let count = u64::try_from(next()).unwrap();
        assert!((3..=10_000).contains(&count));
        let mut record = |i: u64| {
            let nonce = Nonce(next());
            assert_eq!(nonce.0, Felt::from(i));
            let signature = TransactionSignature(vec![next(), next()].into());
            let len = u64::try_from(next()).unwrap();
            assert!((1..=25).contains(&len));
            let data: Vec<_> = (0..len).map(|_| next()).collect();
            (nonce, signature, data)
        };
        let (nonce, signature, data) = record(0);
        assert_eq!(data, [vector("PUBLIC_KEY")]);
        let deploy = DeployAccountTransaction::V3(DeployAccountTransactionV3 {
            class_hash,
            contract_address_salt: ContractAddressSalt(Felt::from(42_u64)),
            constructor_calldata: data.into(),
            signature,
            nonce,
            resource_bounds: resource_bounds(),
            nonce_data_availability_mode: DataAvailabilityMode::L1,
            fee_data_availability_mode: DataAvailabilityMode::L1,
            paymaster_data: Default::default(),
            tip: Default::default(),
        });
        let mut block = Block {
            deploy,
            invokes: Vec::new(),
            events: vec![1],
            recipients: BTreeMap::from([(RECIPIENT, 0)]),
        };
        let transfer = [
            Felt::from(STRK),
            selector_from_name("transfer").0,
            Felt::THREE,
        ];
        for i in 1..count {
            let (nonce, signature, data) = record(i);
            let calls = u64::try_from(data[0]).unwrap();
            assert!((1..=4).contains(&calls));
            assert_eq!(data.len(), 1 + 6 * calls as usize);
            let mut amount = 0_u64;
            for call in data[1..].chunks_exact(6) {
                assert_eq!(call[..3], transfer);
                let recipient = u64::try_from(call[3]).unwrap();
                assert!(recipient == RECIPIENT || (0x1000..=0x11ff).contains(&recipient));
                // Keep zero balances for recipients seen only in reverted calls.
                block.recipients.entry(recipient).or_default();
                assert_eq!(call[5], Felt::ZERO);
                amount = amount.checked_add(u64::try_from(call[4]).unwrap()).unwrap();
            }
            // A deliberate overdraw rolls back every transfer in the invoke.
            if amount > INITIAL {
                block.events.push(1);
            } else {
                block.events.push(1 + calls as usize);
                for call in data[1..].chunks_exact(6) {
                    let recipient = u64::try_from(call[3]).unwrap();
                    let balance = block.recipients.get_mut(&recipient).unwrap();
                    *balance = balance
                        .checked_add(u64::try_from(call[4]).unwrap())
                        .unwrap();
                }
            }
            block
                .invokes
                .push(InvokeTransaction::V3(InvokeTransactionV3 {
                    sender_address: sender,
                    nonce,
                    signature,
                    calldata: data.into(),
                    resource_bounds: resource_bounds(),
                    nonce_data_availability_mode: DataAvailabilityMode::L1,
                    fee_data_availability_mode: DataAvailabilityMode::L1,
                    tip: Default::default(),
                    paymaster_data: Default::default(),
                    account_deployment_data: Default::default(),
                    proof_facts: Default::default(),
                }));
        }
        assert!(words.next().is_none(), "trailing block data");
        block
    }

    pub(super) fn run(account: &str, token: &str, path: &str, rounds: usize) {
        let ctx = context(ChainId::Other("BF_SIGNED_TEST".into()));
        let chain = &ctx.chain_info().chain_id;
        let class = ClassHash(vector("ACCOUNT_HASH"));
        let sender = ContractAddress::try_from(vector("SENDER")).unwrap();
        let initial = initial_state(
            account,
            token,
            Some((sender, class, ClassHash(vector("TOKEN_HASH")))),
        );
        let block = parse(path, sender, class);
        let count = block.events.len();
        for round in 0..=rounds {
            let mut state = CachedState::new(initial.clone());
            let deploy = block.deploy.clone();
            let batch = block.invokes.clone();
            let mut fees = 0_u128;
            let start = Instant::now();
            let first = Account::DeployAccount(Deploy::create(deploy, chain).unwrap());
            let calls = batch
                .into_iter()
                .map(|raw| Account::Invoke(Invoke::create(raw, chain).unwrap()));
            for (i, tx) in std::iter::once(first).chain(calls).enumerate() {
                let hash = tx.tx_hash();
                let info = AccountTransaction::new_with_default_flags(tx)
                    .execute(&mut state, &ctx)
                    .unwrap();
                let reverted = i != 0 && block.events[i] == 1;
                assert_eq!(info.is_reverted(), reverted, "transaction {i}");
                if round == 0 {
                    dump(i, hash, &info, reverted, block.events[i]);
                }
                fees += info.receipt.fee.0;
                black_box(&info);
            }
            let ns = start.elapsed().as_nanos();
            assert_eq!(state.get_nonce_at(sender).unwrap().0, Felt::from(count));
            assert_eq!(state.get_class_hash_at(sender).unwrap(), class);
            let balance = |address| {
                let (low, high) = state.get_fee_token_balance(address, STRK.into()).unwrap();
                assert_eq!(high, Felt::ZERO);
                u64::try_from(low).unwrap()
            };
            let mut values = vec![balance(sender)];
            for (&recipient, &expected) in &block.recipients {
                let actual = balance(recipient.into());
                assert_eq!(actual, expected, "recipient {recipient:#x}");
                values.push(actual);
            }
            let sequencer = balance(SEQUENCER.into());
            assert_eq!(sequencer as u128, fees);
            values.push(sequencer);
            assert_eq!(
                values.iter().map(|&v| v as u128).sum::<u128>(),
                INITIAL as u128
            );
            if round == 0 {
                println!("{{\"nonce\":{count},\"balances\":{values:?}}}");
            } else {
                println!("{{\"round\":{round},\"ns\":{ns}}}");
            }
        }
    }
}

fn main() {
    let args: Vec<_> = std::env::args().collect();
    assert_eq!(
        args.len(),
        5,
        "usage: block-peer ACCOUNT TOKEN CORPUS ROUNDS"
    );
    let rounds = args[4].parse().unwrap();
    assert!(rounds <= 10_000);
    reference::run(&args[1], &args[2], &args[3], rounds);
}
