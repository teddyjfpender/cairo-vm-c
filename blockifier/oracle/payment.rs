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
