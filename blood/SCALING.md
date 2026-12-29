# Blood VM and Blockifier measurements

## 0.2.0-alpha.2

The latest [35 measurement files](results/alpha2-arm64) use the worker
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

## 0.2.0-alpha.1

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

Run these offline checks on the latest measurements with Python 3.11+.
The second command intentionally exits 1 until every compared median
reaches parity. The current report lists 31 slower comparisons, including
overlapping cohorts and comparisons to both C configurations.

```sh
python3 -B blood/score.py blood/results/alpha2-arm64 --require-scale
python3 -B blood/score.py blood/results/alpha2-arm64 --require-scale --require-parity
```

For alpha.1, substitute `blood/results/arm64` above and use the
combined checkout at `f9c5179` for the rebuild.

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
