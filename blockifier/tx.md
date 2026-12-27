# Starknet transaction identifiers

These functions implement the hash inputs used by
[starknet_api](https://github.com/starkware-libs/sequencer/tree/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_api/src)
in `transaction_hash.rs`, `core.rs` and `abi/abi_utils.rs`. They call the C VM's
Pedersen, Poseidon and Keccak implementations and allocate no heap memory.
The optional Pedersen table can be shared by workers.

Zero-initialize `BfTx`, fill the fields for one row and borrow any array
storage until execution returns. All arrays count felts. The chain ID is the
felt encoding of its short string. The query flag sets bit 128 of the signed
version and must be zero for an L1 handler.

| Kind | Versions hashed | Meaning of sender and calldata |
| --- | --- | --- |
| Invoke | 0, 1, 3 | Contract and args for v0, account and execute args otherwise |
| Declare | 0, 1, 2, 3 | Account and empty calldata. Supply class hash and, from v2, compiled hash |
| DeployAccount | 1, 3 | Derived address and constructor args. Supply class hash and salt |
| L1Handler | 0 | Destination contract and origin address followed by payload |
| Deploy | 0 | Derived address and constructor args. Archive use |

For the deploy forms, compute the sender with `bf_contract_address` and
a zero deployer. The transaction hash function recomputes and checks the
address. For the Deploy syscall, the deployer can be a contract address.
The selector field is used only by Invoke v0 and L1Handler. Prices, legacy
max fees and fees paid on L1 are unsigned 128-bit values. Use `l1_only = 1`
for early v3 bounds with a zero L2 row and no L1 data row. Otherwise v3
includes all three rows. Nonempty proof facts are included only for Invoke
v3. Signatures and the L1 fee are external to the signed preimage.

`bf_tx_valid` checks the shape, canonical felts and array ranges. Callers
own memory validity, decode untrusted RPC fields before narrowing integers,
and apply transaction admission and execution policy separately. Hash support
does not imply a version is admitted by the executor. For historical data only,
`bf_tx_matches_archive` also recognizes pre-version hashes up to mainnet
block 1470 inclusive and on other chains, as in upstream. Use `bf_tx_hash`
for live execution.

The test adapts all normal and supported query examples from
`crates/starknet_api/resources/transaction_hash.json` and the three
`deprecated_transaction_hash.json` records at the revision above. The
all-resource Invoke with proof facts is from mainnet block 9023035,
`crates/blockifier_reexecution/resources/raw_rpc_json_objects/transactions.json`.
Only hash-relevant fields are copied. The long-name selector cases use
independent Nettle Keccak permutation results. The same transaction corpus
runs with and without a prefix table.
