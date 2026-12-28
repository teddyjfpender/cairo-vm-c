# Earlier mainnet comparison at 40bcf52

> The [current results](WINDOW.md) cover the entire modern window, including
> reverts and contract deployments. The narrower comparison below records the
> earlier 44-block experiment and its build instructions.

Blood executed **100 consecutive historical blocks and 44 complete modern
blocks**. Each Blood run uses its own transaction executor, Cairo interpreter,
field arithmetic, EC_OP and hashing. No execution falls back to Rust or C.
This is a bounded Blockifier implementation for trusted, pinned inputs.

## Measured execution

| Workload | Transactions | Perseverance | C | Blood | Blood vs C | Blood vs Perseverance |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Genesis 0–99 | 1,588 | 749.407 | 166.339 | 120.014 | 1.39× | 6.24× |
| Modern single-transaction blocks | 31 | 43.202 | 17.648 | 15.038 | 1.17× | 2.87× |
| Modern two-transaction blocks | 26 | 36.827 | 14.820 | 16.321 | 0.91× | 2.26× |
| **Combined 44 modern blocks, single pass** | **57** | **81.914** | **32.586** | **32.265** | **1.01×** | **2.54×** |
| Same 44, repeated per height | 57 | 49.427 | 12.473 | 10.914 | 1.14× | 4.53× |
| All 100 modern blocks, single pass | 374 | 1,323.132 | 328.582 | Unsupported | — | — |

**Treat the single-pass C and Blood totals as a tie.** Blood finished first
in three of five runs and had a lower median at 32 of 44 heights. Its
combined lead was only 0.321 ms. C won all five two-transaction totals.
The repeated-height case favors arithmetic reuse in the workers.
The medians of the two subsets need not sum to the combined median.

The times are single-worker wall times, in milliseconds, for the indicated
set of blocks. Speedups divide peer median time by Blood median time.
Each worker starts with classes and memory-backed parent state ready. The
clocks include transaction hashing, contract execution, nested calls, writes
and receipt collection. They include address derivation on Deploy and
account validation, gas accounting and STRK fee transfer on Invoke V3.

The clocks exclude input decoding, class and table preparation, snapshot
construction, diagnostic output, comparison, state roots and commitments.
The engines have different internal receipts. Blood retains the results
needed for the checked outputs. The other executors maintain additional
general-purpose state and execution metadata. This measures execution
through the VM and transaction layer. It excludes the network, consensus,
storage persistence, block production and proving.

### Modern blocks, protocol 0.14.4

Perseverance and C each executed **every block from 20,061,000 through
20,061,099**. Across 75 registered classes the window contains 374 Invoke V3
transactions, 279 successes, 95 reverts and 1,525 events. The
[loader](stack/modern/multi_prepare.py) selects blocks by transaction
envelopes and parent class bindings, before examining any outputs.

* 31 blocks each contain a single signed account update.
* 13 blocks contain two transactions. A second account class executes STRK
  transfers and, in 12 blocks, ETH transfers too. Both transactions share
  the same storage, including the sequencer balance. The second transaction
  has no fresh input snapshot. Its fee journal and execution counters reset.
* In total Blood executed **57 successful transactions**, 240 calls, 130,770 VM
  steps, 171 EC_OPs and 1,433 syscalls. It emitted 139 events and made 226 net
  block-level storage updates, including the 44 delayed block-hash writes.

The 44 heights are nonconsecutive. On each height the parent snapshot
comes from authenticated initial openings followed by preceding block
updates. Explicit zero leaves remain present. Loading rejects a class
binding mismatch and execution rejects unopened storage reads.
The executable receives block context, CASM, transaction inputs and state.
The harness holds the expected output separately.

[The paired driver](stack/modern/multi.py) checks each receipt, hash, fee,
gas vector, ordered event, call selector, return value, nonce and storage diff
against the archive. A separate instrumented C replay collected the
[VM counters](stack/modern/c-resources.json) that RPC omits. Both Blood
modes match the counters transaction by transaction. These sum
`CvmCall.own` at `copy_calls` in [call.c](../blockifier/call.c), counting
all steps, EC_OP and syscalls, and holes only for step-metered calls.
The instrumented C binary is separate from the timed build.

The first Patricia tree verifies the paired peers over all 100 heights.
The second tree incorporates Blood receipts and net diffs at the 44 selected
heights and checked peer results at the other 56. Both runs check the
state roots, commitments and block hashes. Neither the tree nor a
reference executor supplies answers to Blood during execution.

The existing paired driver alternates C and Rust order by height and
round. Blood runs immediately after the pair at each supported height.
Each round restarts at the same parent. The primary measurement uses five
fresh processes per implementation, one pass per height and no warmup.
The warm experiment uses two warmups and 16 timed repetitions per height.
Each sample sums one round across heights. We report the median of those
totals. Keeping all raw times matters on this shared host.

| Raw single pass | Perseverance ms | C ms | Blood ms |
| --- | ---: | ---: | ---: |
| [1](results/mainnet/multi-1.json) | 82.320 | 34.918 | 39.513 |
| [2](results/mainnet/multi-2.json) | 75.719 | 29.756 | 29.783 |
| [3](results/mainnet/multi-3.json) | 72.970 | 29.463 | 28.309 |
| [4](results/mainnet/multi-4.json) | 81.914 | 33.863 | 32.399 |
| [5](results/mainnet/multi-5.json) | 83.951 | 32.586 | 32.265 |

For the same 44 heights the single-pass median rates were 696 tx/s in
Perseverance, 1,749 in C and 1,767 in Blood. Taking each height's median
across runs, p50/p95 heights took 1,407/2,928 µs, 561/1,200 µs and
469/1,228 µs respectively. The [warm control](results/mainnet/multi-warm.json)
put Blood ahead of C at 43 of 44 heights. The earlier 31-block runs in
`stream-*.json` and `modern-sync.json` used a different binary and are
excluded from this table.

A separate [coverage test](stack/modern/coverage.py) checks one isolated
account update per height, including the 56 unmeasured blocks. It uses
earlier transaction diffs to set up an isolated pre-state when necessary.
Both modes rejected altered nonce, signature, resource bound and calldata.
No isolated timing contributes to the block results.

### Historical blocks 0–99

[The genesis run](results/mainnet/genesis.json) starts with empty state on
every replay. There are 176 Deploy and 1,412 Invoke transactions, 3,255 calls,
467 L1 messages, 198,739 VM instructions and 1,726 net storage updates.
This historical protocol has no account validation or fee transfer. The
[Rust adapter](stack/genesis/perseverance/genesis.rs) implements historical
envelopes and hashing around Perseverance's real deployment and external
entry-point APIs and transactional state. Modern Blockifier has no ordinary
transaction path for the old Deploy type. C uses its
[legacy executor](../blockifier/legacy/replay.c).

[The verifier](stack/genesis/compare.py) checks hashes, deployment addresses,
nested calls, caller relationships, calldata, results, messages and diffs.
C supplies the selectors and step counts absent from RPC. Both Blood modes
reproduce all 100 commitments and state roots through the external verifier.
The Rust adapter also checks roots independently.

Six process groups cover all orders of the three peers. Each process verifies
one replay, warms up once and times three fresh windows. Blood's median of
process medians was 120.014 ms (middle 50% 100.669–127.290 ms), or 13,232
transactions/s. The JSON's `speedup_over_*` uses the median of paired ratios,
a different statistic from the ratio of medians in the table.

## Implementation and remaining gaps

* [EC_OP](stark_cache.blood) shares a projective denominator on dense first
  uses and batch-normalizes reused points. The generator uses eight-bit
  windows and repeated bases use four-bit windows. A possible same-x
  collision reruns the exact bit walk, including checks at zero bits.
  [Field inversion](stark_inverse.blood) uses portable integer operations.
* [Pedersen](batch_hash.blood) batches independent chains in each historical
  block. V3 execution reuses Poseidon prefixes only on matching inputs,
  including all resource caps, limits, tip, account and chain. Every nonce
  and calldata suffix is absorbed. The worker draws a fresh OS seed for
  every block. No EC_OP result, signature verdict or transaction is replayed
  from a cache.
* [Modern execution](modern.blood) runs account and token bytecode and meters
  step-based calls, memory holes, OS syscall costs and builtins. The fee
  transfer runs with Sierra gas. One older account class sees the protocol's
  version-1 compatibility view in its own calls while hashing stays at V3.

**The other 56 modern blocks remain unsupported.** They contain 317
transactions, including all 95 reverts. The measured modern profile covers
five classes, two-word signatures, restricted call graphs and successful
Invoke V3 with blob DA. It lacks general class resolution, arbitrary
nested calls, the full hint/syscall set and general mainnet revert handling.
Declare, L1 handlers, remaining version schedules, full admission and
bouncer rules, parallel scheduling and node persistence also remain open.
The signed synthetic path separately exercises DeployAccount and paid
rollback. These results do not establish parity with C or Perseverance
across their supported transaction sets.

## Synthetic signed controls

These [signed workloads](STACK.md) use upstream Rust Blockifier 0.21.0-rc.1
and cairo-vm 3.2.0. Six process groups ran five timed batches each on CPU 8.
Times are milliseconds per fresh ledger. All three implementations agreed
on the receipts and final ledger.

| Batch | Upstream Rust | C | Blood |
| --- | ---: | ---: | ---: |
| [Deploy, transfer, paid revert](results/stack-v2/signed3.json) | 26.414 | 1.316 | 0.907 |
| [128 transactions, one recipient](results/stack-v2/signed128.json) | 1,018.128 | 57.227 | 82.682 |
| [128 transactions, 188 recipients](results/stack-v2/wide128.json) | 818.631 | 38.808 | 47.372 |

The longer runs were noisy. A second experiment verified against stock
Rust before timing 16 alternating pairs on CPU 6. Each process again ran
five timed batches. Neither paired bootstrap interval excludes parity.

| Control | C ms | Blood ms | Median C/Blood paired ratio (95% interval) |
| --- | ---: | ---: | ---: |
| [One recipient](results/stack-v2/pair-signed128.json) | 28.474 | 25.912 | 1.042 (0.860–1.204) |
| [188 recipients](results/stack-v2/pair-wide128.json) | 25.522 | 27.456 | 1.011 (0.937–1.151) |

## Reproduction

The machine was a shared Linux AMD EPYC 9V74, targeting x86-64-v3.
The toolchains were Blood 0.0.25 with release optimization 3, Clang 19.1.7,
GCC 14.2.0 for the modern Rust/C adapter and Rust 1.101.0. Raw files record
binary hashes. Modern measurements used Blood at
[30a903d](https://github.com/teddyjfpender/cairo-vm-c/commit/30a903d8353dba3f3e4d12bedb384fe5c57e822b).
The historical and three-way synthetic measurements preceded the additional
modern CLI and used
[5ec6299](https://github.com/teddyjfpender/cairo-vm-c/commit/5ec6299e8ea9f3b97e6cc1f2fd1d7bdc4282c155).
The latest binary also passed those correctness checks.

To check the numbers from the repository root, only Python 3.11+ is needed.

```sh
python3 -B blood/stack/modern/report.py blood/results/mainnet/multi-[1-5].json
python3 -B blood/stack/modern/report.py blood/results/mainnet/multi-warm.json
```

To execute locally, use clean builds with Make, OpenSSL headers, pkg-config
and the toolchains above. The C comparison uses the executor in this tree
with the optimized VM from [PR 48](https://github.com/teddyjfpender/cairo-vm-c/pull/48).
Set `PERSEVERANCE` to the absolute path of a checkout at
`baafacf8c9a62832d825d9c4b7d08b05399e36e4`. Both Rust peers use its
`protocol/execution` Blockifier and starknet_api and the local cairo-vm
4.0.0. The measurement build used those execution sources in an isolated
Cargo workspace with the Apollo lockfile. A running node is unnecessary.

Set `ORACLE` to the `tools/oracle` directory of the Cairo VM Lean checkout
with the pinned `fixtures/{genesis,modern,execution,openings}.json.gz`
archives. The data and Perseverance sources require separate access.
They are not distributed in this PR. The harness checks archive hashes
and uses no network calls during replay. The following commands assume
Linux CPU affinity allows cores 6 and 8. Change those IDs as needed.

```sh
git fetch origin refs/pull/48/head
git worktree add --detach ../cairo-c f6f041365fe43b484ad2c220f157eab00310dad7
export CAIRO_VM_C="$(cd ../cairo-c && pwd)"
export CVM="$CAIRO_VM_C"
export BLOOD_CPU=x86-64-v3 CC=clang
export CFLAGS="-O3 -march=x86-64-v3 -DCVM_USE_INT128"
export RUSTFLAGS=-Ctarget-cpu=x86-64-v3
export CARGO_TARGET_DIR="$PWD/build/peer-target"
make -j4 all
make -C blockifier -j4 all build/genesis.so
make -C blood all
python3 -B blood/stack/genesis/perseverance/build.py "$PERSEVERANCE"
CC=cc CFLAGS="-O3 -march=x86-64-v3" python3 -B blockifier/oracle/build.py \
    --perseverance --bridge --fees "$PERSEVERANCE"

python3 -B blood/stack/genesis/compare.py "$ORACLE/fixtures/genesis.json.gz" \
    --rust --cpu 8 --samples 6 --rounds 3 --warmup 1 --json build/genesis.json
python3 -B blood/stack/modern/check.py "$ORACLE/fixtures" --check-only
python3 -B blood/stack/modern/coverage.py "$ORACLE/fixtures"
for i in 1 2 3 4 5; do
    python3 -B blood/stack/modern/multi.py "$ORACLE" "$CARGO_TARGET_DIR/release" \
        --cpu 6 --rounds 1 --warmup 0 --json "build/multi-$i.json" || exit 1
done
python3 -B blood/stack/modern/multi.py "$ORACLE" "$CARGO_TARGET_DIR/release" \
    --cpu 6 --rounds 16 --warmup 2 --json build/multi-warm.json
python3 -B blood/stack/modern/report.py build/multi-[1-5].json
python3 -B blood/stack/modern/report.py build/multi-warm.json
```

The public tests and synthetic runs can be executed independently of
Perseverance and the mainnet archives. Use the same C and Blood settings.

```sh
make -C blood stress
make -C blood check-stack
python3 -B blood/stack/compare.py --cpu 8 --samples 6 --rounds 5
for name in signed128 wide128; do
    python3 -B blood/stack/compare.py --cpu 8 --samples 6 --rounds 5 \
        --corpus "build/$name.words"
    python3 -B blood/stack/compare.py --cpu 6 --native-pair --samples 16 --rounds 5 \
        --corpus "build/$name.words"
done
```
