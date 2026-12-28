// Generate a public offline fixture. The output contains transaction inputs only.
mod fixture;

#[allow(dead_code)]
mod vectors {
    use super::fixture::vector;
    include!("../../../blockifier/signed/vectors.rs");

    fn amounts(nonce: u64) -> Vec<u64> {
        let overdraw = 1_000_000_000_000_001;
        match nonce {
            1 => vec![7],
            2 => vec![13, overdraw],
            n => {
                let count = if n % 4 == 0 { 2 + (n / 4) % 3 } else { 1 };
                let mut values: Vec<_> = (0..count).map(|i| 1 + (37 * n + 11 * i) % 997).collect();
                if n % 8 == 0 {
                    *values.last_mut().unwrap() = overdraw;
                }
                values
            }
        }
    }

    pub(super) fn generate(n: u64) {
        let key = Felt::from(0x123456789abcdefu64); // Same public fixture key as vectors.rs.
        let public = get_public_key(&key);
        let salt = Felt::from(42u64);
        let account = vector("ACCOUNT_HASH");
        let sender = get_contract_address(salt, account, &[public], Felt::ZERO);
        assert_eq!(public, vector("PUBLIC_KEY"));
        assert_eq!(sender, vector("SENDER"));
        let transfer = get_selector_from_name("transfer").unwrap();
        let empty = poseidon_hash_many(&[]);
        let costs = poseidon_hash_many(&[
            Felt::ZERO,
            resource("L1_GAS", 100_000),
            resource("L2_GAS", 100_000_000),
            resource("L1_DATA", 100_000),
        ]);

        // Count, then [nonce, r, s, calldata length, calldata...] per transaction.
        println!("{n:#x}");
        for nonce in 0..n {
            let (name, data) = if nonce == 0 {
                ("deploy_account", vec![public])
            } else {
                let amounts = amounts(nonce);
                let mut data = vec![Felt::from(amounts.len())];
                for amount in amounts {
                    data.extend([
                        Felt::from(0x400u64),
                        transfer,
                        Felt::THREE,
                        Felt::from(0x200u64),
                        Felt::from(amount),
                        Felt::ZERO,
                    ]);
                }
                ("invoke", data)
            };
            let mut preimage = vec![
                label(name),
                Felt::THREE,
                sender,
                costs,
                empty,
                label("BF_SIGNED_TEST"),
                Felt::from(nonce),
                Felt::ZERO,
            ];
            if nonce == 0 {
                preimage.extend([poseidon_hash_many(&data), account, salt]);
            } else {
                preimage.extend([empty, poseidon_hash_many(&data)]);
            }
            let hash = poseidon_hash_many(&preimage);
            let k = rfc6979_generate_k(&hash, &key, None);
            let sig = sign(&key, &hash, &k).unwrap();
            assert!(verify(&public, &hash, &sig.r, &sig.s).unwrap());
            if let Some(prefix) = ["DEPLOY", "PAY", "REVERT"].get(nonce as usize) {
                assert_eq!(hash, vector(&format!("{prefix}_HASH")));
                assert_eq!(sig.r, vector(&format!("{prefix}_R")));
                assert_eq!(sig.s, vector(&format!("{prefix}_S")));
            }
            for word in [Felt::from(nonce), sig.r, sig.s, Felt::from(data.len())]
                .into_iter()
                .chain(data)
            {
                println!("{word:#x}");
            }
        }
    }
}

fn main() {
    let args: Vec<_> = std::env::args().collect();
    assert_eq!(args.len(), 2, "usage: sign-block N");
    let n = args[1].parse().unwrap();
    assert!((3..=10_000).contains(&n));
    vectors::generate(n);
}
