# Public VM, curve and hash experiments, round three

The complete SHA-256 worker took **71.3 µs for 128 chained blocks**, down
from 221.2 µs. The paired speedup was 3.40×. Compression alone improved
17.48×. A 1,024-instruction BLAKE2s program improved 1.27× with independent
blocks and 1.09× with a chain. Valid ECDSA verification improved 4.62× on
a prepared VM.

Across 100 consecutive Starknet blocks the instrumented estimate fell by
**6.23%**. The block timings are below. The 2× block goal of
[#13](https://github.com/teddyjfpender/cairo-vm-c/issues/13) is still open.

[Reproduction instructions](reproduce.md) · [Raw data](data/) ·
[Print every case and its IQR](report.py) · [Previous effort](../round2/README.md)

## Compared revisions

| Label | Commit | Role |
|---|---|---|
| main | `c977953` | Main after the worker API landed in #12 |
| before | `252001b` | Round two kernels integrated with that same host |
| stage | `8195d3e` | Updated kernels and short arithmetic before the hint follow-up |
| release | `184cfb1` | Candidate with the hint follow-up and batched SHA3 and SHAKE |

“Release” identifies the measured configuration. This PR is a draft.
The next commit `dc3652f` extends only the malformed-packet tests.
The [strict instruction run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52084123939)
on that commit passed with the original reference counts and tolerances.

All ratios are medians of paired reference time divided by candidate time.
The two durations in a row are separate medians. IQR is the middle half
of the ratios. Each pair alternates the first binary, or rotates its
position by block and pass for the window. Every observation is included.
These are repeat measurements in one heavily shared x86-64 Linux guest,
with substantial contention. IQR describes sample spread.
Keep the instruction profiles, CPU clocks and host wall times separate.

## Public calls and VM runs

[31 pairs](data/release-call.json) at each size, main against release.
Native builds used Clang 19.1.7 with `-O3 -march=native -DCVM_USE_INT128
-DCVM_USE_SIMD -mprefer-vector-width=512`. This CPU has AVX-512 and SHA
extensions. The hot paths are compile-time choices. A portable build
keeps the scalar fallbacks. All data is public. The code is variable time.

| Case | Main µs | Release µs | Paired speed | IQR |
|---|---:|---:|---:|---:|
| SHA-256, one block | 4.09 | 2.04 | 1.99× | 1.79–2.18 |
| SHA-256, 128 chained blocks | 221.18 | 71.31 | 3.40× | 2.95–4.12 |
| SHA-512, one block | 4.45 | 2.50 | 1.81× | 1.62–1.96 |
| SHA-512, 128 chained blocks | 278.37 | 126.69 | 2.12× | 1.97–2.73 |
| BLAKE2s, one instruction | 1.51 | 1.38 | 1.13× | 1.02–1.21 |
| BLAKE2s, 1,024 independent | 984.72 | 750.84 | 1.27× | 1.14–1.41 |
| BLAKE2s, 1,024 chained | 838.75 | 723.59 | 1.09× | 0.93–1.37 |
| ECDSA, valid | 459.55 | 97.78 | 4.62× | 4.28–5.62 |
| ECDSA, 32 copies | 15,303.00 | 3,031.00 | 4.83× | 4.03–6.02 |

- [SHA](../sha_calls.c) includes the worker call, input transfer, receipt,
  gas, steps, syscall usage and digest verification. Compilation, engine
  creation, input generation and one warm-up are outside the clock.
- [BLAKE2s](../hash_calls.c) creates and frees a VM for every repetition,
  writes its inputs, executes, reads all words and checks them. For 1,024
  instructions, execution alone measured 2.15× independent and 1.54×
  chained. Input writes and readback limit the full-program gain.
- [ECDSA](../ecdsa_calls.c) includes reset, signature registration, writes
  and validation. The 32-instance case repeats a public fixture.
  [Primitive measurements](../primitives.c) found 1.26× for full-width
  EC_OP, 1.35× for the generator, 3.50× for SHA-512 compression and 2.16×
  for the raw Keccak permutation. These are CPU-clock measurements.

### Arithmetic and regression checks

The [public driver](../../public/drive.c) checks complete printed receipts
before comparing wall times. Its 100-pair confirmation uses the same
libraries and inputs as the primary suite. Columns three and four report
the independent [confirmation](data/release-public.json). The final two
columns show instruction changes in GitHub's GCC builds, measured against
the repository's own baseline. Negative numbers mean fewer instructions.

| Contract | 31 pairs | 100 pairs | IQR, 100 pairs | Portable | Tuned |
|---|---:|---:|---:|---:|---:|
| Arithmetic | 1.040× | 1.021× | 0.699–1.478 | -1.88% | -1.71% |
| Hashes | 1.119× | 0.945× | 0.649–1.463 | -1.54% | -5.96% |
| Signature | 1.163× | 1.032× | 0.769–1.475 | -10.08% | -15.02% |
| Dictionary | 1.121× | 1.069× | 0.792–1.384 | -2.07% | -3.23% |
| Transfer | 1.096× | 1.089× | 0.725–1.426 | -1.63% | -4.59% |

The [previous arithmetic confirmation](../round2/README.md) was 0.971×
on an older host. Here the 31- and 100-pair medians both clear 0.98×.
The 100-pair hashes median misses it. The hashes contract exercises
Pedersen and Poseidon. It does not use the byte APIs.

To check the large wall-time spread, [a separate observer](contract_pairs.py)
keeps the same public binaries running and alternates each case between
them. It compares full receipts before and after the run. Each row is 64
additional pairs. Wall time comes from the existing driver. The process
CPU clock also includes one warm-up and handling the time request.
Both clocks are normalized by their own call counts.

| Public contract | [CPU 0](data/confirm-0.json) wall | CPU 0 process | [CPU 6](data/confirm-6.json) wall | CPU 6 process |
|---|---:|---:|---:|---:|
| Arithmetic | 1.118× | 1.049× | 1.022× | 1.045× |
| Hashes | 1.039× | 1.028× | 1.022× | 0.995× |

These measurements support a reduction in arithmetic work. The hash
contract uses fewer instructions, but the time measurements do not
establish a reliable latency change. The slower run remains in the data.

The first run of the strict instruction check on `8195d3e` identified
+0.19% in the hinted loop and +0.16% in the syscall loop. The hint plan
already guarantees a nonempty interval for OP_HINT. Enter that interval
directly and check for direct assertions only in the unhinted case.
The tuned loops now differ by 11 and 10 instructions out of 2.70M and
3.14M, below the 0.1% limit. The portable loops used 2.60% and 2.24% fewer.

[Earlier stage, 31 pairs](data/stage-call.json) and [100 pairs](data/stage-public.json)
are retained separately. The stage arithmetic confirmation was 1.034×,
with IQR 0.878–1.310. In the first stage suite, 1,024 BLAKE2s felt pairs
measured 0.971×. A 60-pair same-process control measured 1.000× and
the release suite measured 1.054×. This is an uncertain throughput result.

## Hash size and batching

Four AVX-512 quarters can carry four independent BLAKE2s compressions
without filling a wide transposed batch. At the end of a group the
implementation packs surviving streams, retaining both their chaining
states and their original output indices. The VM interleaves private
compression scratch with reads and publishes only the validated prefix.
The dependent chain always consumes the preceding digest.

The [13-width sweep](data/sizes-main.json) compares main to stage using
25 pairs per width. The [same sweep against before](data/sizes-round2.json)
isolates this round. Entries are paired speedups over main.

| Messages | Felt pairs | Mixed lengths | Independent program | Execution only |
|---:|---:|---:|---:|---:|
| 2 | 1.56× | 1.14× | 1.13× | 1.33× |
| 3 | 2.25× | 1.46× | 1.22× | 1.83× |
| 4 | 2.96× | 1.69× | 1.25× | 2.01× |
| 8 | 3.58× | 2.26× | 1.29× | 2.21× |
| 16 | 1.06× | 2.71× | 1.36× | 3.29× |
| 32 | 1.04× | 1.96× | 1.39× | 3.42× |
| 1024 | 1.07× | 1.00× | 1.33× | 2.56× |

The sweep includes slower rows. Mixed single messages and 17 felt pairs
measured 0.941× and 0.958× against main. Against before, individual
medians below 0.98× were independent widths 1 and 8, execution alone at
6 and 8, and mixed widths 1 and 1,024. See the paired data for their spread.

### Byte API comparisons

Main does not have these byte APIs. The first three columns compare the
stage implementation to the previous kernels on the same host, using
[60 same-process pairs](data/controls.json). The last two columns use
the same candidate against [a build without explicit SIMD](data/scalar.json).
The compiler was free to auto-vectorize. SHAKE produces 32 bytes here.
The new many-message API is measured separately.

| Algorithm | 32 B | 3 KiB | 1 MiB | vs scalar 16 KiB | vs scalar 1 MiB |
|---|---:|---:|---:|---:|---:|
| BLAKE3-256 | 1.05× | 2.15× | 0.96× | 7.57× | 6.57× |
| SHA3-256 | 1.15× | 1.16× | 1.15× | 2.00× | 2.04× |
| SHAKE128 | 1.14× | 1.16× | 1.16× | 2.06× | 2.06× |
| SHAKE256 | 1.19× | 1.14× | 1.14× | 2.08× | 2.08× |

BLAKE3 at 3 KiB improved 2.15× (IQR 1.94–2.26). At 1 MiB the
median was 0.961× (0.787–1.189) compared with the previous kernels.
The results do not establish an incremental gain for large BLAKE3.

### Eight independent messages

The equal-length [batch API](../../../include/digest.h) maps eight
Keccak states to vector lanes. Each input is completely absorbed before
the first output store. An output may overlap its own input. Results
must be disjoint from the pointer arrays and other messages. Tails of
fewer than eight messages use the existing single-message path. These
operations add no VM opcodes or syscalls.

Each comparison uses eight calls to the optimized one-shot function
against one batch of eight on the same inputs. [Clang](data/batch-clang.json)
and [GCC](data/batch-gcc.json) each ran 51 alternating pairs. Columns
give speedup for Clang 19.1.7 and GCC 14.2, respectively.

| Algorithm | 32 B in | 4 KiB in | 1 MiB in | 32 B in, 4 KiB out |
|---|---:|---:|---:|---:|
| SHA3-256 | 5.05× / 5.22× | 5.19× / 5.13× | 4.85× / 4.72× | — |
| SHAKE128 | 5.04× / 5.18× | 4.92× / 5.15× | 4.34× / 4.72× | 5.13× / 4.53× |
| SHAKE256 | 5.21× / 5.12× | 5.29× / 5.12× | 4.86× / 4.74× | 5.43× / 5.20× |

## Whole-block replay

Blocks 20,061,000 through 20,061,099 contain 374 transactions, 3,837
frames, 95 reverts, 28,468 syscalls and 4,113,856 Cairo steps. Each
[worker](../window_pair.py) independently advances the overlay, clearing
its cache at each block. Each pass compares counts, cache data, the
journal and state deltas with the pinned evidence. The first pass of
each comparison checks all 100 Patricia checkpoints on both sides.
Oracle checks and interprocess waits are outside the clock.

| Main vs release, 100 blocks | Main | Release | Paired speed | IQR |
|---|---:|---:|---:|---:|
| Native VM CPU | 0.764 s | 0.659 s | 1.020× | 0.915–1.054 |
| Host process CPU | 36.502 s | 34.565 s | 0.970× | 0.949–0.991 |
| Host wall | 51.128 s | 43.996 s | 1.006× | 0.984–1.057 |

[Six release pairs](data/window-release.json) include three on logical
CPU 5 and three on CPU 0. Native VM paired medians were 1.049× and
0.992× respectively. Host wall medians were 1.068× and 0.983×.
The combined result does not establish a reliable elapsed-time win.
The host process CPU ratio was below 0.98×. Host work includes the Python
block iterator, which dominates this workload. Single-core median host
wall time varied by more than a factor of three across the two runs.

The [six earlier stage pairs](data/window-stage.json) on CPU 2 measured
1.033× native, 1.000× host CPU and 1.025× host wall. The two profiles
have different instruction counts and are reported separately.

[Main](data/ic-main.json), [stage](data/ic-stage.json) and
[release](data/ic-release.json) profiles count an estimated 1,499,121,263,
1,393,822,315 and 1,405,717,345 VM instructions respectively. The
instrumented scope is the VM inside cvm_run_hinted with syscall callbacks,
probes, padding and external code excluded. The profile has its own fixed
compiler flags without explicit SIMD. None of the named SHA-2, BLAKE or
Keccak functions contributed to this count. The reduction comes largely
from curve and field work. For instance ec.fe_mul fell from 271.8M to
231.5M instructions while cpu.cvm_run_hinted itself rose from 250.5M to
265.1M. Digest microbenchmarks cannot predict block latency here.

## Correctness and scope

- Native Clang passed `check`, `check-heap`, `check-stack`, ASan and UBSan.
  The Rust bindings and the stored report checks passed. All 83 planted
  faults were detected. Reuse tests exercised 528 calls across 132 class
  lifetimes, including 264 refusals.
- [Arithmetic](corrections.smt2) has three unsatisfiable counterexample
  queries covering the two correction tails and the exact short sum.
  [The C helpers](limbs.py) also matched independent Python integers on
  33,072 additions, 31,152 subtractions and 10,384 tidies, including aliases.
  The bit-vector models cover formulas. They are not C refinement proofs.
- Two [differential BLAKE2s modes](../blake_replay.c) at seed 3983129
  compared 400,000 runs with main. [Stream tests](blake_tails.py) checked
  3,844 batches against hashlib. [Control checks](../control_edges.py)
  compared 76,950 boundaries with individual steps.
- SHA checks inject out-of-range words at every position and test recovery
  on the same worker. A further 12 packets exercise both argument positions
  and precedence for SHA-256, SHA-512 and both point-addition calls.
- [One-shot](digest_edges.py) and [batch](many.py) tests use protected
  pages, overlaps and independent hashlib and blake3 outputs. The batch
  tests checked 13,821 results per build. EC checks include 2,025 EC_OP
  inputs with and without cache, 1,338 collisions, 1,813 FieldSqrt inputs
  and 918 signature vectors on each side. The separate generator-window
  check covered 24,558 EC_OP inputs, including 6,144 collisions.
- [#18](https://github.com/teddyjfpender/cairo-vm-c/pull/18) submits just one
  field correction idea to the draft #16 judge. It has its own prediction,
  attempted result and one research log. Its checks apply to that patch.
  This integration also includes public headers, tests and measurement code
  outside the narrow judge format. No test allowance or baseline was raised.
