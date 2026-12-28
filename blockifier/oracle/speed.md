# Block execution on VM interface 3

See the [subsequent four-build comparison](crossed.md) for the next round.
The measurements below are the prior baseline at `7b42d2b`.

**The 10× target against Perseverance remains open.** On 27 December 2026
the paired run measured 4.72× with one worker and 5.04× with four.
At those Rust medians the corresponding C budgets for 10× are 192.23 ms
and 174.45 ms per 100 blocks. These require another 2.12× and 1.98×.

## Paired Rust and C execution

The scored window stayed at 20,061,000–20,061,099. Each traversal checked
374 Invoke V3 transactions, including 95 paid reverts, 1,525 events,
75 classes, all 100 state roots, commitments and block hashes. Serial
runs also checked the synthetic class migration. Four-worker runs
[checked additional speculative reads](window.md) against serial Rust.

| Reference | Workload | Final C ms | Final Rust ms | Final ratio | First ratio |
| --- | --- | ---: | ---: | ---: | ---: |
| Perseverance | 100 blocks, 1 worker | 407.04 | 1,922.34 | 4.72× | 4.65× |
| Perseverance | 100 blocks, 4 workers | 346.01 | 1,744.52 | 5.04× | 4.61× |
| Perseverance | 128 signed payments | 22.19 | 87.43 | 3.94× | 3.64× |
| Public Rust | 100 blocks, 1 worker | 411.45 | 9,523.98 | 23.15× | 22.47× |
| Public Rust | 100 blocks, 4 workers | 385.34 | 9,331.58 | 24.22× | 23.94× |
| Public Rust | 128 signed payments | 22.82 | 574.33 | 25.17× | 24.82× |

The [first run](results/speed/gate.json) and [final run](results/speed/gate-v0.json)
used the same C implementation at `99cdd5c`. The latter includes the
paired driver's Cairo 0 registry change at `025462e`. The scored window
uses CASM only. Shared host load varied. Each ratio divides median Rust
time by median C time in the same run. Each block row used three fresh
processes. Each signed row used seven rounds with 32 paid reverts per round.
Both invocations returned 1 because the Perseverance ratios missed the cutoff.

The clock covers in-memory execution and finalization through the typed
adapter. C returns a compact report. Rust produces native execution info.
[The comparison](window.md#what-crosses-the-boundary) checks the shared
observables. These measurements exclude class loading, network, persistent
storage, commitment reconstruction, OS witness production and proving.

## What changed on the same VM

The control at `e03c7f0` runs the #20 executor with compatibility and
input streaming changes. Both builds used VM `5b2aa72`. Seven fresh
pairs alternated execution order per height and per traversal. Each
process checked its receipts and ordered changes against the authenticated
reference. Ratios are medians of paired before/after times. The p95 is the
95th ordered block latency in each traversal.

| Workers | Total speedup | Faster pairs | p95 speedup | Median retries before → after |
| --- | ---: | ---: | ---: | ---: |
| [1](results/speed/paired-1.json) | 1.094× | 7/7 | 1.151× | 0 → 0 |
| [4](results/speed/paired-4.json) | 1.144× | 6/7 | 1.238× | 52 → 17 |

The [session changes](../parallel.md) keep a warmed worker for the
array-heavy call at 20,061,022. That block improved in every pair, by
a median 1.41× serially and 1.66× with four workers. [Transaction
hashing](../tx.md) also improved on the early Cairo 0 replay.

## Mainnet coverage outside the performance gate

The [full replay data](results/speed/replay.json) cover **346 distinct
heights and 5,355 transactions**. The separate runs below overlap the
connected run and are counted only once.

| Mainnet blocks | Transactions | Verification |
| --- | ---: | --- |
| [0–145](../legacy/README.md#mainnet-continuation-through-block-145) | 4,731 | 9,682 Cairo 0 calls, 1,446 messages and 146 final roots matched the archive and independent RPC traces |
| [20,061,000–20,061,199](window.md#one-parent-for-200-blocks) | 624 | 505 successes, 119 paid reverts, 2,562 events, 83 classes and 200 roots and headers matched |

A single run from 20,060,999 now crosses the Cairo 0 proxy block at
20,061,151. The three independently initialized comparisons of 151, one
and 48 heights produced the same boundary roots. The longer replay covers
more transactions, including that proxy, with a different workload mix.

| Reference | Workers | Traversals | C ms | Rust ms | Ratio |
| --- | ---: | ---: | ---: | ---: | ---: |
| Perseverance | 1 | 3 | 612.68 | 2,815.72 | 4.60× |
| Perseverance | 4 | 3 | 571.94 | 2,904.60 | 5.08× |
| Public Rust | 1 | 1 | 599.45 | 15,408.24 | 25.70× |
| Public Rust | 4 | 1 | 670.38 | 17,038.20 | 25.42× |

The [200-block commands](window.md#one-parent-for-200-blocks) used the final
paired binaries, CPU 5 for serial and CPUs 2, 5, 6 and 7 for parallel.
Each process started fresh. The order was serial then parallel for the
fork, then public, then two further pairs on the fork in reverse and
forward order. The fork ratios divide medians. The two public rows are
single observations. Replay does not cover the intervening protocol
upgrades, every class type, node persistence or crash recovery.

## Where execution time goes

Five [diagnostic traversals](results/speed/work.json) per build and width
used [separate instrumented binaries](window.md#counting-the-work-inside-a-session).
Each received the same 100 inputs and had to reproduce the verified outputs.
Median four-worker validation calls fell from 435 to 374, execution calls
from 435 to 386 and candidate hash requests from 439 to 378.

The new executor spent a median **86.6% of serial session CPU** inside
VM calls including host callbacks. Execution accounted for 56.9% of total
CPU, validation 27.4% and fee transfer 2.2%. Candidate hashing accounted
for another 8.0%. With four workers the VM calls accounted for 83.4% of
process CPU. These shares use thread and process CPU clocks and cannot
predict parallel wall time. Even eliminating all serial CPU outside
the worker calls would yield about 1.15× at fixed worker cost. The next
profile should split execution and validation inside the VM and its
callbacks. Further scheduler changes alone cannot close the serial gap.

A separate Linux sampling experiment used twelve fresh serial processes
on CPU 0 with the same verified inputs. A 1 ms process profiling timer
recorded instruction pointers only during the C session. Of 896 samples,
205 fell in the VM row loop (`kept_rows`), 155 in field multiplication
(`fe_mul`) and 104 in squaring (`fe_sqr`), counting all linked copies
by their symbol address ranges. Inlining, timer granularity and host
load make these approximate leads. None of the scored binaries included
the sampler.

## Reproduction

The host was a shared Linux x86-64 Xeon Platinum 8573C. Both profiles used
GCC 14.2, native release Rust with 16 codegen units for the paired binaries,
and the same glibc allocator settings. The comparison reused the compiled
Rust execution dependencies from #20, selected by Cargo fingerprints, and
rebuilt the adapters and paired drivers. Public Blockifier 0.21.0-rc.1
uses Cairo VM 3.2.0. The Perseverance profile uses the fork's local Cairo
VM 4.0.0 and chained OS pricing. This does not identify a live node build.

Set `CAIRO_VM_C` to the absolute path of the separate main checkout at
`5b2aa72`. Use the [build instructions](window.md#reproducing-the-modern-comparison)
for the verifier and the two Rust profiles, with the following environment
set before building. Keep `PUBLIC` and `FORK` in separate target directories.
From the repository root run

```sh
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_MMAP"
export RUSTFLAGS="-Ctarget-cpu=native"
export CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
export MALLOC_ARENA_MAX=2 MALLOC_MMAP_THRESHOLD_=131072 MALLOC_TRIM_THRESHOLD_=1048576
make -C blockifier CVM="$CAIRO_VM_C" check build/genesis.so
taskset -c 2,5,6,7 python3 -B blockifier/oracle/acceptance.py \
    "$ORACLE" "$PUBLIC" "$FORK" --stream-classes --trials 3 --target 10
```

For the C comparison build the standalone window example on each revision
with [matching bindings](../rust/perseverance.md#selecting-the-cairo-vm-checkout).
Point `BEFORE` and `AFTER` at those executables. Adapt CPU IDs to the host.

```sh
for n in 1 4
do
    cpus=5
    if [ "$n" = 4 ]; then cpus=2,5,6,7; fi
    taskset -c "$cpus" python3 -B blockifier/oracle/paired.py \
        "$ORACLE" "$FORK/fees" "$BEFORE" "$AFTER" --workers "$n" \
        --pairs 7 --interleave --stream-classes --chained-os
done
python3 -B blockifier/oracle/check_speed.py
```

The last command recomputes the tables from the checked-in observations.
It needs no network or private dependencies and performs no fresh execution.
