# Blood on two Starknet mainnet windows

The measurements below cover the original Blood branch. See the
[combined branch results](SCALING.md) for the updated worker and its peers.

[Raw samples](results/window) · [Continuous runner](chain.blood) · [JSON inputs](stack/modern/chain.py) · [Verification](stack/modern/chain_check.py) · [Proof scope](formal/README.md)

**All 100 modern blocks execute from one parent.** Both Blood modes agree
on 374 transactions at heights 20,061,000 through 20,061,099. The previous
[44-block subset](MAINNET.md) omitted many expensive transactions. C still
finishes the full modern window sooner, even though Blood has the lower
per-height median at 52 heights.

## Measurements

Wall time in milliseconds for all blocks in each row. Ratios divide the
peer median by Blood's median. Values above one favor Blood.

| SN_MAIN execution | Blocks | Tx | Perseverance | C | Blood | vs Rust | vs C |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Modern, single pass** | **100** | **374** | **1,329.386** | **337.279** | **397.563** | **3.34×** | **0.85×** |
| One transaction | 31 | 31 | 45.076 | 17.936 | 12.509 | 3.60× | 1.43× |
| Multiple transactions | 69 | 343 | 1,282.207 | 319.344 | 385.359 | 3.33× | 0.83× |
| Modern, repeated heights | 100 | 374 | 1,263.947 | 232.875 | 297.435 | 4.25× | 0.78× |
| Historical, 0–99 | 100 | 1,588 | 739.828 | 148.560 | 104.548 | 7.08× | 1.42× |

The single-pass median covers five fresh processes per worker on one
logical CPU. The heavier group accounts for 343 of 374 transactions.
Medians for the two groups need not add to the whole. The repeated
experiment uses one process per worker, one warmup and five measured
passes per height. This favors reuse of arithmetic tables and cached
public inputs. The historical experiment rotates all six orders of the
three workers, with one warmup and three measured passes per process.
Its raw file also reports medians of paired speedups, which can differ
from ratios of medians.

| Modern single pass | Tx/s | p50 block, ms | p95 block, ms | Window range, ms |
| --- | ---: | ---: | ---: | ---: |
| Perseverance | 281 | 4.568 | 61.788 | 1,315–1,399 |
| C | 1,109 | 1.597 | 10.731 | 321–345 |
| Blood | 941 | 1.827 | 14.336 | 383–425 |

Percentiles are across the 100 per-height medians. Blood beat Rust at
all heights, C at 31 of 31 single-transaction heights and C at 21 of 69
multi-transaction heights. C won all five complete windows. The gap in
median totals is 60.3 ms. Blood needs a 15.2% time reduction to tie C
on this workload. Results are from a shared AMD EPYC 9V74 Linux host,
CPU 6 for modern and CPU 8 for historical. Rerun on deployment hardware.

### What the clocks measure

The [paired harness](stack/modern/window_compare.py) runs Rust and C in
alternating order, then Blood at each height. The clocks include transaction
hashing, validation, CASM execution, nested calls, state writes, rollback,
fee computation and transfer, receipt collection and alias allocation.
Each worker has preloaded code and a prepared memory-backed parent.
The clocks exclude preparation, input decoding, output encoding, independent
checks and commitment construction. The types and amount of internal
execution metadata vary by implementation. This measures the execution
layer. Network, database persistence, consensus, block production and
proving are outside it.

The historical protocol has no account validation or fee transfer.
Its Rust harness uses Perseverance's execution code with an adapter for
the historical envelope. See the [historical methodology](MAINNET.md#historical-blocks-099).

### Continuous Blood process

A [separate measurement](results/window/process.json) starts a new Blood
process, reads the 31,011,769-byte image, initializes the registry and
tables, executes all 100 heights in sequence, writes 1,493,635 bytes of
receipts to a temporary file and waits for exit. The adapter and independent
verifier run outside this interval. The file cache may be warm. Six paired
runs alternate worker order. Every output must match the verified digest.

| Release build | Median wall | Median peak RSS |
| --- | ---: | ---: |
| First continuous runner, [7eaa570](https://github.com/teddyjfpender/cairo-vm-c/commit/7eaa5708af6cf528c8f1f925980388816fa3c00b) | 981.2 ms | 325.7 MiB |
| [08f69c8](https://github.com/teddyjfpender/cairo-vm-c/commit/08f69c8cfb54a25628244e94a2f23972aa5e6bda) | 606.6 ms | 201.7 MiB |

This is a 38.2% reduction in median wall time and a 38.1% reduction in
peak RSS. Individual process times vary substantially. Current runs span
572–971 ms. No cross-language process latency or memory claim follows
from these Blood-only numbers.

## Execution and independent checks

- The [registry](registry.blood) loads all 75 classes. The worker moves one
  set of Pedersen, field root and EC generator tables between active VMs.
  Class reentry preserves the caller's registers, live stack, gaps, price
  pointer and segments. Cached Pedersen pairs require full equality of both
  inputs. Random point draws, signatures and execution outcomes are never
  memoized.
- The [chain](chain.blood) starts with 297 class bindings, 131 account
  nonces and 3,670 storage leaves, including alias openings. It carries
  nonces, storage, aliases and deployments across heights. The adapter
  derives delayed hashes from the initial history and subsequent headers.
  Its image contains no traces, receipts or intermediate state updates.
- The [verifier](stack/modern/chain_check.py) binds the image to the pinned
  input, checks compiled classes and parent openings, compares transaction
  results with RPC, then advances an independent Patricia tree with Blood
  effects. All 100 roots and block commitments match. Both modes also agree
  with the separate snapshot replay, whose parent at each height comes
  from preceding verified updates.
- There were 279 successes, 95 paid reverts, 4 contract deployments, 1,525
  events and 1,738 net storage changes including 99 alias updates. Successful
  calls expose selectors and results. Reverts retain the panic chain for
  reason comparison. They omit the reverted call-result list.
- A separate diagnostic C worker supplies the [work counters](stack/modern/window_counters.json).
  The Blood modes agree on 4,113,856 VM steps, 1,332 EC_OPs, 28,468 syscalls
  and 636,785 charged holes. The verifier checks each transaction and
  block against the persisted counts. Offsetting errors within a block
  fail the check. See [counter capture](stack/modern/window_counters.py) for the
  instrumentation and treatment of reverted work.
- The [historical replay](results/window/genesis.json) checks a separate
  100 roots, 1,588 transactions, 3,255 calls, 467 messages and 198,739 steps.
  The 200 heights belong to two distinct protocol windows.

The [Z3 checks](formal/README.md) discharge 144 local obligations with
satisfiable premises. Nineteen negative controls exercise the proof
harness. They cover bounded arithmetic, billing, rollback, nonce and
height progression, selected source correspondences and conditional
state models. Correctness of the compiler, full Cairo execution, curve
and hash implementations, and correspondence to every Blockifier path
remain outside these proofs.

## Extended coverage

At `d16c48c`, both modes agreed on all emitted receipts and faults.
They completed **921/1,000 snapshots**, including 821 of the 900
additional heights. The complete blocks accounted for 2,607 of 3,161
transactions. Including prefixes of incomplete blocks, 2,825 receipts
matched the archive. The [report](results/extended-arm64.json) records
the 79 incomplete heights and the input and worker digests.

| First reported failure or exclusion | Heights |
| --- | ---: |
| Missing input or class with a legacy class in the reference trace | 56 |
| Unsupported secp256k1 or secp256r1 syscall | 18 |
| Unsupported instruction extension | 2 |
| Mixed block containing DeployAccount | 2 |
| Unsupported SHA-256 syscall | 1 |

The missing-input category is an association with the trace. The fault
code alone does not identify which class or opening was missing.

The [extended verifier](stack/modern/extended.py) checks the pinned accounts
capture for heights 20,061,000–20,061,999. The first 100 overlap the
continuous window. Each snapshot uses the reference state at its own
parent. Earlier reference changes advance that state only after the input
for a height has been built. Even when a block fails, the next height
is still tested against the correct parent. The legacy bindings remain
in place. A lookup requiring unavailable code fails.

This is an untimed check of transaction execution. The capture lacks
complete alias openings. It cannot establish continuous root agreement.
It compares single-worker reference execution to the optimized worker
with four lanes, including the position and diagnostics of any fault.
It also compares every emitted receipt to the archive, including any
successful prefix before a failure. Only complete blocks count toward
coverage. A mixed block with an unsupported envelope is counted as
incomplete in full.

With `ORACLE` pointing to the pinned Lean oracle containing the additional
`fixtures/windows` archives, run `make -C blood verify-extended`. The
underlying Python verifier writes `build/extended.json` and exits 1 on
incomplete coverage. A disagreement aborts verification. Each reason in
the report describes the first failure encountered in that block.

## Operating envelope

Blood executes this profile independently. Unsupported operations
reject the batch. This pre-release lacks the coverage and external
review needed for general mainnet deployment. The input adapter accepts
SN_MAIN 0.14.4 with blob DA, nonempty Invoke V3 blocks, L1 nonce and fee
DA modes, empty paymaster and account-deployment data. Supported prices,
tips, nonces and transaction lengths are bounded by
[the adapter](stack/modern/chain.py) and [the reader](modern.blood).
The fee calculator includes outbound L1 messages and assumes no proof
facts. The final fee must fit a u64. The modern archive contains no
outbound messages, so message coverage here is limited to local checks
and C pricing vectors. Inbound L1Handler execution remains unsupported.

The registry supports 30 hint encodings and nine builtin kinds. Supported
syscalls are StorageRead, StorageWrite, EmitEvent, GetExecutionInfo,
GetBlockHash, GetClassHashAt, SendMessageToL1, Keccak, CallContract,
LibraryCall and Deploy. The Keccak syscall consumes complete 17-lane
blocks, checks each lane fits u64 and charges a step-metered frame once
plus its successful rounds.
Nested contract deployment differs from a DeployAccount transaction.
The [signed controls](STACK.md) separately exercise DeployAccount,
transfers and rollback. The modern driver does not cover arbitrary
Declare, DeployAccount or L1Handler envelopes, arbitrary versions, all
Cairo 0 hints, extensions, every syscall or a full execution-info tree.
Limit and post-execution failures can abort a candidate where a complete
implementation would generate a specific revert receipt.

### Execution and isolation

`chain IMAGE fast N` admits one to eight concurrent transaction bodies.
The default width is one. A Blood task scope lends immutable class plans
and hint operands to the lanes. Each lane owns separate memory, caches
and a candidate journal. Value dependencies include writes and reads
from reverted children. The coordinator processes the receipts in
transaction order, checks balances at the serial boundaries and executes
the fee transfer on the current parent. A stale candidate is discarded.
Read-only validation may be retained after checking its complete read
set and class generation. Otherwise Blood repeats validation too.

Each attempt gets a separate draw range within the block seed. Every
block checks sender nonces against the carried parent. A failed call
unwinds nested frames before the lane can be reused. The batch API
publishes no bytes until the entire image has been consumed. The host
must discard any buffers on a runtime trap. See the
[host API](rust/README.md) for direct Rust and C integration.

### Running a batch

Authenticate the parent, class hashes, compiled code, history, prices
and header chain before supplying external JSON. The external adapter
checks shape and continuity. It relies on the caller for authentication.
Use only trusted input with process-level time and memory limits. The
reader loads the full text image. Its internal item limits do not bound
total input memory.

```sh
make -C blood
python3 -B blood/stack/modern/chain.py --json input.json build/input.words
build/blood-vm chain build/input.words fast > build/candidate.tmp &&
    mv build/candidate.tmp build/candidate.jsonl
```

The [schema](stack/modern/chain.py) takes one parent, ten history hashes,
explicit zero and nonzero openings, a class map and ordered blocks.
Use `--export` with the pinned fixtures to see the exact input shape.
The image carries no later bindings or state snapshots. Each line of
output is a JSON array of receipts in transaction order. The final
receipt carries the block's alias edits. The worker stages at most
128 MiB of encoded transaction rows before writing stdout. An execution
fault discards the batch. Check the process exit status even after a
successful read because an output device can fail midway.

Limits include 512 classes, 1,024 blocks, 1,024 transactions per block,
32,768 live storage slots, 8,192 initial class and nonce entries each,
4,096 words per signature or calldata, 300 call levels, 16,384 calls and
10 million raw VM steps per transaction. Internal VM segment and event
limits also apply. Up to 3,072 initial slots use the small index, which
can also hold one delayed hash per block for all 1,024 blocks. Larger
parents use the 32,768-slot index. This cap includes any delayed hashes
added during execution. Supply their authenticated zero openings up front
or leave room for them. `window-sync` is a diagnostic interface that can emit
partial results before a fault. Use `chain` for batch delivery.

Before treating this as a production sequencer, expand the profile and
failure semantics, test broader independently sampled blocks, audit the
implementation and compiler, and integrate admission, bouncer limits,
persistent state, parallel scheduling and proving handoff. No live
deployment or consensus integration is included.

## Reproduce

Run from the repository root. The public checks use Blood 0.0.25, Clang,
Python 3.11+, Make and Z3. The stored reports need only Python.

```sh
make -C blood verify
d=blood/results/window
python3 -B blood/stack/modern/verify_results.py "$d/chain.json" "$d"/full-[1-5].json
python3 -B blood/stack/modern/verify_results.py "$d/chain.json" "$d/full-warm.json"
```

For independent replay, first follow the [peer build steps](MAINNET.md#reproduction).
The Rust execution sources are Perseverance
`baafacf8c9a62832d825d9c4b7d08b05399e36e4` with cairo-vm 4.0.0. The C peer
uses this repository's Blockifier and VM
`f6f041365fe43b484ad2c220f157eab00310dad7`. The modern executables are
`window_rust` and `fees`. Use absolute paths, a CPU allowed by your Linux
affinity mask, and the pinned Cairo VM Lean oracle archives. Omit CPU and --cpu on macOS. These inputs
and peer builds require separate access. No private inputs are committed.

```sh
export PEERS="$CARGO_TARGET_DIR/release"
make -C blood verify-mainnet ORACLE="$ORACLE" PEERS="$PEERS" CPU=6
python3 -B blood/stack/modern/chain.py "$ORACLE/fixtures" build/chain.words --export build/input.json
python3 -B blood/stack/modern/chain_bench.py build/chain.words build/chain.json \
    --cpu 6 --runs 6 --json build/process.json
for i in 1 2 3 4 5; do
    python3 -B blood/stack/modern/window_compare.py "$ORACLE" "$PEERS" \
        --cpu 6 --rounds 1 --warmup 0 --json "build/full-$i.json" || exit 1
done
python3 -B blood/stack/modern/window_compare.py "$ORACLE" "$PEERS" \
    --cpu 6 --rounds 5 --warmup 1 --json build/full-warm.json
python3 -B blood/stack/modern/verify_results.py build/chain.json build/full-[1-5].json
python3 -B blood/stack/modern/verify_results.py build/chain.json build/full-warm.json
```

For the process comparison, build the first continuous revision in a
separate worktree with identical flags and pass its executable as
`--baseline` to `chain_bench.py`. To cross-check a new C capture against the
persisted transaction counts, pass `--c-log` to both verifiers. The
timed runs used a separate diagnostic log with metering inferred from
gas use. Rebuilding the diagnostic to record metering and failure status
directly produced identical counts for all 374 transactions.
The separate [diagnostic](stack/modern/window_check.py)
can isolate a transaction or replay all 374 individually. Those isolated
inputs use preceding state updates and do not enter the published timings.
