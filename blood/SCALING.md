# Combined Blood VM and Blockifier measurements

The [raw samples](results/arm64) cover the Blood worker, the C worker from
PR #48, and Rust. Blood had a lower median than Perseverance in all 96
CPU comparisons and beat the quickest available C configuration in 78.
**C still leads the complete modern window.** The slower mixed blocks
outweigh Blood's lead on all 31 single-transaction blocks.

## Execution time

Median milliseconds for the whole workload on an Apple M5 Max.

| Workload | Blood | C | Rust |
| --- | ---: | ---: | ---: |
| Genesis, 100 blocks, 1,588 transactions | 57.928 | 228.270 | 400.198 |
| Modern, 31 single-transaction blocks | 5.303 | 7.176 | 21.152 |
| Modern, 69 mixed blocks, 343 transactions | 180.619 | 167.982 | 754.290 |
| Modern, all 100 blocks, 374 transactions | 185.922 | 175.158 | 775.442 |
| Modern, all 100, repeated per height | 133.038 | 112.347 | 649.218 |
| Signed, 3 transactions | 0.406 | 2.542 | 5.271 |
| Signed, 128 transactions | 12.874 | 18.301 | 234.310 |
| Signed, 128 with wider storage access | 13.194 | 18.114 | 236.773 |
| Signed, 512 transactions | 50.636 | 66.895 | 950.427 |

The mainnet peer uses Perseverance at
`baafacf8c9a62832d825d9c4b7d08b05399e36e4`. The synthetic signed peer uses
upstream Rust Blockifier. Signed throughput rose from 7,389 to 10,112
transactions/s from 3 to 512 transactions. These are serial, bounded
workloads. They do not estimate throughput of a live node.

Modern results use the sum of timed execution at each height with
preloaded inputs and a checked parent. They exclude class decoding, JSON
transport and external commitment verification. Each of five first-pass
trials used fresh processes. The second trial was slow for every peer.
All five are included. The complete-window ranges were 182–354 ms for
Blood, 171–344 ms for C and 767–1,359 ms for Rust. Blood led at 61 of
100 heights by median but took 6.1% longer overall than C. Repeated
execution used one warmup and five measured rounds per height, with a
gap of 18.4%. Signed and historical results use six process groups with
three measured batches per group. Genesis also has one warmup per group.

## Continuous replay and memory

[Six alternating process runs](results/arm64/process.json) include
startup, reading the entire image, replay from a single parent, writing
every receipt and process exit. Every sample was checked against the same
outputs. These times have a different scope from the execution table.

| Worker | Median wall time | Median peak RSS |
| --- | ---: | ---: |
| Blood at `ce53a76` | 331.57 ms | 333.50 MiB |
| Combined worker | 259.98 ms | 166.52 MiB |

The process used 50.1% less peak memory and took 21.6% less time.
The new reader takes temporary line views into the input and decodes
hex directly into limbs. It avoids allocating a string per line and
a second image of decoded felts. Hint indices use 32 bits under the
100,000-entry limit. Full-felt maps replace scans for address openings
and nonces. The loader computes one previous-sender index per envelope.
Execution still checks nonce progression. The output remains staged
until the last transaction and end of input pass validation.

## CPU

Median ns/step on 1,000,004 steps, six measured samples. The large
[CPU comparison](results/arm64/large.json) uses the repository's C drivers.

| Workload | Blood fast | C fast | C ahead-of-time |
| --- | ---: | ---: | ---: |
| Add immediate | 2.95 | 3.39 | 3.53 |
| Fibonacci | 5.39 | 7.16 | 7.04 |
| Multiply | 20.56 | 23.58 | 24.02 |
| Recursive function | 15.35 | 19.35 | 21.14 |

The [return-only](results/arm64/cpu-return.json) and
[full-output](results/arm64/cpu-full.json) runs cover cold and reused VMs,
plain execution, tracing and supported proof layouts. Each has 48 cases
and five samples per case. The C compact worker participates where
supported. The comparison takes the lower of its median and regular C's
median for each case. Blood won 37/48 return-only and 41/48 full-output
cases. Warm immediate addition, some loop and padded mixed traces, and
compact C Fibonacci remain faster in C. There are also regressions
against the original Blood CPU worker, including short recursive calls.
The raw files include the earlier worker wherever its driver supports
the mode. Small timing differences on this shared host are noisy.

The VM reuses initialized trace storage while exposing only committed
rows. CASM execution stays inside a class until a hint, budget or program
boundary. Metering reconstructs every successful push's operands.
Failed guards retain the checked interpreter's prefix and fault order.

## Correctness and limits

* Both CPU engines matched strict v4 C on 2,128 cases and 118 proof trace
  programs. The [direct Lean comparison](lean_parity.py) matched final
  registers, stack bindings, fault status and every relocated pre-step row
  on 50 prefixes, 3,022 committed steps per mode. The oracle checkout was
  `0b99be80f6269e858e9c9daa995c80235947ed3e`.
* [Continuous replay](results/arm64/chain.json) matched 279 successes,
  95 paid reverts, 1,525 events and 4,113,856 VM steps. All 374 isolated
  transactions also matched. Both modes rejected seven malformed batches
  without output. Independent verifiers checked 100 modern and 100
  historical roots. No intermediate state updates fed continuous replay.
* The [formal checks](formal/README.md) discharged 119 local obligations
  and detected all 14 negative controls. These checks and finite comparisons
  leave whole-engine equivalence unproved. See the [profile](WINDOW.md#operating-envelope)
  and [embedding guide](rust/README.md) before using this in a host.

## Reproduction

Run these offline checks on the published measurements with Python 3.11+.
The second command intentionally exits 1 until every compared median
reaches parity. The current report lists 23 slower comparisons, including
overlapping cohorts and comparisons to both C configurations.

```sh
python3 -B blood/score.py blood/results/arm64
python3 -B blood/score.py blood/results/arm64 --require-parity
```

To rebuild, install Blood 0.0.25, Clang, Python, Z3 and Rust. The host
here used macOS arm64, the default Blood target, native Clang and Rust
flags and no CPU pinning. macOS reports RSS in bytes. The benchmark
converts to KiB before summarizing. Use `-march=native` in place of
`-mcpu=native` on x86. Set `CPU` only for an allowed Linux CPU.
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

```sh
export CAIRO_VM_C="$PWD" CVM="$PWD"
make -C blockifier -j8 all build/genesis.so
make -C blood cpu-peer peer stack-peers
export CARGO_TARGET_DIR="$PWD/build/window-target"
export PEERS="$CARGO_TARGET_DIR/release"
python3 -B blood/stack/genesis/perseverance/build.py "$PERSEVERANCE"
python3 -B blockifier/oracle/build.py --perseverance --bridge --fees "$PERSEVERANCE"
blood/bench-suite.sh build/blood-suite
```

To include the previous worker, set `BASELINE` to the absolute path of
a Blood executable built at `ce53a76` with the same compiler and flags.
The suite records its digest and interleaves process trials. Published
reports contain measurements, verification summaries and digests. The
external archives and peer source trees stay outside the repository.
