# Blood VM and Blockifier measurements

## 0.2.0-alpha.2 after upstream PR #46

The C library on this branch uses upstream `e898199`. PR #47 contained
both the Blood VM and Blockifier. PR #48 supplied separate C work.
Combining that C work with upstream exceeded the ARM64 code-size and
worst-case instruction budgets. The extra C worker remains a benchmark
peer. Its source at `b385dfb` includes both #46 and #48. Neither
comparison changes the thresholds.

Both runs below used the same Blood worker at `d16c48c` on an Apple
M5 Max with Perseverance at `baafacf8c9a62832d825d9c4b7d08b05399e36e4`.
The three engines process the same 100 SN_MAIN 0.14.4 blocks at
20,061,000–20,061,099, including 374 Invoke V3 transactions and
95 paid reverts. The [extended diagnostic](WINDOW.md#extended-coverage)
is separate. It does not supply timings.

### How to read these trials

* Every entry is the median elapsed time in milliseconds to execute
  the full window with state and classes prepared. Execution includes
  validation, contract calls, fees, state updates and transaction ordering.
  Loading, JSON transport, commitment checks and the separate parallel
  read audit are outside these clocks.
* In each of six first-pass trials we launched fresh processes. For
  each worker count the order of Blood and the Rust/C pair alternated.
  The two implementations within the pair alternate as well. Each
  worker count occupied each position twice, once per engine order.
  The repeated groups use opposite width orders. Each group has one
  warmup and five timed rounds per height. The report sums a round
  across heights, then takes the median per group and across groups.
* The last two columns give Blood wins over C across full trials and
  the median of the paired Blood minus C times. A positive difference
  means Blood took longer. Within-trial differences and differences of
  medians can differ. Every raw trial is retained.
* The two cohorts ran at different times. Compare engines within a
  row. With two repeated groups per width and variable host load,
  these measurements do not establish a reliable ranking of nearby
  worker counts. They do show where Blood trails C.

### Upstream C

The [upstream results](results/stock-arm64) use `547d6d9`. This suite
also includes separate C CPU binaries for the upstream engine and the
optimized branch in both regular and compact layouts. Compact mode
applies to plain and trace runs. The code in `src/` and the installed
VM API are identical to upstream.

| Workers | Pass | Blood | C | Perseverance | Blood wins vs C | Paired difference |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | First | 177.730 | 168.173 | 817.927 | 0/6 | +9.402 |
| 1 | Repeated | 166.639 | 151.715 | 874.030 | 0/2 | +14.925 |
| 4 | First | 178.750 | 151.883 | 700.137 | 1/6 | +21.226 |
| 4 | Repeated | 115.982 | 95.131 | 605.452 | 0/2 | +20.851 |
| 8 | First | 142.410 | 129.040 | 666.570 | 0/6 | +15.349 |
| 8 | Repeated | 167.074 | 153.063 | 886.479 | 0/2 | +14.011 |

The [process samples](results/stock-arm64/process.json) show that
serial CLI replay took 243.47 ms at 136.38 MiB peak RSS compared
with 328.27 ms at 333.51 MiB for the original Blood worker.
Historical execution took 57.03 ms in Blood, 67.42 ms in upstream C
and 397.86 ms in Rust. Blood led on the four signed controls and
four million-step kernels in this cohort. In the 96 smaller CPU cases
it beat Perseverance 96 times, upstream C 83 times and the fastest
available C configuration 65 times. The strict comparison reports
56 losses, including overlapping groups.

### C with the optional PR #48 optimizations

The [second comparison](results/merged-arm64) used `b385dfb` for
all C execution. Blood won 60/100 heights by median at one worker,
yet lost all six serial first passes. The ten blocks with the most
steps took 69.96 ms for Blood and 60.37 ms for C. The other 90 took
100.71 ms and 100.51 ms respectively.

| Workers | Pass | Blood | C | Perseverance | Blood wins vs C | Paired difference |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 1 | First | 170.577 | 160.883 | 779.086 | 0/6 | +10.595 |
| 1 | Repeated | 125.767 | 114.731 | 678.168 | 0/2 | +11.036 |
| 4 | First | 144.718 | 120.514 | 602.431 | 0/6 | +24.802 |
| 4 | Repeated | 99.780 | 80.616 | 539.766 | 0/2 | +19.164 |
| 8 | First | 144.521 | 128.223 | 658.279 | 1/6 | +14.212 |
| 8 | Repeated | 93.189 | 78.209 | 555.658 | 0/2 | +14.980 |

In this run, [six interleaved CLI trials](results/merged-arm64/process.json)
measured median wall time and peak RSS including process startup, input,
execution and output. The original worker took 343.61 ms and used
333.59 MiB. One Blood worker took 263.86 ms and used 136.98 MiB.
Four workers took 241.97 ms at 248.43 MiB and eight took 243.16 ms
at 340.62 MiB. Serial execution used 58.9% less memory than the
original Blood process.

Both VM modes matched 2,128 C cases, 118 proof traces and 50 Lean
prefixes. The [extended coverage check](WINDOW.md#extended-coverage)
matched 921/1,000 independent snapshots. General Blockifier equivalence
remains open. The [standalone project](https://github.com/teddyjfpender/cairo-vm-blood)
now hosts the Blood implementation.

## 0.2.0-alpha.2 before the upstream merge

The earlier [35 measurement files](results/alpha2-arm64) use the worker
at `4c34ad9`, with larger parent support and the Keccak syscall. They
use the same host, C and Perseverance builds, corpora and timing
boundaries described below. **C still leads on repeated execution and
with multiple workers.** The first serial execution is close and
Perseverance takes substantially longer across this sample.

Median execution time in milliseconds for the complete 100-block
modern window is shown below. The last column counts trials in which
Blood took less time than C for the whole window.

| Workers | Pass | Blood | C | Perseverance | Blood wins vs C |
| ---: | --- | ---: | ---: | ---: | ---: |
| 1 | First | 216.942 | 221.349 | 970.267 | 5/6 |
| 1 | Repeated | 126.577 | 119.889 | 673.392 | 0/2 |
| 4 | First | 145.142 | 127.928 | 602.557 | 0/6 |
| 4 | Repeated | 97.750 | 76.907 | 527.458 | 0/2 |
| 8 | First | 136.338 | 128.011 | 628.828 | 1/6 |
| 8 | Repeated | 131.406 | 125.952 | 757.995 | 0/2 |

All trials are included. Elapsed time varied substantially across all
three engines. For example, first-pass serial trials ranged from 173 to
235 ms for Blood, 179 to 233 ms for C and 790 to 1,037 ms for Rust.
The median within-trial serial difference was −7.124 ms. Only two
repeated groups ran at each width. Compare engines within a row. The
variation limits conclusions about scaling across widths or changes
between builds.

Blood won 84/100 first-pass serial heights by median. The ten heights
with the most guest steps still took 90.58 ms against C's 81.55 ms.
The other 90 took 126.22 and 139.74 ms respectively. Speeding up the
heaviest transactions matters more than counting block wins.

The [CLI process trials](results/alpha2-arm64/process.json) include
startup, loading, continuous execution and receipt output. Compared
with the original worker from #47, the new single worker used 58.9%
less peak memory and took 28.8% less wall time in this run.

| Blood worker | Median wall time | Median peak RSS |
| --- | ---: | ---: |
| Original at `ce53a76` | 431.25 ms | 333.54 MiB |
| 1 worker | 306.95 ms | 136.98 MiB |
| 2 workers | 278.05 ms | 193.66 MiB |
| 4 workers | 264.21 ms | 246.49 MiB |
| 8 workers | 285.78 ms | 340.84 MiB |

Historical replay took 56.83 ms in Blood, 76.20 ms in C with reused
scratch and 396.46 ms in Rust. Blood led both peers on all four signed
controls from 3 to 512 transactions. It led C and C AOT on each of the
four million-step CPU kernels, beat Perseverance in 96/96 smaller CPU
cases and beat the quickest C configuration in 75/96. The strict test
reports 31 slower comparisons including overlapping groups. The separate
[extended coverage](WINDOW.md#extended-coverage) diagnostic has no timing
claim. Its incomplete blocks are outside this benchmark.

After timing, `d16c48c` reset diagnostic fields before each transaction.
This fixes stale error locations on pre-execution failures. The extended
verification uses that fix. The performance files identify the exact
earlier binary by SHA-256. Use `4c34ad9` to reproduce the timed build.

## 0.2.0-alpha.1 before the upstream merge

The [complete samples](results/arm64) compare the Blood worker at
`1b4ecb0`, the C implementation including `39f2a7e` and Perseverance at
`baafacf8c9a62832d825d9c4b7d08b05399e36e4` on an Apple M5 Max. The
**serial first pass is close**. Blood took 0.9% less time than C and
was faster in five of six trials. C won both repeated serial trials and
the parallel comparisons. This run does not establish a substantial lead
over C or general production readiness.

### Modern blocks

Each row gives milliseconds to execute heights 20,061,000 through
20,061,099 on SN_MAIN 0.14.4. All three engines processed all 374
Invoke V3 transactions, including 95 paid reverts.

| Workers per engine | Execution | Blood | C | Perseverance |
| ---: | --- | ---: | ---: | ---: |
| 1 | First | 168.425 | 169.943 | 762.823 |
| 1 | Repeated | 120.892 | 112.520 | 642.097 |
| 4 | First | 144.619 | 125.623 | 594.007 |
| 4 | Repeated | 97.767 | 75.957 | 523.258 |
| 8 | First | 133.710 | 125.163 | 622.624 |
| 8 | Repeated | 90.885 | 74.771 | 551.670 |

The first-pass figure is the median of six separate process trials.
Repeated execution uses two fresh process groups. Each runs one warmup
and five timed rounds per height against the same unchanged parent.
We sum across heights at each round, take the median within a group,
then report the median of the groups. Raw samples include every trial
and the warmup prefix. The [reporter](stack/modern/report.py) also shows
paired differences. The median paired serial first-pass difference
(Blood minus C) was −1.34 ms.

The Rust and C implementations share one executable. Blood alternates
before and after that pair, with the order reversed on alternate trials.
C and Rust also alternate within their pair. Worker limits match in all
three engines. At multiple workers an independent read audit runs outside
the clock. Timing includes contract execution, metering, state updates
and transaction ordering. Input preparation, class loading, JSON transport
and independent commitment checks are excluded. This measures execution
on prepared state. It cannot predict a node's end-to-end throughput.

Blood led on 78 of 100 heights by median. Work per block explains how
that can coexist with a narrow total margin. The 31 single-transaction
blocks took 4.814 ms for Blood and 6.401 ms for C. The 69 mixed blocks
took 163.611 ms and 163.375 ms. The ten largest by [VM step count](stack/modern/window_counters.json)
contain 1,994,524 of 4,113,856 steps. Those ten took 68.69 ms against
63.77 ms in C. The other 90 took 99.63 ms against 106.22 ms. Medians
of separately summed groups need not add to the median total.

### Historical and synthetic controls

An earlier harness recreated C scratch storage at every historical height.
That overhead inflated the apparent advantage to about 4×. The corrected
[historical harness](stack/genesis/c_peer.py) retains the C worker across
heights and timed passes. The measured advantage here is **1.32×**.
The first 100 historical blocks execute 198,739 VM steps across 1,588
transactions, about 125 steps per transaction. The modern window averages
about 11,000 steps, with account validation, nested calls, fee transfers,
reverts and gas metering. Comparing transaction rates across these
protocols conflates very different amounts of work.

| Workload in milliseconds | Blood | C | Rust |
| --- | ---: | ---: | ---: |
| Genesis, blocks 0–99 | 56.441 | 74.782 | 391.279 |
| Signed, 3 transactions | 0.417 | 1.284 | 5.116 |
| Signed, 128 transactions | 12.921 | 17.105 | 234.971 |
| Signed, 128 with wider storage access | 13.234 | 17.910 | 237.036 |
| Signed, 512 transactions | 50.067 | 66.186 | 951.480 |

The historical Rust peer uses Perseverance. The signed synthetic peer
uses upstream Rust Blockifier. Each measurement takes the median across
six groups of three timed passes. Genesis has one warmup per group.
The synthetic batches exercise a constrained contract and account set.

### Continuous replay and memory

[Six interleaved process trials](results/arm64/process.json) per worker
configuration include startup, reading the full image, executing all 100
blocks from one parent, writing receipts and exiting. Each output was
checked against the same digest. The figures below compare Blood versions
and concurrency settings. They cannot measure C or Rust node memory.

| Blood worker | Median wall time | Median peak RSS |
| --- | ---: | ---: |
| Original at `ce53a76` | 319.82 ms | 333.50 MiB |
| 1 worker | 241.02 ms | 135.72 MiB |
| 2 workers | 236.60 ms | 193.13 MiB |
| 4 workers | 226.71 ms | 244.85 MiB |
| 8 workers | 226.41 ms | 337.05 MiB |

One worker used 59.3% less peak memory and took 24.6% less time than
the original. The default remains one worker. Four workers saved another
14 ms while adding about 109 MiB. Eight workers had nearly the same
wall time as four, with peak memory above the original worker.

The reader decodes hex directly into limbs and uses transient input
views. Lanes share immutable plans and keep private mutable state.
The coordinator checks speculative read and write dependencies in
transaction order, retries conflicts and serializes fee transfers.
The VM marks the stack cells used by completed pushes in one pass and
preserves the checked interpreter's fault boundary.

### CPU

Each [large workload](results/arm64/large.json) ran 1,000,004 steps in
six timed samples. Values are median ns/step and process peak RSS in MiB.

| Workload | Blood fast | C fast | C ahead-of-time | Blood RSS | C fast RSS |
| --- | ---: | ---: | ---: | ---: | ---: |
| Add immediate | 3.12 | 3.60 | 3.65 | 32.34 | 39.30 |
| Fibonacci | 5.07 | 7.06 | 6.97 | 32.33 | 39.28 |
| Multiply | 20.44 | 23.59 | 23.80 | 32.33 | 39.28 |
| Recursive function | 15.41 | 18.32 | 21.13 | 28.92 | 35.16 |

The [return-only](results/arm64/cpu-return.json) and
[full-output](results/arm64/cpu-full.json) suites cover cold and reused
VMs, plain execution, tracing and supported proof layouts. Each case
has five samples. Blood had a lower median than Perseverance in all 96.
Against the faster of regular and compact C wherever both apply,
Blood won 36/48 return-only and 40/48 full-output cases. C retains
advantages on several warm additions, Fibonacci and loop traces.

### Correctness and limits for alpha.1

* Both Blood CPU modes matched strict v4 C on 2,128 cases and 118 proof
  trace programs. The [Lean comparison](lean_parity.py) matched registers,
  stack bindings, faults and every relocated pre-step row on 50 prefixes,
  3,022 committed steps per mode at `0b99be80f6269e858e9c9daa995c80235947ed3e`.
* [Continuous replay](results/arm64/chain.json) matched 279 successes,
  95 paid reverts, 1,525 events and 4,113,856 VM steps. All 374 isolated
  transactions matched. Seven malformed batches were rejected without
  output. Independent verifiers checked 100 modern and 100 historical
  roots. The [Rust API check](stack/modern/host_check.py) also matched all
  2,104 net changes against archived updates.
* The [formal checks](formal/README.md) discharged 129 local obligations
  and caught all 17 mutations. They leave whole-engine equivalence
  unproved. The [supported profile](WINDOW.md#operating-envelope) and
  [embedding guide](rust/README.md) describe remaining protocol and
  integration gaps.

## Reproduction

Recompute the reports using Python 3.11+. Append `--require-parity` to
exit 1 when any comparison is slower. Reproducing the separate merged
C build requires the checkout at `b385dfb`. The first alpha.2
measurements used `4c34ad9` and alpha.1 used `f9c5179`.

```sh
python3 -B blood/score.py blood/results/stock-arm64 --require-rotation --require-both-c
python3 -B blood/score.py blood/results/merged-arm64 --require-rotation
python3 -B blood/score.py blood/results/alpha2-arm64 --require-scale
python3 -B blood/score.py blood/results/arm64 --require-scale
```

To rebuild, install Blood 0.0.25, Clang, Python, Z3 and Rust. The host
here used macOS arm64, the default Blood target, native Clang and Rust
flags and no CPU pinning. macOS reports RSS in bytes. The benchmark
converts to KiB before summarizing. Use `-march=native` in place of
`-mcpu=native` on x86. Leave `CPU` unset for the multi-worker suite.
For example, from the repository root on arm64 with a compatible SDK,

```sh
export CC=clang CFLAGS="-O3 -mcpu=native -DCVM_USE_INT128"
export RUSTFLAGS="-Ctarget-cpu=native"
make -j8 all example drivers
make -C blood verify check-bindings
# Optional with the pinned Lean checkout and its dependencies
export CAIRO_VM_LEAN="$(cd ../cairo-vm-lean && pwd)"
make -C blood check-lean
```

Full replay requires access to the [pinned archives and peer sources](MAINNET.md#reproduction).
Set `PERSEVERANCE` to that checkout and `ORACLE` to the directory containing
`fixtures/`. Use the combined C checkout for the comparison. The peer builds
may need network access for dependencies. The suite itself runs locally.
Rebuild the paired runner after every C change. Its `window_rust`
executable links both C libraries statically through Cargo. A plain C
library rebuild leaves an existing paired executable unchanged.

```sh
export CAIRO_VM_C="$PWD" CVM="$PWD"
make -C blockifier -j8 all build/genesis.so build/bf-oracle.so
make -C blood cpu-peer peer stack-peers
# Include the extra C peer for the stock CPU comparison.
export COMPACT_ROOT="$(mktemp -d)"
git archive b385dfb Makefile src include bindings/rust/Cargo.toml | tar -xf - -C "$COMPACT_ROOT"
make -C blood compact-peer
export COMPACT_C="$PWD/build/cpu_compact"
export CARGO_TARGET_DIR="$PWD/build/window-target"
export PEERS="$CARGO_TARGET_DIR/release"
python3 -B blood/stack/genesis/perseverance/build.py "$PERSEVERANCE"
python3 -B blockifier/oracle/build.py --perseverance --bridge --fees "$PERSEVERANCE"
make -C blood check-host
SCALE=1 blood/bench-suite.sh build/blood-suite
```

To include the previous worker, set `BASELINE` to the absolute path of
a Blood executable built at `ce53a76` with the same compiler and flags.
The suite records its digest and interleaves process trials. Published
reports contain measurements, verification summaries and digests. The
external archives and peer source trees stay outside the repository.
