# Mainnet contract frames

These workloads execute complete leaf entry points from the mainnet window in
PR #229.
They use captured CASM, call arguments, storage and recorded results. The
contract classes are loaded locally. No compiled class is vendored here.

| Name | Block | Transaction index | Root / preorder index | Steps | Syscalls |
| --- | ---: | ---: | --- | ---: | ---: |
| strk | 20061000 | 0 | execute / 1 | 371 | 10 |
| eth | 20061000 | 0 | execute / 2 | 371 | 10 |
| fee | 20061000 | 0 | fee transfer / 0 | 371 | 10 |
| ekubo-read | 20061007 | 1 | execute / 19 | 221 | 1 |
| ekubo-swap | 20061007 | 1 | execute / 24 | 7,755 | 21 |

## Reproduce

Run from `cairo-vm-c/` with access to the repository, a release Rust toolchain,
a C89 compiler, a POSIX host and Python 3.11 or later. A checkout of the pinned
commit already containing the archives works in place of the fetch below.
The pinned manifest
has SHA-256 `344560658eda4abce7ab8d19ab0a218a173e218a1e6457f12fc91a9dc59bd29d`.
The Python entry point verifies both compressed archives against its own pins
before reading their contents.

```sh
make all build/meter.so
cargo build --release --locked --manifest-path bench/rust/Cargo.toml
pin=804f25e7be81934143bfda3439a732cf109b9023
git fetch origin "$pin"
mkdir -p build/mainnet
for name in manifest.json execution.json.gz modern.json.gz
do
    git show "$pin:tools/oracle/fixtures/$name" > "build/mainnet/$name"
done
python3 -B bench/contracts/frames.py build/mainnet
python3 -B bench/contracts/replay.py build/mainnet --check-only
python3 -B bench/contracts/replay.py build/mainnet --samples 11 --repeats 100 --json build/replay.json
```

## Frame construction

`frames.py` applies captured state changes in transaction order to the stored
prestate. The fee debit includes the earlier STRK transfer. The swap needs an
active lock. The host runs the parent lock up to its first external call and
checks the callback address, selector and arguments before entering the swap
with that lock's writes. It does not execute the rest of the enclosing route.

The Python host runs the C interpreter one instruction at a time with live
builtin deduction and a small set of typed CASM hints. It checks return data,
events, system and builtin stops, and supplied builtin values. It checks the
transaction's complete reported token storage diff after both transfers and
the fee, and two persistent pool writes after the swap. Transient debt slots
remain open until later invocations. The host rejects unsupported syscalls
and missing captured storage. Only the caller, contract and selector fields
of execution info are populated. Block and transaction pointers refer to
empty segments because these paths never dereference them.

The fixed starting budget is 1,110,000,000. Prices come from the
[0.14.4 constants](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json)
(SHA-256 `667326aa18078a851ba874e8316c9375a23efab5c0a8f7eceb530617ca046038`).
The six builtin costs in memory are for Pedersen, bitwise, EC op, Poseidon,
add mod and mul mod. The additional debit for the four syscalls here is
`max(0, 100 * n_steps + 70 * range_checks - 10000)`. CASM has already
charged the base. Frame-local gas differs from RPC resource totals. The fee
workload executes the token transfer with its recorded amount. Account
validation, fee calculation, consensus state access and full Blockifier
transaction execution are outside this benchmark.

## Raw CPU comparison

`replay.py` constructs a plain input from the ABI plus hint writes, syscall
responses and builtin outputs recorded by the live host. The Rust and C CPUs
independently compute every other cell. This checks raw instruction execution
given the host's choices. It cannot independently certify the host. Each run
compares the live run's entire register history and segmented memory with
cairo-vm 4.0.0, traced C reference and traced C fast. An untraced grouped C
run must reach the same final registers and memory.

Native clocks exclude JSON conversion, Python, hint and builtin execution,
correctness dumps, and teardown. We run one discarded sample, alternate which
engine is measured first across workloads, and report medians. The JSON file
retains the undiscarded per-sample timings in nanoseconds.

| Column | Timed work |
| --- | --- |
| setup | Fresh VM and memory loading, including C program predecode |
| first | First call from host inputs, including Rust lazy decode and cache allocation |
| cold | Per-sample setup plus first call |
| assigned | Average per repeated call in the same VM after resetting registers, retaining decoded instructions and all previously computed memory |

Compare `cold` for one-shot execution. `first` alone omits C's preprocessing.
`assigned` measures a distinct replay task where all input and result cells
already exist. The C VM rejects writes to holes during this phase. Neither
number measures whole transaction throughput.

## Live Rust and C

The live comparison runs each host directly from input memory, with no
hint results, builtin outputs, execution trace or step count supplied.
Both use the same class and sorted storage snapshot. The Rust helper uses
cairo-vm 4.0.0's public Cairo 1 builtin initializer and `step_instruction`,
with a small independent Rust adapter for the supported hints and syscalls.
It is an entry-point benchmark, independent of the full sequencer. The other
host runs equivalent typed hints and syscalls inside C. Each host computes
the complete register trace, segmented data, event keys and data, ordered
writes, output and gas remaining. These must match the untimed Python host
that drives C instruction by instruction. Both native hosts require an empty
return segment and saved-FP segment, zero FP, AP at the end of the stack,
no extension of the program, prices or calldata, a fully consumed syscall
segment, valid builtin stop pointers and remaining gas within budget.

```sh
python3 -B bench/contracts/live.py build/mainnet
python3 -B bench/contracts/live.py build/mainnet --samples 11 --repeats 20 --json build/live.json
```

For each arm the driver takes the median of per-sample averages. The JSON
retains all samples in wall-clock and process-CPU nanoseconds. It warms up
each host and alternates which uncached arm runs first across workloads.
Decoded code is reused. C reuses the VM, resets data, seeds the ABI, and
executes and validates the frame. Its timer includes one Python/ctypes call
per frame. The Rust helper keeps the VM's instruction cache and replaces the
segment manager and builtin runners on each call. Rust's primary timer
begins *after* this replacement and code loading, at ABI seeding, and ends
after frame execution and validation. This gives Rust the benefit of omitting
the reset and load. `Rust_with_load` separately includes both. Both exclude
parsing, one-time program preparation, trace capture and comparing outputs.

The primary C arm shares the read-only Pedersen table. Within one VM
invocation it remembers computed outputs for the first 32 Pedersen
instances, compares both full input felts on reuse and still verifies
every supplied output. A reset invalidates these entries. This avoids
hashing the same pair again during final validation. Rust v4 also tracks
already verified Pedersen addresses during a run.

Two additional arms enable C's 1,024-entry cross-frame Pedersen result
cache, bypassing the per-instance memo above. Cold-cache times
include clearing it before each run. Warm-cache times use identical inputs
repeatedly. First- and second-call hit and miss counts are reported per call.
Warm-cache speedups depend on input repetition.

### Optional Perseverance OpenZeppelin class

The Perseverance artifact inventory
identifies the OpenZeppelin 0.13.0 ERC20Upgradeable Sierra image. Compile
it with StarkWare's `starknet-sierra-compile` 2.19.0. Set `PERSEVERANCE` to
a local checkout containing the pinned commit. The driver checks the
canonical compiled image digest. This optional case runs a different class
with the STRK call's inputs and prestate. It requires matching token writes,
event and result, and is labeled separately from the captured STRK contract.

```sh
rev=4821632856d3e150953f442deb4596399fd63bc1
src=apps/node/devnet/cairo_artifacts/openzeppelin_ERC20Upgradeable.contract_class.json
git -C "$PERSEVERANCE" show "$rev:$src" > build/erc20.json
echo '4891b7fcd84ba0c87a0b2c6600f75cdca3a6a6e215260f9ec32e42c716296fe4  build/erc20.json' | sha256sum -c -
starknet-sierra-compile build/erc20.json build/erc20.casm.json
python3 -B bench/contracts/live.py build/mainnet --openzeppelin build/erc20.casm.json --samples 11 --repeats 20
```

### Entry gas and the STRK panic

Run the transfer boundary sweep from the same working directory with each
`live` binary. Budgets in this driver are the **CASM argument**. The
tests compare panic words and gas, successful returns, writes and events,
step and syscall counts, then retry after a failed transaction.

```sh
python3 -B bench/contracts/gas.py --openzeppelin build/erc20.casm.json --live "$live"
python3 -B bench/contracts/gas.py --mainnet build/mainnet --live "$live"
```

In Perseverance's pinned Blockifier, protocol 0.14.4
configures 100 steps at 100 gas each. The cost loader
multiplies those values. In Sierra-gas mode argument preparation
subtracts 10,000 before the first instruction. With reverts enabled,
insufficient entry gas returns a failed call with the out-of-gas
word and zero gas consumed by that call. At gross 10,000 the CASM argument
is zero. A gross budget of 1 cannot reach the code in this mode.

A raw counter of 1 instead corresponds to **10,001 gross**. STRK panics
with 3,211 remaining, consistent with redeposit of unused entry budget.
Return validation bounds both success and panic by the gross
input. The Sierra calculation would charge 6,790. These are source-level
comparisons. The local route host supplies raw gas directly and allows
up to 10,000 above it on either branch. The pinned 2.22.0 minimal
contract returns 8,630 more than its raw input on success after 14 steps.
The benchmark omits the full admission and fee policy.

There is another distinction for the captured call. In
`execution.json.gz`, block 20,061,000 transaction 0 uses an Argent parent
at Sierra 1.2.0 and STRK at 1.7.0. Class selection uses the
1.7.0 threshold, but CairoSteps propagates to children.
The wrapper substitutes a high VM budget in that mode. The
low-gas STRK probe therefore tests the class in isolation.

### Invoke v3 envelope and fee checks

```sh
make all
python3 -B bench/contracts/envelope.py build/mainnet
```

Across blocks 20,061,000 through 20,061,099, this check recomputes all 374
Invoke v3 identifiers from RPC transaction fields with the VM's Poseidon
permutation. It uses the pinned
[transaction hash](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_api/src/transaction_hash.rs#L370-L405)
and [resource packing](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_api/src/transaction_hash.rs#L188-L226).
The fixtures use L1 nonce and fee data availability, three resource bounds,
empty deployment and paymaster data and no proof facts. The script rejects
other profiles.

The script checks the gas vector against both trace and receipt. It multiplies
each quantity by the block's resource price in FRI, adding the transaction
tip to the L2 price as specified by
[`GasVector::cost`](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_api/src/execution_resources.rs#L156-L191).
The resulting fee must agree with the receipt, STRK transfer arguments,
transfer event and final receipt event. This covers 279 successful and 95
reverted invokes, including 188 tipped transactions. Ten mutation checks
exercise the hash, resource and payment comparisons. This pass consumes
archived gas quantities. It performs no account execution or signature
validation.

### Signed account and transfers

The first transaction in mainnet block 20,061,000 also runs through its
actual Argent account. From the pinned archives above, run

```sh
make all build/routes.so
python3 -B bench/contracts/captured.py build/mainnet
cargo build --release --locked --manifest-path bench/rust/Cargo.toml --bin live
python3 -B bench/contracts/captured.py build/mainnet \
    --live "${CARGO_TARGET_DIR:-bench/rust/target}/release/live" \
    --samples 11 --json build/signed.json
```

The Python and native hosts run the same C VM. The Python host checks the call tree,
calldata, return values, events and final storage against the RPC trace.
The C host must match the Python host's call count, steps, syscalls, per-call
results and remaining gas, ordered writes, events and final changed keys.

| Stage | Steps | Frames | Events |
| --- | ---: | ---: | ---: |
| Argent `__validate__` | 1,478 | 1 | 0 |
| Argent `__execute__` including STRK and ETH transfers | 2,566 | 3 | 3 |
| STRK fee transfer | 371 | 1 | 1 |

The account validates the captured signature against the recomputed transaction
hash and returns `VALID`. The Python driver checks the sender nonce before
execution, advances it after validation and compares it with the recorded
state diff. The account class is on the [0.14.4 v1-bound list](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json).
The driver checks the class hash and tip limit, then applies the
[entry-point version rule](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/blockifier/src/execution/syscalls/syscall_base.rs#L234-L262)
to the account only. The account sees version 1, while the transfers see
version 3. The negative cases check the panic words and instruction counts
for a missing signature, a mismatched transaction hash and an unadjusted
account version.

The optional `--live` comparison runs all three stages and negative cases
on the pinned Rust VM. It supplies classes, inputs, the storage snapshot,
transaction metadata and the same public point witnesses. The Rust host
executes its own hints and syscalls. Its successful runs must match every
register row and every data segment, including holes, in all five frames.
All per-call results, gas, writes, events, call counts and negative case
outputs must also match.

The driver uses the recomputed fee for the transfer. It verifies the
payer's STRK debit and the sequencer's credit of 32,770,605,229,107,008 FRI
and the complete ordered list of receipt events. It runs each stage with a
fixed gas budget, the required prefix of transaction info and a public
test point from `CairoVM/Builtins/EcOp.lean` for the `RandomEcPoint` witnesses.
The VM checks that each witness lies on the curve. Deriving protocol gas
quantities from execution, enforcing all validation restrictions and
generalizing nonce handling and rollback across stages are outside this
fixture.

Each timing sample executes the successful validation, account execution
and fee transfer in sequence. Both arms start from the same restored
snapshot. The timing excludes restoration, parsing, negative cases, data
comparison, trace capture, transaction hashing, fee pricing and the Python
nonce check. After timing each sample both arms check final storage and
the fee-transfer receipt. C crosses ctypes once per stage. As for the
batches below, `Rust` excludes installation and
`Rust_with_load` includes it. JSON records wall and process CPU nanoseconds.
Use the default C `-O3` and Cargo release builds for both, or rebuild both
with matching host tuning (`CFLAGS="-O3 -march=native"` and
`RUSTFLAGS="-C target-cpu=native"`). The locked release profile uses fat
LTO and a single codegen unit. This fixture measures a signed subset of
contract execution and cannot establish end-to-end transaction throughput.

## Transfers to fresh addresses

Use `transfers.py` to test a serial ERC20 workload without repeating wallet
addresses across samples. It accepts either compiled OpenZeppelin CASM
or the STRK class in the pinned archives. All wallet balances, addresses
and amounts are synthetic. The script never submits a transaction.

```sh
make all build/routes.so
cargo build --release --locked --manifest-path bench/rust/Cargo.toml --bin live
python3 -B bench/contracts/transfers.py --openzeppelin build/erc20.casm.json \
    --payments 64 --samples 7 --cache-entries 1024 --json build/unique.json
python3 -B bench/contracts/transfers.py --mainnet build/mainnet --mode chain \
    --payments 64 --samples 7 --cache-entries 1024 --json build/chain.json
```

The default `unique` mode generates a different sender and recipient for
each payment. In `chain` mode the previous recipient makes the next
payment. Its initial balance is below the amount it has to send, so the
next payment depends on the preceding credit. Each sample starts a new
ledger with fresh wallets and a new synthetic token address. Pass
`--seed N` to change the deterministic stream of public inputs.

Both hosts first execute one untimed transfer between two unrelated
wallets. They restore the ledger and start timing before the first call
on the measured addresses. C and Rust alternate going first across samples.
One sample covers all payments in order, each as a separate top-level
call with its own storage commit. Code preparation, snapshot construction
and restoration, process startup and output comparison are excluded.
C crosses ctypes once per call. Rust reports both the execution time with
VM installation deducted and the full time including installation.

After timing, C checks all balances against a Python integer ledger. The
two hosts independently replay the same calls from the initial snapshot,
compare their measured final storage and last receipt to the replay and
compare all replay receipts with one another. When using the optional cache,
C also checks that the timed and replayed hit and miss counts match.
Each transfer must have the expected account
debit, recipient credit, four storage writes, a successful return and the
correct `Transfer` event. Checks include the ordering of writes, steps,
syscalls, gas and all return words.

The main C arm shares no mutable result cache across calls. Within one
frame, the first 32 Pedersen rows may reuse earlier results when both
inputs match. If only the left input repeats, the VM can reuse its curve
point and adjust for changes in the right input's high digit. Resetting
the VM invalidates these entries.

Supplying `--cache-entries` adds a C run and includes a cache clear at the
start of every timed batch. Its hit counts include intra-call use of the
same storage key and final validation. They do not imply a repeated
wallet across samples. JSON records raw wall and process CPU nanoseconds
per batch, step counts and a digest of each batch's calls. This workload
measures direct token calls, excluding account checks and transaction fees.

Use `--public-selector` to add a separate `C_public_selector` run. Its
read-only Pedersen table includes the public `ERC20_balances` selector
used to derive storage keys. Construction takes no wallet addresses.
The driver builds this table before generating the batches, times setup
for each table separately in `table_setup`, and checks the same receipts
and balances. The per-payment timings exclude both table builds.

## Two-hop swap batches

`trades.py` uses the application calls from Perseverance's optional Ekubo
acceptance test.
It creates a local snapshot with 32 traders, 24 ERC20 tokens, 16 pools and
eight two-hop paths. Each trader pays one token to the router, swaps, and
clears the output and input tokens. The two measured workloads spread these
32 trades across eight paths or concentrate them on one path. State carries
forward between transactions. The same starting snapshot is restored before
each full batch.

### Local classes

Use the optional OpenZeppelin compile step above and an authorized local
checkout of [Ekubo v5.1.0](https://github.com/EkuboProtocol/starknet-contracts/tree/66dc73abadf6cb0bc2f4a728c004ff7558ab6fcb).
The tag, release compiler and class names follow the testnet
pin.
No Ekubo source or class is redistributed. The driver checks every input
class against a SHA-256 digest of canonical compiled JSON. The following
commands build the unmodified contract sources with Scarb 2.19.0, excluding
test-only dependencies and scripts from the temporary manifest. From
`cairo-vm-c/`, with `EKUBO` pointing to the local repository, run

```sh
make all build/routes.so
cargo build --release --locked --manifest-path bench/rust/Cargo.toml --bin live
src=$(mktemp -d)
pin=66dc73abadf6cb0bc2f4a728c004ff7558ab6fcb
git -C "$EKUBO" archive "$pin" src LICENSE Scarb.toml | tar -x -C "$src"
sed '/^\[dev-dependencies\]/,$d' "$src/Scarb.toml" > "$src/production.toml"
mv "$src/production.toml" "$src/Scarb.toml"
export SCARB_TARGET_DIR="$src/target"
scarb --offline --manifest-path "$src/Scarb.toml" --release build
python3 -B bench/contracts/trades.py "$src/target/release" build/erc20.casm.json \
    --samples 7 --json build/trades.json
```

Use `--c-only` to run the Python and C hosts without Rust, or `--routes 8`
to select the spread-out workload alone. Omitting `--samples` runs just the
correctness pass. `--traders N` selects one to 128 distinct traders, default
32. With `--alternate`, each path changes direction on every visit. For
example, `--routes 1 --traders 64 --alternate` exercises alternating buys
and sells against the same two pools. Trader addresses and call order are
deterministic.

### Optional OpenZeppelin account execution

By default the driver dispatches the four application calls directly.
For an additional workload, compile Perseverance's OpenZeppelin
`AccountUpgradeable` class using the same compiler as the token.

```sh
rev=4821632856d3e150953f442deb4596399fd63bc1
account=apps/node/devnet/cairo_artifacts/openzeppelin_AccountUpgradeable.contract_class.json
git -C "$PERSEVERANCE" show "$rev:$account" > build/account.json
echo '3c3e0d8d4346d67d1b0529336ee499b7c61b7aada1d320fab1b6287cadfeb596  build/account.json' | sha256sum -c -
starknet-sierra-compile build/account.json build/account.casm.json
python3 -B bench/contracts/trades.py "$src/target/release" build/erc20.casm.json \
    --account build/account.casm.json
```

This executes each account constructor during setup and wraps each trade
in one `__execute__` call with four encoded subcalls. The Python and C hosts
check that the account rejects a nonzero caller. Both native engines match
all per-call results, events and writes for the successful batches. In this
mode the eight-route and one-route workloads each exercise 640 frames, with
791,264 and 801,335 steps respectively. Synthetic transaction metadata
provides version 3 and the trader as sender. The signature is empty and
the hash, chain ID and nonce are zero. This option covers account execution
only. The signed validation test above is separate.

### Scope and checks

The untimed Python setup uses C for instruction execution, typed hints and
builtins. It executes the Core, Positions and Router constructors and the
nested NFT deployment at fixed synthetic addresses. It assigns local token
balances directly, initializes the pools, transfers liquidity to Positions
and calls `mint_and_deposit_and_clear_both`. Both batch engines receive this
same state, raw class images and top-level calls. No intermediate call,
branch, event, balance change, hint or instruction count is supplied.

The Python host checks each trader's input debit and output credit, two
`Swapped` events per successful trade, and falling outputs over repeated
sales into a pool. The native C host in `routes.c` handles nested calls with a
bounded stack of VMs, a shared mutable storage table, an undo log and ordered
events. The C host additionally rejects a missing entry point after a valid transfer.
The Python and native C hosts run opposite directions, then an
eight-transaction mixed batch with a bad second hop. All writes and events
of that failed transaction must disappear. Rust participates in the two
successful batch workloads. On these paths both native hosts must match the
Python host's step, call and syscall counts, ordered writes and complete event
payloads for every transaction. On each return, the caller, contract address,
selector, remaining gas, step count and return words must also agree. The
standalone `build/test-routes` exercises the C journal with synthetic Cairo
instructions and requires no external class.

This models the application layer only. It uses synthetic addresses, no
signatures, no account validation, no nonce handling, no transaction fees,
and no database or scheduler. Calls get a generous gas budget with no
additional charge at nested call boundaries. The host supports the syscalls
taken here and propagates a nested failure to the whole transaction. It does
not support general catching of child reverts. These timings cannot establish
Blockifier throughput.

### Failure after a completed swap

```sh
python3 -B bench/contracts/rollback.py "$EKUBO" "$ERC20" --live "$live"
```

This standalone check commits one swap, executes a second swap and then
tries to spend the second trader's entire pre-swap balance **within the
second transaction**. The transfer can fail for insufficient balance only
if it sees the preceding debit. C and the Rust peer must agree with Python
on the panic, remaining gas, steps, frame and syscall counts. The failed
transaction must expose no writes, events or successful inner returns. C
checks every touched slot against the committed prefix. Both native hosts
then retry the second swap without rewinding and compare all effects. The
test runs in both directions. These are direct calls with transaction-wide
rollback, excluding signature checks and caught child failures.

### Reading the timing output

By default, times cover 32 sequential trades. The JSON contains individual samples
in nanoseconds. Snapshot restoration, class parsing, deployments, setup and
cross-checking are outside the clock. Each C call crosses Python/ctypes once
per transaction. The primary comparison reuses no C results across frames. For the
additional arms, `C_fresh` clears the shared 1,024-entry Pedersen result cache
at the start of each batch inside the timer, while `C_repeat` replays the
same batch without clearing it. Interleaving uses a separate cache for
the repeat arm. In grouped runs every repeat sample precedes the first
fresh-arm clear. All arms commit storage after each trade. The Rust
backend reuses the instruction cache, restores the memory
manager and reinstalls program words at each entry. `Rust` subtracts this
installation time from the full batch, while `Rust_with_load` includes it.

Use `--cache-entries N` to change the capacity of each pair cache.
`--component-cache 512` adds a separate `C_components_fresh` run, with
512 slots for left inputs and 512 for right inputs. Both capacities should
be powers of two. On a pair miss, this arm can reuse either input's point
from the current batch. Both fresh runs clear their caches inside the
timer and alternate which runs first. The JSON gives left and right hit
counts in `first_batch_component_hits`. Those counts exclude pair hits.

### Paired route measurements

For timing on a shared host, pin the Python process to a single available CPU.
Its Rust child inherits that affinity. Set the artifact directories as above.

```sh
taskset -c "$CPU" python3 -B bench/contracts/trades.py "$EKUBO" "$ERC20" \
  --routes 8 1 --component-cache 512 --interleave --samples 15 --json build/swaps.json
```

The optional `--interleave` mode keeps both implementations alive and rotates
their order after every sample. With component caching there are five arms,
so 15 samples balance every first position. Pipe synchronization and snapshot
restoration are outside the timers. In both grouped and interleaved runs,
each timed batch is followed by a comparison to the untimed execution.
C checks all touched storage keys and Rust checks its full storage map.
Both check the last transaction receipt. Fresh C arms also check the
pair and component hit counts against the first batch. The untimed runs
compare all ordered events, writes, inner results and gas across the two hosts.

The printed paired speedup is the median of the per-sample Rust/C wall-time
ratios. It can differ from dividing the two median times. The primary Rust
column excludes frame loads. The separate inclusive column charges those
loads. Keep the fresh, within-batch and identical-input cache conditions
visible in any results. Each timed batch processes transactions serially.

### Optional native Rust profile-guided build

Use a fresh profile directory and the LLVM tools matching the Rust compiler
(`rustup component add llvm-tools-preview` on rustup). The same release
manifest and the same Rust v4 peer are used for both builds. An alternating
nine-trader workload without an account wrapper collects the profile.
Discard timings from this instrumented run. The subsequent 32-trader
workload has a different length and directions but shares contract classes
and some inputs with the training run.

```sh
(
set -eu
host=$(rustc -vV | sed -n 's/^host: //p')
profdata="$(rustc --print sysroot)/lib/rustlib/$host/bin/llvm-profdata"
work=$(mktemp -d)
mkdir "$work/raw"
export CARGO_TARGET_DIR="$work/target"
export RUSTFLAGS="-Ctarget-cpu=native -Cprofile-generate=$work/raw"
cargo build --locked --release --manifest-path bench/rust/Cargo.toml --target "$host" --bin live
peer="$CARGO_TARGET_DIR/$host/release/live"
python3 -B bench/contracts/trades.py "$EKUBO" "$ERC20" --live "$peer" \
  --routes 8 --traders 9 --alternate --component-cache 512 --samples 1
"$profdata" merge -o "$work/training.profdata" "$work"/raw/*.profraw
export RUSTFLAGS="-Ctarget-cpu=native -Cprofile-use=$work/training.profdata"
cargo build --locked --release --manifest-path bench/rust/Cargo.toml --target "$host" --bin live
taskset -c "$CPU" python3 -B bench/contracts/trades.py "$EKUBO" "$ERC20" --live "$peer" \
  --routes 8 --traders 32 --component-cache 512 --interleave --samples 15 --json build/swaps-pgo.json
)
```

Report native and profile-guided measurements separately. Record compiler
versions, CPU affinity and C compiler flags alongside the JSON. The
measurement starts a new Rust process with empty VM caches.

## Audit the actual workloads with Lean

Use the artifact paths above. The observer is compiled only into a separate
host. It does not alter any timed executable. Build the root project's Lean
dependencies first. Each output directory must be new.

```sh
make -j4 all build/meter.so build/capture-routes.so
cargo build --release --locked --manifest-path bench/rust/Cargo.toml
peer=${CARGO_TARGET_DIR:-bench/rust/target}/release/live
python3 -B bench/contracts/witness.py "$EKUBO" "$ERC20" --output build/swaps
python3 -B bench/contracts/witness.py "$EKUBO" "$ERC20" --account "$ACCOUNT" --output build/accounts
python3 -B bench/contracts/witness.py --signed "$FIXTURES" --live "$peer" --output build/signed
for run in build/swaps build/accounts build/signed; do
  python3 -B tests/lean_assigned.py --inputs "$run/requests.jsonl" --save "$run/replay" || exit 1
  cmp "$run/traced.jsonl" "$run/replay/answers.jsonl" || exit 1
  python3 -B bench/assigned_cpu.py "$run/requests.jsonl" --samples 1 > "$run/rust.json" || exit 1
done
```

For a quick swap check, add `--traders 1`. With the default 32 traders
and eight routes the driver checks all 608 frames, or 640 with account
execution. Setup and deployment are outside that count.

1. A Python syscall host drives the traced C interpreter. It records the
   code, memory assignment, initial and final registers and every transition.
2. Two native hosts independently execute the same calls on evolving
   storage. One has no shared result cache. The other starts with empty
   pair and component caches. Both still use the untraced class engine.
   At each successful return the observer must match the code identity,
   callee, selector, entry PC, step count, data segments, program trailer
   and terminal registers from step 1. Both hosts check full receipts and
   storage writes. The signed workload additionally compares live Rust
   frame histories with `--live`.
3. Assigned replay must produce byte-identical register responses from
   the reference and fast C engines. Lean checks the rows through the
   first stop under [the assigned CPU semantics](../../tools/lean_assigned.md).
   The last command also compares each loaded frame with Rust v4. One
   sample is enough for this correctness check.

The JSONL uses synthetic code identifiers derived from SHA-256 of the
little-endian words. These are local labels. Swap transaction IDs are
synthetic as well. Lean sees the final memory assignment. It checks CPU
transitions, not the origin of host writes, the absence of future reads,
the hash of the transaction, the syscall implementation or Starknet rules.
These are local experiments, separate from the pinned historical archive.

## Live mainnet and signed swaps

For executions that reconstruct calls directly from the signed transaction
envelopes, see [the live window](../perseverance/results/window.md). It
recomputes all three fee inputs before payment. Its clocks are narrower
than the full route timers. [Signed Ekubo swaps](signed_swaps.md) use
the same native clocks with synthetic test owners. [Serial blocks](../perseverance/results/blocks/README.md)
measure the separate route host with independently checked effects.

## Serial block scaling

The [block report](../results/blocks/README.md) compares this VM with the
preceding C implementation and cairo-vm 4.0.0. The [driver](blocks.py)
executes all transactions in order. Each successful transaction commits
before the next begins. Failure rolls back that transaction, preserves the
committed prefix and skips the suffix.

### Reproduce the live comparison

Run from `cairo-vm-c/` on Linux with Python 3.11+, GNU Make and a GNU linker.
Prepare the [OpenZeppelin token](#optional-perseverance-openzeppelin-class),
[Ekubo classes](#local-classes) and [account](#optional-openzeppelin-account-execution).
Here `src` is the Ekubo build directory from the local classes instructions.
Choose one allowed logical core for `CPU`.

```sh
export EKUBO="$src/target/release" ERC20="$PWD/build/erc20.casm.json"
export ACCOUNT="$PWD/build/account.casm.json"
export CPU=8
flags='-O3 -flto=2 -fno-semantic-interposition'
prior=733e3a14c1bdbbc95a561642b0c3405bf9358751
old=$(mktemp -d)
out=$(mktemp -d)
git -C .. archive "$prior:cairo-vm-c" | tar -xf - -C "$old"
sed 's/ src\/engine\.c//g' Makefile > "$old/Makefile"
cp bench/contracts/block.c bench/contracts/block.h "$old/bench/contracts/"
make -C "$old" CFLAGS="$flags" all build/block.so
make CFLAGS="$flags" all build/block.so build/meter.so
cargo build --locked --release --manifest-path bench/rust/Cargo.toml --bin live --bin assigned

run_blocks() {
    python3 -B bench/contracts/blocks.py "$EKUBO" "$ERC20" "$ACCOUNT" \
        --cpu "$CPU" --previous "$old" "$@"
}
run_blocks --samples 9 --json "$out/scaling.json"
run_blocks --samples 10 --unshared --sizes 32 --kinds payments mixed swaps double \
    --json "$out/unshared.json"
taskset -c "$CPU" python3 -B bench/contracts/trades.py "$EKUBO" "$ERC20" \
    --component-cache 512 --traders 32 --routes 8 --samples 10 --interleave --json "$out/legacy.json"
run_blocks --samples 9 --kinds double account hot swaps mixed payments --json "$out/confirm.json"
```

The old build receives the same C loop and Makefile. The worker imports
that checkout's VM, classes, ABI adapters and libraries. The controller
requires matching compilers and flags, CPU affinity, driver binary, class
pins, starting ledger, calls, complete receipts and final touched slots.
It rejects a missing baseline or a stale Rust peer. Omit `--previous` for
a local C versus Rust run. For a quick development check use
`--sizes 8 --kinds mixed double --samples 3`. Use new output filenames.

### Compare Perseverance with controlled Pedersen reuse

Build the [fork peer](../perseverance/README.md#reproduce) in a separate
target directory. Set `FORK` to its release `live` binary and `LOCK` to
the patched Cargo.lock. Keep the stock build separate. Use the class
variables and flags above and an empty output directory.

```sh
for profile in matched off full
do
    python3 -B bench/contracts/blocks.py "$EKUBO" "$ERC20" "$ACCOUNT" \
        --cpu "$CPU" --peer perseverance --live "$FORK" --rust-lock "$LOCK" \
        --cache "$profile" --samples 6 --json "$out/$profile.json"
done
```

| Profile | C pair entries | C component entries per side | Perseverance pair entries |
| --- | ---: | ---: | ---: |
| matched | 512 | 0 | 512 |
| off | 0 | 0 | 0 |
| full | 1,024 | 512 | 512 |

Matched compares equal pair capacity under the same 64 KiB ceiling.
On the LP64 build C uses 53,248 backing bytes and the fork uses 57,344.
This excludes owner objects, per-frame memoization, allocator overhead
and read-only curve tables. C reuses the table allocation and advances
its generation inside the timer. Rust allocates a fresh handle inside
the timer, replacing the previous block's handle. The driver validates
the selected binary's runner, table capacity and stable per-block counters
outside the clock. It rejects a missing snapshot or inactive reuse in
cached fork runs. Hit counts include different validation work across
implementations and should only be compared within an engine.

The `--cache off` profile disables cross-frame reuse for both engines and
reports `C_plain`. Other profiles report `C_fresh` and may additionally
measure `C_plain` with `--unshared`. The default `--peer stock --cache full`
retains the historical workload and the registry peer's step loop. The
fork uses `run_until_pc` and shared program data. Run both with their
own binary paths. Version 2 JSON records the observed peer, actual Rust
table bytes and counts, along with per-engine binary digests. For the fork
the lock digest is null if no patched lockfile was supplied. The stock
class hashes and receipt checks still apply. Table setup for the immutable
precomputed points, class preparation, snapshot restore and cross-checks
remain outside the timers.

### Replay and independent checks

Reconstruct the two archived JSONL streams with the [archive instructions](../../tools/lean_assigned.md).
Here `work` is the directory containing those streams. The per-block
mode retains only timings, block numbers and aggregate work counts.

```sh
for kind in visible discarded
do
    taskset -c "$CPU" python3 -B bench/assigned_cpu.py "$work/$kind.jsonl" \
        --by-block --samples 5 > "$out/$kind.json"
done
make CFLAGS="$flags" build/heap-block.so build/capture-routes.so
CVM_COUNT_HEAP=1 python3 -B tests/blocks.py "$EKUBO" "$ERC20" "$ACCOUNT" --count 128
for item in 'payments 128' 'mixed 8' 'swaps 32' 'double 8'
do
    set -- $item
    dir="$out/proof-$1"
    python3 -B bench/contracts/witness.py "$EKUBO" "$ERC20" --account "$ACCOUNT" \
        --kind "$1" --traders "$2" --output "$dir"
    python3 -B tests/lean_assigned.py --inputs "$dir/requests.jsonl" --save "$dir/replay"
    cmp "$dir/traced.jsonl" "$dir/replay/answers.jsonl"
    python3 -B bench/assigned_cpu.py "$dir/requests.jsonl" --samples 1
done
```

Compare the printed `receipts_sha256` to the matching size and mix in
`scaling.json`. The uninstrumented timing build is separate from the
observer and allocation checks. The latter run also injects a failure
after a successful transfer within the second transaction and checks
every touched key against the committed prefix.

### Count instructions separately

With Valgrind headers installed, run the following after preparing the two builds.
The probe starts after the cache clear and stops after the last transaction.
The returned receipt digest must match the timed workload.

```sh
cp bench/contracts/probe_block.py bench/contracts/blockhost.py bench/contracts/blockwork.py "$old/bench/contracts/"
for dir in "$PWD" "$old"
do
    make -C "$dir" CFLAGS="$flags" build/count-block.so
    for item in 'payments 128' 'double 32'
    do
        set -- $item
        file=$(mktemp)
        (cd "$dir" && valgrind --tool=callgrind --instr-atstart=no \
            --callgrind-out-file="$file" python3 -B bench/contracts/probe_block.py \
            "$EKUBO" "$ERC20" "$ACCOUNT" "$1" "$2")
        callgrind_annotate --auto=no "$file"
    done
done
```

The same probe runs against each checkout. The `Ir` totals include repeated
string operations as counted by Callgrind. They are tool-specific estimates.
