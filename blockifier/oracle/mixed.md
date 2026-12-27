# Mixed Cairo 0 and CASM at block 20,061,151

This standalone replay fills the height between the [two longer
windows](window.md). It starts at the verified state root of 20,061,150
and checks that the output matches the parent of 20,061,152. All three
runs have independent initial state. The [200-block replay](window.md#one-parent-for-200-blocks)
also exercises the same calls without restarting. Only the original 100-block window
is used to score performance.

Use the trusted CVM-216 checkout and Perseverance binaries from the
[build instructions](window.md#reproducing-the-modern-comparison). Use
a `window_rust` build with the Cairo 0 class loader. Only `capture`
requires network access. It uses the Starknet mainnet RPC over HTTPS.

```sh
mixed=blockifier/build/mainnet-mixed
python3 -B blockifier/oracle/mixed.py capture "$mixed"
python3 -B blockifier/oracle/mixed.py replay "$mixed" "$ORACLE" "$bin/fees" "$bin/window_rust"
python3 -B blockifier/oracle/mixed.py replay "$mixed" "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --workers 4
python3 -B blockifier/oracle/test_mixed.py
python3 -B blockifier/oracle/test_mixed.py --images "$mixed"
```

The second Invoke V3 sender is a Cairo 0.10.1 proxy. Its account leaf
authenticates the proxy class hash, and a storage opening authenticates
the implementation hash. The RPC trace shows delegation to that same
class for validation and execution. For both classes the driver checks
the decoded image digest, recomputes the [legacy class hash](legacy_hash.py)
and verifies a zero compiled-class leaf. The remaining seven classes
come from the pinned execution archive. Their V2 compiled hashes are
checked against fresh openings at 20,061,150.

The [key list](mixed-keys.json) includes 50 storage slots from a paired
execution witness and 19 alias slots. The driver also opens the delayed
block-hash slot. The input stream supplies only authenticated classes,
parent reads, header context and transactions. The trace, receipts and
expected state changes stay in the verifier.

On 27 December 2026, both the serial and four-worker comparisons with VM
`5b2aa72` matched both successful transactions, 14 events, the state
changes, all four commitments and the block hash. The state root was
`0x75a8c7b37e30e1b307e5e978ea833ad2cc07a9da39569ca556f8822ce49b6c1`.

The optional image test recomputes each original class hash and changes a
hint, ABI name, program word, builtin order, entry selector and entry offset
independently. Each change must alter the hash even without the file digest.
A changed compiler version must fail before hashing.
