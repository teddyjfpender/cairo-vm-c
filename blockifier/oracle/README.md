# Paired Rust executor

See [mainnet verification](window.md) for the historical and modern
windows, execution profiles and the integration benchmark.

See [typed adapter measurements](adapter.md) for heap request counts,
production receipt checks and producer capture tests.

Run the commands below in the folder `blockifier/`.

## The published crates

`make compare` builds [the oracle](public.py) on `blockifier` 0.21.0-rc.1 from
crates.io, with [Cargo.lock](Cargo.lock) pinning every package. It takes no timings. It compares:

* 10,000 gas and fee vectors for each of the 15 versions, and the
  prices of all syscalls (`../check_fees.py`),
* the costs of class hashes and migrations (`class_cost.py`),
* the signed deployment, payment and paid revert (`check_signed.py`),
* 32 signed payments through the Rust binding, a separate signed
  DeployAccount and Declare in one block through the typed adapter, each also with the
  least L2 gas that Blockifier accepts and one unit less, and
  rejection of a tampered compiled hash (`bridge.rs`),
* chosen and 2,000 random trees of calls (`trees.rs`), each as a transaction alone in a
  block and then up to forty together. They fail at any depth, run out of gas or steps,
  mix both kinds of metering, deploy, replace classes and use all syscalls. Sixteen of them
  run with the least gas that Blockifier includes and one unit less. Others need the larger
  worker, have 3,000 or 3,001 events, or succeed and then fail the check of the fee,
* seven envelopes that Blockifier includes and for which C must have no verdict.

The last three run once under 0.14.4 and once under 0.14.5 at the release candidate, with
other random trees for each. A block of 0.14.3 must be refused by name.

For blocks [check.rs](check.rs) wants the same status, gas, DA gas, fee, ordered events
and messages, usage (steps, holes, builtins, reverted gas and steps), every call with its
result and gas, all block weights, both state diffs, exact revert diagnostics and the reads for the OS. A refused tree fails the
comparison unless both executors reject it. On a full block both must
agree on the split index, execute the prefix and continue with the rest.

## Per-transaction driver

The Rust side uses Blockifier's account transaction path directly with a
fresh cached state per batch. The measured loop starts with prepared
Invoke V3 inputs, computes each transaction hash, runs account validation,
execution and the STRK fee transfer, commits, and drops each receipt. It
does not measure parsing, setup, the initial warm-up batch, state inspection,
JSON formatting, block admission, trie persistence, or network I/O.

Pass the account CASM, token CASM, transaction count and timed round count
as four positional arguments. The first batch prints one JSON line per
transaction, followed by one state line. Timed batches each print a single
line with the round number and elapsed nanoseconds for the whole batch.
The receipt field order is shown below, using placeholders for the hashes
and values.

```json
{"tx":0,"hash":"0x...","reverted":false,"fee":0,"gas":[0,0,0],"da":[0,0,0],"events":[["0x400",["0x..."],["0x..."]]]}
{"nonce":1,"balances":[0,0,0]}
{"round":1,"ns":0}
```

Gas order is L1, L2, L1 data. Events carry origin, ordered keys and ordered
data. Balances are sender, recipient, sequencer in that order. The binary
checks the sender nonce, zero high balances, conservation, expected payload
successes, fee credits, and state change counts. Validation uses a dummy
account that returns VALID. It does not check a cryptographic signature.
The baseline is the explicitly selected Rust checkout.

Every fourth transfer normally fails for insufficient funds. Set
`BF_TEST_UNDEPLOYED=1` on the Rust command to send those calls to address
`0x777` with no contract deployed. This tests fee accounting for a nested
call that fails before running target code.

Use Python 3.11+ and a compatible Rust toolchain.
The helper generates an isolated project under `build/`, copies the selected
checkout's lockfile and applies the fork’s Cargo config
when building Perseverance. The pinned public baseline is `starkware-libs/sequencer` at
`38ff83bf3baa20e5e9a3e4060efd0015d11c91c4` (Blockifier v0.21.0-rc.1).

```sh
RUSTFLAGS="-Ctarget-cpu=native" CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16 \
    python3 oracle/build.py "$SEQUENCER"
build/oracle-sequencer/target/release/compare "$ACCOUNT" "$TOKEN" 128 7
```

For the fork, point the helper at a local Perseverance checkout with
`--perseverance`. This requires private access. The helper rejects an
unpatched registry VM. Report this as a comparison with the fork's
Blockifier crate only after checking that build's actual outputs. The
standalone driver uses a map-backed state reader and the default block
context, without additional node-side optimisations or parallel execution.

```sh
RUSTFLAGS="-Ctarget-cpu=native" CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16 \
    python3 oracle/build.py --perseverance "$PERSEVERANCE"
build/oracle-perseverance/target/release/compare "$ACCOUNT" "$TOKEN" 128 7
```

## Signed execution

The optional `--signed` path takes the signed account CASM, token CASM and
the test vector header instead of benchmark arguments. It executes a V3
account deployment, a valid payment and a reverting two-call payment.
The account checks each signature in CASM. The second call in the last
transaction exceeds the payer’s balance, so the first call's transfer
must roll back. The paired checker compares receipts and final state.
Append a round count after the header path to time additional batches.
Each batch uses fresh state, computes the deployment address and all
transaction hashes, executes the three transactions, drops their receipts
and emits the same round timing format as the unsigned driver. Signature
generation, parsing and state inspection stay outside the timed loop.

```sh
python3 -B oracle/check_signed.py build/oracle-sequencer/target/release/compare --history
```

With `--history`, the C side constructs a separate replay executor per
version. The signed archive hashes are fixed. Rust builds the matching
`BlockContext` with its own versioned constants. The check compares hashes,
outcomes, fees, gas and DA vectors, event contents and order, nonce and final
balances for three transactions on each of 15 schedules from 0.13.0 through
0.14.5. These 45 executions exercise rate, event, KZG, allocation and panic
rule changes with synthetic transactions. The cross-version test does not
compare historical revert text, node admission or trie roots. The normal
candidate trace and tampering controls still run separately.

## Class hash resources

`bf_casm_resources` estimates VM resources for the bouncer. Supply the
authenticated CASM bytecode, all three entry point groups and the original
segment lengths at class installation. Preserve the distinction between a
single leaf and a segmented node with a single child. The class checker
compares V2 and V1-to-V2 migration costs directly against the public Rust
`RunnableCompiledClass` methods. The checks cover steps, range checks,
Blake opcodes, Poseidon instances and absence of other resources.

```sh
make all
python3 -B oracle/build.py --fees "$SEQUENCER"
python3 -B oracle/class_cost.py \
    build/oracle-sequencer/target/release/fees "$ACCOUNT" "$TOKEN"
```

The two optional paths add the benchmark classes to the bundled signed
fixtures and 195 synthetic layouts. Synthetic bytecode exercises the
2^63 encoding threshold and segment boundaries without running contracts.

## Reproduce the comparisons

Use the same public fixture files for both binaries. Build the dummy
account with the Cairo 2.19.0 release tools. The signed test already
includes both of its compressed classes. Run these commands after building the Rust driver as above.

```sh
ASSETS="$SEQUENCER/crates/blockifier_test_utils/resources"
ACCOUNT="$PWD/build/dummy.casm.json"
TOKEN="$ASSETS/ERC20/ERC20_Cairo1/erc20.casm.json"
ORACLE=build/oracle-sequencer/target/release/compare
make -j4 CFLAGS="-O3 -march=native -DCVM_USE_INT128" all build/bf-oracle.so
starknet-compile --single-file \
    "$ASSETS/feature_contracts/cairo1/account_with_dummy_validate.cairo" build/dummy.sierra.json
starknet-sierra-compile build/dummy.sierra.json "$ACCOUNT"
python3 -B oracle/compare.py "$ORACLE" "$ACCOUNT" "$TOKEN"
python3 -B oracle/compare.py "$ORACLE" "$ACCOUNT" "$TOKEN" --undeployed
python3 -B oracle/compare.py "$ORACLE" --signed
```

Use `--cpu N` for affinity and `--counts 1 32 128 --batches 2 --rounds 5`
to control the unsigned run. Each process prints an untimed trace before
its timed samples. The comparison alternates process order, checks each
trace and reports the ratio of median elapsed times. A missing record,
incorrect receipt or different final state terminates the comparison.
Only the warm-up prints the full trace. Each timed batch also checks its
nonce, balances, and fee conservation. Rejected signatures and altered calldata
are tested separately outside the timed region.

For block preprocessing, admission, finalization and the OS read set,
build the Rust binary with `--full` and use the [candidate harness](full/).
See [fee checks](../fee.md) for the independent resource tests.

## End-to-end signed candidates through the Rust adapter

Build the two C libraries first. Compile the optional bridge against
the **same** Starknet API and Cairo VM dependencies as the selected Rust
executor. The integration binary links the two engines for comparison.
`rust/starknet.rs` needs no Rust Blockifier crate.

```sh
export CFLAGS="-O3 -march=native -DCVM_USE_INT128"
export RUSTFLAGS="-Ctarget-cpu=native" CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
make -j4 all
python3 -B oracle/build.py --bridge --full --fees "$SEQUENCER"
bin=build/oracle-sequencer/target/release
"$bin/bridge" "$ACCOUNT" "$TOKEN"
python3 -B oracle/signed_candidate.py "$bin/bridge" --counts 4 32 128 --rounds 10
```

For a local fork with its own class pricing, build with
`--bridge --full --fees --perseverance "$PERSEVERANCE"`, select the
printed bridge binary, and add `--use-rust-costs`. That option replaces
the static class hash step estimate at class installation. The driver
still checks the C range-check and Blake estimates. Rust source, binary
and class metadata from the private fork are not bundled.

The signed workload uses the bundled real account and token CASM. The
parent funds one deployed account and stores the public key corresponding
to the published test key. Every Invoke has its own nonce and signature.
Every fourth transaction reverts for insufficient funds. The two executors
receive the same prehashed, signed account transactions. C also converts
the field encodings, checks the hash again, and copies the results into
owned Rust structures inside its clock. The Rust baseline retains its
native execution records. Both paths include full preprocessing, account
validation, token and fee calls, admission, finalization and executor
teardown. Setup, key signing, payload creation, class loading, inspection
and destruction of returned results are outside both clocks.

Every measured pair checks all hashes, fee amounts, six gas components,
execution status, ordered events, empty message lists, all eight block
weights, both state diffs and OS reads before accepting a timing. The
first pair is untimed. Subsequent pairs alternate engine order. The test
also rejects a tampered hash and a replayed nonce and confirms the old
result survives those failures. See [the measurements](speed.md) for the
scope and the limits.
