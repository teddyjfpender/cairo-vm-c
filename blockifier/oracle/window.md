# From a pinned parent to a mainnet header

[window.py](window.py) drives 100 consecutive Starknet 0.14.4 blocks
(20,061,000–20,061,099). It requires a trusted CVM-216 oracle checkout
with the original Python state verifier and the execution, modern and
openings archives. Use [the genesis driver](../failure.md#genesis-replay)
for Cairo 0 blocks 0–99 and its [optional continuation through 145](../legacy/README.md#mainnet-continuation-through-block-145).
The [expanded replay](speed.md) covers 146 early and 200 modern heights.
The heights between those ranges remain untested.

## Reducing peak memory during class loading

Add `--stream-classes` to a `window.py`, `paired.py` or `acceptance.py` run
when using binaries built with this version of `window_rust.rs` or `rust/examples/window.rs`. Both
engines install and verify each class before the next one arrives. A
class is still authenticated against the parent, and installation stays
outside both clocks. The ordinary input format remains the default for
old binaries and `--record-input`. With `paired.py`, both binaries must
support the selected format. Both receive identical class records.

For matched native execution records and independently encoded producer
captures use the [full-receipt comparison](full_receipts.md). The default
commands below preserve the compact benchmark.

## Reproducing the modern comparison

From the cairo-vm-c root, set `ORACLE` to the directory containing
`state.py` and `fixtures/`. Set `PERSEVERANCE` to a checkout of the node.
Use the toolchain for that checkout. The build script uses its execution
crates and checks that the local Cairo VM 4.0.0 is selected. It generates
an isolated Cargo manifest in the C tree.

```sh
make -j4 all build/meter.so
make -C blockifier -j4 CVM="${CAIRO_VM_C:-..}" all build/genesis.so
export CARGO_TARGET_DIR="$PWD/blockifier/build/fork-target"
export RUSTFLAGS="-Ctarget-cpu=native"
export CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
python3 -B blockifier/oracle/build.py "$PERSEVERANCE" --perseverance --bridge --fees --full
bin="$CARGO_TARGET_DIR/release"
python3 -B blockifier/oracle/class_cost.py "$bin/fees" --chained-os
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --chained-os --workers 1
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --chained-os --workers 4 --check-migration
taskset -c 3-6 python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --chained-os --workers 4 --rust-workers 4 --audit-reads
python3 -B blockifier/oracle/signed_candidate.py "$bin/bridge" \
    --chained-os --counts 128 --rounds 7
```

Use a separate target directory and `build.py --public` for the published
0.21.0-rc.1 release. Omit `--chained-os` throughout for that profile.
To verify C outputs directly without invoking Rust Blockifier during
execution, build the example below. The fees executable still independently
hashes class bytes before replay.

```sh
cargo build --release --locked --manifest-path blockifier/rust/Cargo.toml --example window
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/examples/window" \
    --workers 4 --chained-os
python3 -B blockifier/legacy/replay.py "$ORACLE/fixtures/genesis.json.gz"
```

## Optional continuation through 20,061,150

Use the same release binaries and pinned archive as above. The first
command contacts the mainnet RPC over HTTPS. It can resume a partial
download. Verification is offline.

```sh
extra=blockifier/build/mainnet-continuation
python3 -B blockifier/oracle/continuation.py "$extra"
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --stream-classes --chained-os --workers 1 --check-migration --continuation "$extra"
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --stream-classes --chained-os --workers 4 --rust-workers 4 --audit-reads \
    --continuation "$extra"
```

The extension keeps the same parent at 20,060,999. The two engines apply
every block in order, including the 100 in the original archive. A separate
discovery pass logged the additional keys read by the serial Rust executor.
[The key list](continuation-keys.json) contains only addresses and storage
keys. The driver uses `starknet_getStorageProof` for 381 additional slots,
51 delayed block-hash slots and 9 sibling paths needed to compress the
trie after deletions. It hashes the nodes, verifies contract leaves and
reads through the same sparse trees as the original archive. An unopened
nonempty path fails. Only the trie updater uses the extra sibling paths.
Expected state updates are never applied to the executor.

The six additional compiled images come from `starknet_getCompiledCasm`.
Sierra versions were taken from the first three `starknet_getClass`
program words. The RPC sometimes serves different compiler versions and
hint bodies for the same class. The driver pins each version and a digest
of the complete CASM, including hints. It also recomputes and checks each
V2 compiled hash against the parent class trie. A missing pinned version
fails capture. No code is fetched while replay runs.

On 27 December 2026, the one- and four-worker comparisons against Perseverance
with VM `5b2aa72` verified 151 consecutive state roots, commitments and block
hashes. The extra window added 112 successes, 9 paid reverts and 411 events.
The combined window had 495 transactions, 1,936 events and 81 classes.
Its final root was
`0x27b7ec01ee1b37fb3342e05a2883d781ebf044c761a9295fbdf4cc9f74e51a9`.

## Mixed block at 20,061,151

The [mixed driver](mixed.md) takes the next step from the root above.
It loads both Cairo 0 classes and seven CASM images. Both worker counts
matched all 14 events from the two Invoke V3 transactions. Its output
root equals the parent for the next 48 heights. Each driver starts
independently. The performance test still scores the original 100 blocks.

## Separate window from 20,061,152 through 20,061,199

This run starts at the pinned parent after the mixed block. It reopens
the parent state from proofs. Use a separate directory.

```sh
more=blockifier/build/mainnet-followup
python3 -B blockifier/oracle/followup.py "$more"
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --stream-classes --chained-os --workers 1 --check-migration --followup "$more"
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --stream-classes --chained-os --workers 4 --rust-workers 4 --audit-reads \
    --followup "$more"
```

[The driver](followup.py) pins the new parent root, the ten hashes needed
for delayed system writes and the final block hash. It starts with empty
proof maps. Every contract, nonce, storage value and alias comes from
fresh openings at 20,061,151. It reuses only selected compiled images
from the original archive, hashes each image again and checks its
inclusion in the new class trie. The [read list](followup-keys.json)
contains class hashes, contract addresses and slot keys. The paired
run supplies transactions and header context to both engines, compares
their results and checks each block against the captured RPC data.

On 27 December 2026, the one- and four-worker runs against Perseverance
with VM `5b2aa72` verified all 48 roots, commitments and block hashes. The
openings covered 53 classes, 2,639 storage slots, 48 delayed block-hash
slots and 43 additional paths for deletions. Both runs matched 112
successes, 15 paid reverts and 612 events. The final root was
`0x5593d5f50c505fdc1d20808a4c5184facf60ea76b7aaa52d934a098a8f7ff7c`.
These 127 transactions are also outside the performance acceptance test.

## One parent for 200 blocks

Use the three capture directories above. The [connected driver](connected.py)
needs 71 additional RPC proofs to open the later storage keys, deletion
paths and two legacy classes at **20,060,999**. Run the first command
online. The remaining commands work offline.

```sh
proofs=blockifier/build/mainnet-connected
python3 -B blockifier/oracle/connected.py "$proofs"
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --stream-classes --chained-os --workers 1 --check-migration \
    --connected "$extra" "$mixed" "$more" "$proofs"
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
    --pair --stream-classes --chained-os --workers 4 --rust-workers 4 --audit-reads \
    --connected "$extra" "$mixed" "$more" "$proofs"
```

The original parent authenticates the proxy and delegate before the first
block. The two engines keep their sessions through the mixed block. Each
transition uses the previous computed diff, including at 20,061,151 and
20,061,152. The independent runs above provide checks on the same boundary
roots. The connected driver rejects requests for SNOS capture. The
standalone C example also accepts the authenticated mixed classes. Use
the same arguments with the example binary, dropping `--pair`,
`--check-migration`, `--rust-workers` and `--audit-reads`. Two standalone
builds can be compared with `paired.py` using the same four directories.

```sh
python3 -B blockifier/oracle/paired.py "$ORACLE" "$bin/fees" "$BEFORE" "$AFTER" \
    --workers 4 --pairs 7 --stream-classes --chained-os --interleave \
    --connected "$extra" "$mixed" "$more" "$proofs"
```

On 27 December 2026, one and four workers against Perseverance matched
200 state roots and block hashes, 505 successes, 119 paid reverts and 2,562
events for 83 classes. This replay is separate from the [fixed 100-block
performance comparison](speed.md).

## Comparing both Rust implementations

Build each profile in its own target directory and keep each set of
executables together. Set `PUBLIC` and `FORK` to their release directories.
On Linux, select at least four available CPUs and run the following from
the repository root.

```sh
taskset -c 3-6 python3 -B blockifier/oracle/acceptance.py \
    "$ORACLE" "$PUBLIC" "$FORK" --trials 3 --target 10 > acceptance.json
```

[The benchmark](acceptance.py) starts a new process for every authenticated
window. It alternates the order of the two builds and uses one CPU for both
serial executors or the same four CPUs for both parallel executors. Each
serial traversal checks migration, each parallel traversal audits the reads.
The separate 128-payment job uses seven rounds. Every summary divides the
Rust median by the C median. The report retains inputs for that calculation,
the per-run read differences, executable digests and the CPU selection.
The runner rejects partial windows, mixed worker counts, capture jobs
and repeated-block timings. A completed report with any ratio at or below
the requested threshold exits with status 1. Failed comparisons abort
without emitting a score. This measures execution through finalization on
in-memory readers. It cannot certify a rate for persistent block production.

## What crosses the boundary

1. The verifier checks pinned archive digests, parent Patricia openings,
   aliases, and the V2 compiled hashes for 75 classes. The executor gets
   the parent, class metadata, history hashes, header inputs and signed
   envelopes. It receives no expected writes, receipts or post-state roots.
2. [window_rust.rs](window_rust.rs) builds one BlockContext and a typed
   snapshot per block. The node [registry](../rust/node.rs) translates
   StateReader lookups and bouncer limits, checks the delayed block height
   and verifies compiled identities and transaction hashes. Each attempt
   runs in a private overlay. Ordered execution must resolve every read.
3. Every timed pair must agree on status, fees, gas, resource usage,
   surviving calls, return data, events, messages and exact revert text.
   Both block summaries must agree on normal and compressed changes,
   weights, both per-class gas maps, migrations and block info. Initial
   OS reads are exact by default. The parallel read audit below has a
   separate rule for extra reads. Only then does the harness advance the
   shared parent once.
4. The verifier compares the exported receipts and changes with the
   archive and advances the Patricia trees using the computed diff.
   [commitments.py](commitments.py) rebuilds transaction, event, receipt
   and state-diff commitments and the block hash. A mismatch aborts replay.
   It implements the profile of these blocks, which contain no outbound
   messages, class declarations, replacements or migrations. It checks
   these restrictions before using the simplified encodings.

The 374 signed V3 Invokes yielded 279 successes, 95 paid reverts and
1,525 events. Each revert reason matched byte for byte. All 100 parent
links, state roots, four commitments and block hashes matched. The final
root was `0x79aa40da8f9137d1225175322016328723d5b3dae2b584b9c107c491f45777c`.

## Checking a parallel Rust baseline

`--rust-workers 4` runs the fork's concurrent `execute_txs` with chunks
of 64 and a shared four-thread pool started once before timing. It includes
the cost of preparing the transactions, dispatching the batch, committing
and finalizing each block. Both executors share one pinned parent. The
harness requires exclusive ownership before applying the verified diff.

Parallel Blockifier can cache parent reads from rolled-back attempts.
At height 20,061,009 one strict run stopped because Rust had two extra
storage keys. In another run at 20,061,052 the read set included another
contract and its compiled class. The exact set depends on the schedule.
These are real differences in the OS input. The audit is separate from
the strict test and does not establish byte-identical OS output.

With `--audit-reads` the harness executes every block a third time in
serial Rust outside both timers. C must exactly match serial Rust's OS
reads. The parallel reads must include each serial key at the same value.
Every additional read must match an opening in the pinned parent. Missing,
changed or unverified reads fail. Declaration maps still have to agree.
`additional_rust_reads` reports nonempty differences by block, with
counts for each round in storage, nonce, class hash and compiled class
hash order. All remaining comparisons use the timed Rust output.

## Separate account and L1 message tests

[bridge.rs](bridge.rs) also builds a two-transaction candidate on an
in-memory test chain. A signed DeployAccount initializes a new sender.
That sender signs a Declare with nonce one. The test supplies synthetic
class identifiers, Sierra lengths and ABI lengths, computes the actual
CASM V2 hashes, checks every receipt and both state diffs, and requires
rejection when the second compiled hash is changed. This covers account
execution, without testing the Sierra compiler or gateway admission.

The mixed test interleaves these accounts with three synthetic messages.
It exposes a single-argument CASM entry as a handler, runs one successful
write, makes the ABI decoder reject an extra word and targets an undeployed
address. With one and four workers it compares the complete revert strings,
calls, charged resources, OS reads, diffs, block weights and gas maps. It
also requires rejection of a tampered message hash and a zero payment.
The L1 provider is outside the test. At class installation the test checks
that a wrong V2 digest or the other fork's pricing profile fails.

## Separate migration test

`--check-migration` copies the first block's snapshot after the real timed
runs. It substitutes the old Poseidon digest of the fee-token class in
that copy. C must refuse this parent until `Registry::bind_v1` verifies
the exact V1 and V2 digests against the installed class. Both engines
then execute the same payload. The comparison requires a single V2-to-V1
migration and equality of the full block summaries, including resource
costs and both diffs. The synthetic output never advances the real parent
and is excluded from the reported times.

## Measurements after worker reuse and VM changes

For the later interface 3 comparison and same-VM controls, see
[the block execution results](speed.md).

[Raw observations and executable digests](results/execution-pairs.json) cover
two independent runs of execution revision `a05b13ac` on a shared Xeon
Platinum 8573C. Each block window used a fresh process and one traversal.
In each run, one CPU was available to both serial executors and four to
both parallel executors. The 128-payment job used one CPU and reports its
median of seven rounds. All times below are milliseconds. The first run
used CPU 5 for serial work, the second used CPU 3. Both used CPUs 3–6 for
parallel execution. Read the ratio within a run. Host load varied substantially.

| Baseline | Workload | C 1 | Rust 1 | Ratio 1 | C 2 | Rust 2 | Ratio 2 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Public Rust | 100 blocks, one worker | 1,583.37 | 18,958.29 | **11.97×** | 522.99 | 7,487.73 | **14.32×** |
| Public Rust | 100 blocks, four workers | 757.83 | 12,445.49 | **16.42×** | 906.92 | 12,068.56 | **13.31×** |
| Public Rust | 128 payments | 54.44 | 1,152.53 | **21.17×** | 39.70 | 710.90 | **17.91×** |
| Perseverance | 100 blocks, one worker | 795.51 | 3,160.17 | **3.97×** | 856.88 | 3,626.17 | **4.23×** |
| Perseverance | 100 blocks, four workers | 639.06 | 2,838.11 | **4.44×** | 839.09 | 4,667.47 | **5.56×** |
| Perseverance | 128 payments | 25.20 | 112.74 | **4.47×** | 45.96 | 183.79 | **4.00×** |

Both paired executables used release optimization, native CPU targeting
and 16 Rust codegen units. Public Blockifier 0.21.0-rc.1 used Cairo VM
3.2.0. The fork used Perseverance's execution crates and vendored Cairo
VM 4.0.0 with chained OS pricing. Both builds included the Rust adapter
and borrowed pinned parent. The public comparison cleared 10×. The fork
comparison missed it, so the combined check returned 1. Neither experiment
timed a full node. Each run matched 100 roots and commitments, including
95 exact revert reasons. The parallel read audit validated the extra
speculative keys in the Rust execution. Earlier runs interrupted by signal
9 produced no measurements. The completed reruns used
`MALLOC_ARENA_MAX=2` for both engines in the same process.

A separate four-worker capture replay against the fork wrote and reopened
100 manifests (7,847,678 bytes). The isolated native retention test replayed
the verified payloads through the fork and compared all 374 transaction
records and pre-finalization reads using the upstream capture code. This
checks the interchange format and producer data. A full node run still
needs the canonical store, live application receipt, recovery and actual
PIE generation. See [node integration](../rust/perseverance.md).

## Earlier timings against serial Rust

Five fresh paired processes per worker count, each traversing the whole
window once. Alternate worker counts between trials. The numbers are
milliseconds of execution summed over the 100 blocks. The speedup divides
the median Rust total by the median C total within the same experiment.

| Trial | Rust, 1 CPU | C, 1 worker | Rust, 4 CPUs available | C, 4 workers |
| --- | ---: | ---: | ---: | ---: |
| 1 | 3007.18 | 1103.96 | 2078.52 | 804.83 |
| 2 | 2841.51 | 1163.12 | 2573.38 | 1027.01 |
| 3 | 3453.43 | 1204.91 | 3125.26 | 1120.68 |
| 4 | 4096.12 | 1256.64 | 4671.62 | 1672.30 |
| 5 | 3441.16 | 1338.55 | 3699.23 | 1393.92 |
| Median | 3441.16 | **1204.91** | 3125.26 | **1120.68** |
| Paired speedup | | **2.86×** | | **2.79×** |

Both executors run in one process. The harness alternates which runs
first, beginning with Rust at even heights. Both compute transaction
hashes, preprocess history, execute, account for resources, admit
transactions and finalize. The C timer includes typed envelope conversion,
callbacks, copying results and construction of BlockExecutionSummary.
It reuses a VM session, with workers allocated lazily inside the timer.
For these measurements the Rust arm uses the fork's serial TransactionExecutor. The four-worker
column does not compare against a parallel Rust scheduler. The shared
Xeon Platinum 8573C host had variable load. CPU affinity was 3 for the
single-worker pair and 3–6 for the four-worker pair. Avoid interpreting
the difference between columns as parallel scaling.

For repeated inputs, `--rounds 5` runs each block five times against its
unchanged parent. Median totals were 732.22 vs 2245.69 ms (3.07×) with
one worker and 571.44 vs 1796.78 ms (3.14×) with four. Repetition can
benefit caches. The separate 128-payment typed benchmark with one sender
and 32 paid reverts measured 66.46 vs 116.83 ms (1.76×) over seven rounds.

The fork comparison used its execution crate sources, Starknet API,
vendored Cairo VM 4.0.0 and Cairo 2.22 dependencies in an isolated build
with matching released Apollo support crates. Rust release builds used
native CPU targeting, C used -O3. The timed regions exclude class
installation, parsing, independent comparison, trie work, OS execution,
persistent I/O, networking and consensus. Re-run with the deployed node
workspace and settings before using these numbers for capacity planning.

## Earlier timings against parallel Rust

Five more fresh paired processes used four workers in **each** executor,
CPU affinity 3–6, and the read audit above. Each process traversed the
same 100 blocks once. Median execution time was **1667.84 ms in C** and
**5505.77 ms in Rust** (3.30×). The third, serial Rust pass for the audit
is outside both clocks. All five runs matched the archived commitments
and roots. C matched serial Rust's OS reads exactly. The last three
columns count blocks with extra reads in parallel Rust, the total number
of those extra entries and C's ordered retries.

| Trial | Rust ms | C ms | Blocks with extra reads | Extra reads | C retries |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 4907.82 | 1466.56 | 13 | 95 | 56 |
| 2 | 4959.85 | 1799.05 | 13 | 81 | 51 |
| 3 | 7169.28 | 1880.82 | 13 | 87 | 53 |
| 4 | 6509.68 | 1667.84 | 12 | 81 | 56 |
| 5 | 5505.77 | 1559.69 | 13 | 95 | 49 |

These runs used a shared host at a different time from the serial trials.
Compare the two executors within each trial. Load varied and the archive
averages just 3.74 transactions per block. The ratio is evidence for this
executor workload, with no inference about scaling, the deployed node's
worker configuration, dense blocks or the cost of OS witness generation.

## Integration limits

Use a pinned reader that distinguishes missing data from a genuine zero
and a registry of authenticated class bytes, hashes and Sierra versions.
The gateway is responsible for verifying declarations before installation.
Use a new registry for changes of OS profile or engine. Keep classes alive
until all workers join. Pass the same history and limits to both backends.
Discard a failed attempt in full and execute from the original parent on
the node's authoritative path. Never splice two candidate prefixes.

The typed adapter targets standard 0.14.4 settings. It checks several
common overrides and requires the host to construct a standard context.
Private application overrides for fee keys, publication sizes, deployment
and authentication are invisible to an external adapter. Do not route
blocks with those overrides here. The host authenticates L1 messages and
their payment and enforces ordering and replay protection.
The adapter exposes the block summary and C receipt model. It does not
replace every TransactionExecutionInfo consumer or install a node-side
backend selector. This comparison does not exercise persistent writes,
the OS proving handoff, live L1 ingestion or every class and protocol upgrade.

## Durable producer captures

The optional capture run exercises the handoff separately from performance.
Use a **new private directory**. On the pinned fork, after building as above:

```sh
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
  --pair --chained-os --workers 4 --rust-workers 4 --audit-reads \
  --capture-dir "$PWD/blockifier/build/capture-check" \
  --record-input "$PWD/blockifier/build/capture-replay.jsonl"
cargo test --release --locked --manifest-path blockifier/build/oracle-perseverance/Cargo.toml \
  --bin window_rust
```

Run Cargo from the fork's config directory with an absolute manifest path
when the VM patch is defined there. For the public oracle omit
`--chained-os` and use `oracle-public`. With serial Rust omit
`--rust-workers 4 --audit-reads`. Require one round. No speedup is scored:
the execution clocks do not cover all capture work.

The optional `--record-input` writes a new file for the
[producer replay check](../rust/perseverance.md#link-and-compatibility-check).
It contains the initial openings, classes, submitted transactions, block
metadata and verified anchors. It contains no execution outputs or
receipts. A failed run may leave a prefix, which the replay test rejects.
Use fresh paths when repeating the run.

* The optional [session visitor](../parallel.h) records the ordered
  pre-block values just before finalization. It excludes stale worker
  attempts. It preserves read-only accesses, accesses from paid reverts,
  and actual execution reads of the alias contract. The normal
  BlockExecutionSummary still includes post-finalization alias reads.
* [The typed adapter](../rust/node.rs) hydrates the class hashes and
  nonces of touched and reserved contracts and compiled hashes of accessed
  classes. It omits declaration markers and the delayed system write made
  before execution. The latter's old value enters Blockifier's cache only
  during finalization. The complete map must equal the two-snapshot
  hydration of the live serial Rust cache. Parallel Rust's extra speculative
  reads never enter a capture. The comparison still audits each one.
* [Retention](../rust/capture.rs) uses the C witness and the **native**
  TransactionExecutionInfo of every transaction in order, including
  syscall state that C receipts cannot yet reconstruct. It refuses excluded
  attempts, partial results and a mismatched witness. The independent
  Python verifier advances the trie from the C diff and sends the archive
  anchor and ordered transaction hashes back only after all commitment,
  header and root checks pass. This acknowledgement is for the offline
  harness only. In a node the full application identity and durable
  receipt belong to the existing canonical application owner.
* The detached writer stages and syncs each PVEXCAP1 manifest, links it
  without overwriting a conflicting capture, syncs the directory, then
  opens it again and compares the decoded native types. The verifier also
  checks framing, SHA-256, schema, both headers and transaction order.
  A post-link error may leave a complete file. An interrupted staging file
  is never a final name. The digest guards against accidental damage.
  Only use a trusted directory on a filesystem supporting hard links and
  directory sync. A missing or rejected capture requires SNOS replay.

A public 0.21.0-rc.1 run with four C workers wrote and re-read 100 manifests
(7,847,678 bytes) for the 374 transactions and reproduced all 100 roots.
The four-worker Rust audit run had 64 extra speculative entries on 14
blocks. All 100 capture read maps agreed with the serial run. The manifest
format is the one consumed by Perseverance's generate-pie service. This
check does not launch that service, produce a PIE, or change node storage.

## Counting the work inside a session

The optional [Linux diagnostic](work.c) wraps calls from the standalone C
candidate driver at link time. Run from `blockifier/` with `CAIRO_VM_C`
set to the absolute VM checkout. Set `ORACLE` and `FORK` as above. Use a
separate target directory so a diagnostic executable cannot be scored by
accident.

```sh
export CARGO_TARGET_DIR="$PWD/build/diagnostic"
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_MMAP"
export RUSTFLAGS="-Ctarget-cpu=native"
mkdir -p build
cc -O3 -std=c11 -pthread -Wall -Wextra -Werror -pedantic-errors \
  -I. -I"$CAIRO_VM_C/include" -c oracle/work.c -o build/work.o
cargo rustc --locked --release --manifest-path rust/Cargo.toml --example window \
  --config "paths=[\"$CAIRO_VM_C/bindings/rust\"]" -- \
  -Clink-arg="$PWD/build/work.o" \
  -Clink-arg=-Wl,--wrap=cvm_worker_call,--wrap=bf_invoke,--wrap=bf_cached_hash,--wrap=bf_hash_candidates,--wrap=bf_session_run_capture
python3 -B oracle/window.py "$ORACLE" "$FORK/fees" \
  "$CARGO_TARGET_DIR/release/examples/window" --stream-classes \
  --chained-os --workers 4 > replay.json 2> work.json
```

The replay still checks every receipt, change and commitment. Use the
diagnostic only when the process succeeds. The final stderr line gives
process CPU nanoseconds spent in the session, including callbacks and
all active workers. The per-phase clocks sum thread CPU time inside
`cvm_worker_call`, including callbacks, rolled-back work and all retries.
The hash timer covers `bf_cached_hash` and `bf_hash_candidates`, including
any work on later candidates before a block fails or a lane stops. The
report counts every call, but only returned and panicked calls have
defined step totals. `without_steps` counts the others. The instrumentation
has overhead and excludes the typed node adapter around the session.
Use the uninstrumented paired executables for all speed ratios.

## Timing the transaction hash scheduler in isolation

The optional [hash probe](hash_probe.c) links into a dedicated Linux
serial window executable. After the real session completes each block,
it hashes the same transaction inputs twice with independent persistent
caches, alternating the order each block. It checks *both* results
against an uncached `bf_tx_hash` for every transaction. The thread CPU
clocks exclude this check and the diagnostic allocations. The compact
receipt and state checks of the ordinary window still apply.

From `blockifier/`, with `CAIRO_VM_C` set to the absolute VM checkout
and `ORACLE` and `FORK` as in the diagnostic above, run

```sh
export CARGO_TARGET_DIR="$PWD/build/hash-diagnostic"
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -DCVM_USE_MMAP"
export RUSTFLAGS="-Ctarget-cpu=native"
make CVM="$CAIRO_VM_C" build/hash-probe.o
cargo rustc --locked --release --manifest-path rust/Cargo.toml --example window \
  --config "paths=[\"$CAIRO_VM_C/bindings/rust\"]" -- \
  -Clink-arg="$PWD/build/hash-probe.o" -Clink-arg=-Wl,--wrap=bf_session_run_capture
python3 -B oracle/window.py "$ORACLE" "$FORK/fees" \
  "$CARGO_TARGET_DIR/release/examples/window" --stream-classes \
  --chained-os --workers 1 --rounds 1 > replay.json 2> hash-times.json
```

Only use the final stderr record after successful replay. Divide
`scalar_ns` by `candidate_ns` per fresh process and take the median
across repetitions. `prepared` counts transactions in eligible windows,
including scalar tails and cache hits. `width` is the compiled VM lane
count. A width of one measures two scalar passes. These are isolated
hash costs. Use a clean, uninstrumented build for whole-block speed.
