# Compare complete candidates

Run the same sequential Invoke V3 workload through `bf_run_candidate` and
Blockifier's `TransactionExecutor` with default admission limits. Both
start a fresh block at height 10000 with an in-memory parent, old block
hash one at height 9990, and blob DA. Every fourth transfer reverts after
validation. The sender still pays the fee. The optional `--undeployed`
case changes those transfers to target an address with no code.

From the repository root, set `SEQUENCER` to the public checkout pinned
in [the oracle instructions](../README.md). Use Cairo 2.19.0 for the dummy
account and the bundled Cairo 1 ERC20 from that checkout.

```sh
export CFLAGS="-O3 -march=native -DCVM_USE_INT128"
export RUSTFLAGS="-Ctarget-cpu=native" CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
make all blockifier
python3 -B blockifier/oracle/build.py --full "$SEQUENCER"

fixtures="$SEQUENCER/crates/blockifier_test_utils/resources"
account="$fixtures/feature_contracts/cairo1/account_with_dummy_validate.cairo"
token="$fixtures/ERC20/ERC20_Cairo1/erc20.casm.json"
starknet-compile --single-file --allow-warnings "$account" build/account.sierra.json
starknet-sierra-compile build/account.sierra.json build/account.casm.json
oracle=build/oracle-sequencer/target/release/full
python3 -B blockifier/oracle/full/run.py "$oracle" build/account.casm.json "$token" \
    --counts 1 128 600 --rounds 5 --batches 2
```

To select a local Perseverance checkout, use `--full --perseverance` with
that checkout in the build step. Use the resulting `full` executable with
the same CASM files. If `CARGO_TARGET_DIR` is set, use the binary path the
build helper prints. On Linux, `--cpu N` pins both child processes to one
logical CPU. Keep the host idle during timing.

For each process, the first block supplies the untimed comparison trace.
The driver checks every transaction hash, disposition, fee, gas and DA
vector, ordered event and empty outbound message list. It also compares
all eight admission weights and every leaf of the canonical state diff,
compressed state diff and OS initial reads. Unordered maps are compared by
key. Missing or duplicate records, unexpected reverts and mismatches fail
the run before any speedup is reported.

By default C estimates each class's hash costs from the CASM and the
driver verifies the estimates against Rust. For a host that supplies its
own class metadata, `--use-rust-costs` passes the Rust resolver's static
step, range-check and Blake counts to the C class provider. This mode
skips testing the C estimator and records `checked_class_cost=false`.
Neither mode passes transaction results, fees or block weights between
executors.

Each timed round includes preprocessing, hashing, validation, execution,
fees, admission, state commits, alias allocation, finalization and executor
teardown. Inputs, class loading and trace printing are outside the clock.
The runner alternates process order across batches and reports raw
nanoseconds, input and binary digests, medians and their Rust/C ratio.

The dummy account always returns VALID. This isolates the single-threaded
executor workload. For a signature-checking account see the separate
[signed comparison](../README.md#signed-execution). This benchmark does
not exercise the node scheduler, database I/O, trie commitments or proving.
