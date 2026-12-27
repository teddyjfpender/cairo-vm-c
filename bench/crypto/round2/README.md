# Public EC and hash workloads, round two

On [the updated host](https://github.com/teddyjfpender/cairo-vm-c/pull/12),
a single valid ECDSA builtin instance took 58 μs and a 128-block SHA-256
worker call took 41 μs. The paired speedups were 4.68× and 3.30×. The public
signature contract improved by 1.12×. **This draft does not pass
[#13](https://github.com/teddyjfpender/cairo-vm-c/issues/13).** The 2×
whole-block target, 2% per-case regression limit and full assurance
requirements remain open.

## Which code was tested

The host branch changed twice. Each row compares engines with the same
host interface. Use the first row for the PR as it stands. Other rows
isolate the stages of the experiment. Never compare absolute times
from different rows. Load varied substantially across logical CPUs.

| Label in data | Reference | Candidate | Paired samples per call case |
|---|---|---|---:|
| current | `b18014d` | `113f80e` | 19 |
| prefix, superseded | `b18014d` | `a86b271` | 15 |
| dictionary | `996f1a7` | `3714401` | 15 |
| integrated | `996f1a7` | `9cc4717` | 11 |
| original | `5db2d55` | `ee66c79` | 15 |
| previous | `3083bae` | `ee66c79` | 15 |

Linux x86-64, Intel Xeon Platinum 8573C guest, Clang 19.1.7. Each pair
uses identical build flags. Native timing builds use `-O3 -march=native
-DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512`. Hardware
paths are compile-time choices. Use a compatible CPU. This shared guest
was heavily contended. We retained all samples. A ratio is the median
of paired reference time divided by candidate time. A value below 1
means slower. Durations are separate medians, so dividing the displayed
times may give a different number. IQR spans the middle half of the ratios.

## Whole calls and programs

[Current pairs](latest.json) and [earlier pairs](calls.json) include the
library hashes and seeds. Timings in the middle columns use the current
comparison and cover the entire call or batch. The right columns are
both on the original host.

| Workload | Base → current | Speed | IQR | vs original base | vs round one |
|---|---:|---:|---:|---:|---:|
| Public Cairo signature contract | 171.93 → 155.44 µs | 1.12× | 1.04–1.21 | 0.98× | 1.03× |
| ECDSA builtin, valid | 272.97 → 58.44 µs | 4.68× | 4.19–5.15 | 3.99× | 1.01× |
| ECDSA builtin, 32 copies | 8.582 → 1.837 ms | 4.69× | 4.14–4.84 | 4.18× | 1.02× |
| SHA-256 worker, 1 block | 2.15 → 1.02 µs | 2.15× | 2.00–2.19 | 2.44× | 1.62× |
| SHA-256 worker, 128 chained | 137.13 → 41.19 µs | 3.30× | 2.98–3.47 | 2.95× | 1.16× |
| SHA-512 worker, 1 block | 2.31 → 1.33 µs | 1.73× | 1.69–1.95 | 2.00× | 1.39× |
| SHA-512 worker, 128 chained | 170.65 → 79.11 µs | 2.16× | 1.99–2.25 | 2.09× | 1.28× |
| BLAKE2s VM, 1,024 independent | 575.18 → 436.32 µs | 1.33× | 1.20–1.43 | 1.42× | 1.08× |
| BLAKE2s VM, 1,024 chained | 560.63 → 485.09 µs | 1.15× | 1.05–1.19 | 1.05× | 1.10× |

- [Public contracts](../../public/drive.c) time calls with a wall clock and
  compare the complete printed receipts. Other rows use CPU clocks.
- [ECDSA](../ecdsa_calls.c) times reset, signature registration, felt
  writes and validation on a prepared VM. The batch repeats a single
  public fixture. Wrong-message rejection measured 4.50× on the current base.
- [SHA](../sha_calls.c) includes arguments, the entire worker call,
  receipt and digest checks. Engine setup, compilation and one warmup are
  outside the timer.
- [BLAKE2s](../hash_calls.c) includes a fresh VM, inputs, execution, every
  output word, verification and teardown. A one-instruction program measured
  1.06×. Execution alone for 1,024 independent or chained steps measured
  3.02× and 1.46×. Those gains diminish once data transfer is included.

Two current call-suite medians fell outside the 2% limit. The arithmetic
contract measured 0.924× (IQR 0.810–0.988) and BLAKE2s compression
0.979× (0.935–1.139). A separate same-process BLAKE2s compression
control against the base measured 1.006× (0.957–1.075). The raw compression
result is inconclusive. The public hashes contract measured 1.023×
(0.915–1.102). Use the full report to see individual misses at each
stage, including the AVX2 SHA3-256 case at 16 KiB (0.975×).

A [60-pair public-only confirmation](confirmation.json) with the same
binaries found 1.084× for signature (IQR 1.022–1.117), 1.009× for
hashes (0.943–1.063) and 0.971× for arithmetic (0.919–1.036).
Arithmetic still missed the threshold at its median. These follow-up
pairs are reported separately from the first 19.

## What changed

- Generator EC_OP and ECDSA use immutable 8-bit rows. Each low digit
  has a list of comparisons for a full byte and a shorter list for a last
  partial byte. The entry state is S, the row base is B, the bit value is
  b and the sum of lower set bits is l. Equal x at this bit requires S
  to equal (b−l)B or −(b+l)B. Check both magnitudes even for a clear bit.
  The join checks its own gap. Any ambiguous sign or failed check goes
  back to the original walk. A form tag keeps old tables out of the new
  layout. The temporary powers and construction scratch are released.
- Pedersen table construction now stays in Montgomery form. The two
  signed-digit walks carry coordinates between them. The field path
  specializes conversion out of Montgomery form and overlaps ADX carries.
  Unoptimized debug builds use the C implementation. For field addition
  a nonzero low word of the sum can absorb the correction without
  borrowing. The zero case still propagates every borrow.
- The direct dispatch after append prefixes in `a86b271` was withdrawn.
  It cost 17,804,836 extra estimated VM instructions over the previous
  dictionary revision, all in `cvm_run_hinted`. The tuned Ubuntu recurrence
  case also missed CI by growing 0.46%. After removal and the field change
  [CI](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52047572595)
  measured 1.91% fewer recurrence instructions and 12.07% fewer signature
  instructions against its unchanged baseline.
- Reused workers inspect only variable builtin capacities, restore narrowed
  segments on clear and bind the current program before a calldata limit
  failure. Single-call receipts share the call's immutable counters. Nested
  records still aggregate. The host merge retains the new frame diagnostics.
- BLAKE2s checks four words at a time after validating tags. A consecutive
  digest can be forwarded only for an exact dependency on the last eight
  freshly appended words. All other dependencies, hints, budgets, stop
  addresses and faults end the prefix. Tracing retains individual steps.
  SHA span checks rescan failures in order for the first bad cell.
- BLAKE3 transposes full groups in registers, handles exact final groups
  and partial groups, and folds two parent levels in parallel. SHA3 and
  SHAKE share the Keccak shuffle and absorb little-endian tails directly.
  No new VM opcodes, hash syscalls, result caches or threads.

## Kernels and host byte APIs

[Primitive driver](../primitives.c). In the current comparison, generator
EC_OP measured 1.61×, full fresh-base EC_OP 1.07×, a 16-bit scalar 1.13×,
one 1.30× and zero 3.30×. SHA-256 block compression measured 16.16×
(IQR 15.37–16.65), SHA-512 3.03× and Keccak-f 1.77×. Worker timing above
includes the rest of the call.

The #12 bases lack the byte APIs. These are complete host digests with
32 output bytes. [Controls](../controls.c) alternate the libraries in
one process, check every output byte and use a thread CPU clock. The
first three columns compare the current native implementation with
round one (`3083bae`). The last two compare the current implementation
against its own build without `CVM_USE_SIMD`. This isolates the effect of
explicit vectorization. The compiler can still auto-vectorize.

| API | Native 32 B | Native 16 KiB | Native 1 MiB | vs scalar 16 KiB | vs scalar 1 MiB |
|---|---:|---:|---:|---:|---:|
| BLAKE3-256 | 1.00× | 5.43× | 1.37× | 7.38× | 6.69× |
| SHA3-256 | 1.12× | 1.14× | 1.13× | 1.75× | 1.75× |
| SHAKE128 | 1.15× | 1.13× | 1.11× | 1.75× | 1.74× |
| SHAKE256 | 1.15× | 1.12× | 1.13× | 1.74× | 1.76× |

[Current samples](latest-digests.json) contain 60 pairs per control.
Each library list names the before VM, before byte library, after VM and
after byte library by SHA-256. The AVX2 control uses `-march=x86-64-v3`
for the byte sources only. The BLAKE2s rows there still use native VMs.
BLAKE3 on AVX2 measured 4.55× at 16 KiB and 4.46× at 1 MiB. The current
native BLAKE3 IQR was 5.02–5.95× at 16 KiB against round one and
6.75–7.89× against scalar. [Earlier controls](digest-pairs.json) on the
original host saw a much noisier 20.06× against scalar (6.09–33.42×)
and 6.40× against round one (3.21–13.34×). The second measurement on
the current host is more stable.

## Whole blocks

Blocks 20,061,000 through 20,061,099 cover 374 transactions, 3,837
frames, 95 reverts, 28,468 syscalls and 4,113,856 Cairo steps. Each
engine advanced its own overlay with caches cleared per block.
[Replays](../window_pair.py) rotated execution order by block and pass.
Each compared steps, frames, transaction counts, cache counters, gas
prepayment data, journal and state deltas against the pinned evidence.
All matched. The first pass of each invocation also verified all 100
Patricia checkpoints for every engine. In the current eight pairs this
means two full root checks per engine.

| Current pair, 100 blocks | Reference median | Candidate median | Paired speed | IQR |
|---|---:|---:|---:|---:|
| Host wall | 27.777 s | 27.143 s | 1.012× | 0.995–1.066 |
| Host process CPU | 25.080 s | 24.945 s | 1.005× | 0.991–1.037 |
| Native VM CPU | 580.04 ms | 608.35 ms | 1.010× | 0.952–1.083 |

**Timing is inconclusive.** All three intervals span 1×. In particular
the median native duration increased even though the paired ratio was
slightly favorable. Four pairs ran on each of two logical CPUs. Native
paired medians were 0.974× and 1.049×. Host wall medians were 0.999× and
1.038×. All eight pairs are included. The machine was shared, with other
tests running. Host timing includes the Python block iterator, per-block
setup, callbacks, state changes and journal construction. Fixture and
process startup, cross-engine waits, outer evidence comparisons and
Patricia work are excluded. The [native clock](../../perseverance/results/window.md)
counts VM execution between callbacks, including builtin deduction and
non-syscall hints. Neither clock covers an entire node.

| [Raw replays](window.json) | Pairs | VM CPU | Host CPU | Host wall | Estimated VM instructions, change |
|---|---:|---:|---:|---:|---:|
| Current vs base | 8 | 1.010× | 1.005× | 1.012× | −5.728% |
| Withdrawn prefix vs base | 6 | 1.079× | 0.994× | 1.000× | −4.466% |
| Dictionary vs earlier base | 2 | 0.927× | 1.018× | 1.060× | −5.653% |
| Integrated vs earlier base | 2 | 0.922× | 1.017× | 1.048× | −5.653% |
| Pre-merge vs original base | 3 | 1.057× | 0.998× | 1.063× | −5.643% |
| Pre-merge vs round one | 3 | 0.960× | 1.008× | 1.028× | −2.168% |

The final two rows use one rotating three-engine replay. The original
data columns are base, round one and pre-merge round two. Other rows
are base then candidate. [Round one profile](../ic-candidate.json) is
labeled `d1bc989`, its last production change.

The [base](ic-tip-base.json) and [current](ic-final-head.json) profiles
estimate 1,499,238,813 and 1,413,359,344 VM instructions respectively
(364.44 → 343.56 per Cairo step). EC fell from 542.02 to 466.80 million,
accounting for 75.22 million of the 85.88 million saved. The CPU loop
remained at 408 million and the window contains no BLAKE2s. The
[profiler](../../live_instructions.py) counts instrumented Clang 19
assembly inside `cvm_run_hinted`, excluding callbacks, probes, padding,
PLT stubs and external code. These are estimates with `-O3 -march=native
-DCVM_USE_INT128`. The timing binaries additionally enable explicit
SIMD and a 512-bit vector width preference. No hardware retired-instruction counters were used.

## Resource budgets and validation

The default shared tables total 3,638,608 bytes (3.47 MiB). The curve
table grew from 283,464 to 737,288 bytes. Pedersen remains 2,901,320
bytes. In [40 alternating constructions](latest-setup.json) on the
current pair, combined median CPU time fell from 11.37 to 7.10 ms
(1.56×). The curve portion grew from 0.40 to 1.92 ms and Pedersen fell
from 10.97 to 4.68 ms. Construction includes allocation and excludes
free. This guest was highly variable. On another logical CPU the
superseded prefix build took 31.78 ms combined vs 46.59 ms for its base.
The earlier [integrated comparison](setup.json) took 32.13 vs 46.52 ms.
The issue's 15 ms limit refers to a laptop we could not measure. Current
native shared library `.text` grew from 195,815 to 226,214 bytes (+15.5%).
Per-worker touched memory and the judge's size budget remain unverified.

### Checks on the current production code

- [BLAKE replay](../blake_replay.c) against `b18014d` matched 200,000
  executions over 1,254,603 steps (seed 922890). Each of 50,000 ordinary
  and 50,000 chained cases runs with and without hints. Includes stops,
  budgets, partial writes, faults and worker reuse.
- 76,950 [control boundaries](../control_edges.py) matched single steps.
  [Worker reuse](../worker_reuse.c) passed 528 calls, including 264
  refusals over 132 class lifetimes. Both SHA widths passed all 168
  malformed-word checks and 168 immediate retries, including the first
  bad argument when several are malformed.
- [Python integer oracle](../ec_oracle.py) passed 2,019 EC_OP and
  1,813 FieldSqrt inputs. [Byte windows](../byte_windows.py) passed
  24,558 EC_OP inputs including 6,144 collisions. Both EC sets run with
  and without the base cache. [ECDSA](../ecdsa_oracle.py) passed the
  same 918 vectors on both engines. [Byte API and padded SHA-2 checks](../verify.py)
  compare with Python hashlib and the independent blake3 package.
- Field checks passed 19,332 pairs, 2,080 squares and 8,184 extra
  products in portable GCC and tuned GCC 13 and Clang 19 builds, with
  output aliasing. Z3 returned `unsat` on the [reduction check](../add_reduction.smt2).
  It shows that both cases of the four-limb reduction agree with one
  full-width conditional subtraction for every input word tuple. The
  handwritten model starts after addition. Its scope excludes C translation
  and the rest of the VM.
- GCC 14 `make check check-heap check-stack` and Clang 19 native
  SIMD `make sanitize` passed. ASan and UBSan ran with leak detection
  disabled. Under QEMU, static AArch64 GCC 14 builds with and without
  SIMD and 128-bit integers passed the EC, builtin, worker and syscall
  tests, malformed SHA checks, both SHA chain lengths and independent
  unaligned SHA3, SHAKE and BLAKE3 vectors up to about 64 KiB.

The pre-merge candidate also passed portable and native checks,
ASan/UBSan and an x86-64-v3 Memcheck run. No judge result, universal
C refinement proof, native Arm timing, full-node result or fresh signed
Ekubo swap series is claimed.

## Reproduction

Use Linux LP64, Python 3.11+, GCC, Clang 19, Z3 and the [public benchmark
prerequisites](../../public/). For the extended BLAKE3 checks install the
Python blake3 package in the test environment. From the PR checkout,
print all rows with `python3 -IB bench/crypto/round2/report.py`. The
report checks profile hashes, work totals, journals, binary identities and
root-check coverage, then summarizes the saved samples without fixtures.

Select available CPU numbers. Start with fresh worktrees. These commands
use the same drivers on each side of a comparison. Use the production revision
`113f80e` for the current candidate or its report-only successor.

```sh
set -e
git worktree add --detach ../current-base b18014d7e2fb613e0ca2625c5923a20403227cd0
git worktree add --detach ../prefix a86b271920c5139b08d1db5686f27952d4057917
git worktree add --detach ../after-dictionary 3714401c9835b0963c900a03a28c26954069128d
git worktree add --detach ../integrated 9cc4717f116b9f6d339d6d3235a89e4046bb624e
git worktree add --detach ../product 996f1a7196e34ca4612b5dea4c2f9de24745ef76
git worktree add --detach ../original 5db2d5579dc9936d88df6a20d764d1b29047d967
git worktree add --detach ../previous 3083bae9604820985fba8875b3506196662e803e
git worktree add --detach ../second ee66c79c73b8b33f9531a096bb600041acd1ee3b
flags="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
for tree in . ../current-base ../prefix ../after-dictionary ../integrated ../product ../original ../previous ../second; do
    make -j3 -C "$tree" CC=clang-19 CFLAGS="$flags" all \
        build/window-clock.so build/window-meter.so build/routes.so
done
for tree in . ../current-base ../prefix ../after-dictionary ../integrated ../product; do
    make -C "$tree" CC=clang-19 CFLAGS="$flags" build/frame.so
done
b=bench/crypto
taskset -c 0 python3 -IB "$b/measure.py" ../current-base --cc clang-19 \
    --pairs 19 --seed 852429 >build/current.json
taskset -c 0 python3 -IB "$b/measure.py" ../current-base --cc clang-19 \
    --drivers public --pairs 60 --seed 174103 >build/confirmation.json
taskset -c 6 python3 -IB "$b/measure.py" ../current-base --cc clang-19 \
    --candidate ../prefix --pairs 15 --seed 331831 >build/prefix.json
taskset -c 6 python3 -IB "$b/measure.py" ../product --cc clang-19 \
    --candidate ../after-dictionary --pairs 15 --seed 976245 >build/dictionary.json
taskset -c 6 python3 -IB "$b/measure.py" ../product --cc clang-19 \
    --candidate ../integrated --pairs 11 --seed 654229 >build/integrated.json

taskset -c 6 python3 -IB "../second/$b/measure.py" ../original \
    --cc clang-19 --pairs 15 --seed 425111 >build/original.json
taskset -c 6 python3 -IB "../second/$b/measure.py" ../previous \
    --cc clang-19 --baseline-digests --pairs 15 --seed 425111 >build/previous.json
taskset -c 0 python3 -IB "$b/table_setup.py" ../current-base/build/libcvm.so \
    build/libcvm.so --runs 40 >build/current-setup.json
taskset -c 6 python3 -IB "$b/table_setup.py" ../current-base/build/libcvm.so \
    ../prefix/build/libcvm.so --runs 40 >build/prefix-setup.json
taskset -c 6 python3 -IB "$b/table_setup.py" ../product/build/libcvm.so \
    ../integrated/build/libcvm.so --runs 40 >build/setup.json
taskset -c 6 python3 -IB "$b/table_setup.py" ../original/build/libcvm.so \
    ../previous/build/libcvm.so ../second/build/libcvm.so >build/setup-original.json
cc -O2 -std=c89 -pedantic-errors -Wall -Wextra -Werror -Isrc -Iinclude \
    "$b/blake_replay.c" -ldl -o build/blake-replay
for mode in '' chain; do
    build/blake-replay ../current-base/build/libcvm.so build/libcvm.so 50000 922890 $mode
done
for name in worker_reuse sha_calls; do
    clang-19 -std=c89 -O3 -pedantic-errors -Wall -Wextra -Werror -DCHECK_SHA_FAULTS \
        -Iinclude -Itests -Iexamples "$b/$name.c" tests/contract.c tests/shown.c \
        build/libcvm.a -o "build/$name"
done
build/worker_reuse
build/sha_calls 256
python3 -B "$b/verify.py" --blake3 --seed 63333
python3 -B "$b/byte_windows.py" build/libcvm.so
python3 -B "$b/ec_oracle.py" build/libcvm.so --seed 887766
python3 -B "$b/ecdsa_oracle.py" --seed 926655 \
    --baseline ../current-base/build/libcvm.so build/libcvm.so
python3 -IB "$b/control_edges.py"
python3 -IB tests/field.py
CC=clang-19 FIELD_FLAGS="$flags" python3 -IB tests/field.py
z3 "$b/add_reduction.smt2"   # expect unsat
```

For the two comparisons on the older host, run its own driver from
`../second/bench/crypto/` and its own copy of `bench/public/drive.c`.
In particular, the new public driver expects the new ABI fields. Use
the old BLAKE replay at [1629e00](https://github.com/teddyjfpender/cairo-vm-c/commit/1629e000537b15465aede89b02a5ae7bc342645f)
with seed 811189 on the original and second libraries. Its hint loader
admits unknown hints. The new loader rejects these before execution.

For the three same-process host controls run the following from the PR
checkout. The optional fourth argument substitutes just the candidate
byte API library.

```sh
clang-19 -O3 -Iinclude -std=c99 -pedantic-errors -Wall -Wextra -Werror \
    bench/crypto/controls.c -ldl -o build/controls
for tree in ../previous .; do
    (cd "$tree" && clang-19 -Iinclude -O3 -march=x86-64-v3 -DCVM_USE_SIMD \
        -DCVM_USE_INT128 -fPIC -shared -std=c89 -pedantic-errors -Wall -Wextra -Werror \
        src/blake3.c src/sha3.c src/keccak.c -o build/digests-v3.so)
done
(cd . && clang-19 -Iinclude -O3 -march=native -DCVM_USE_INT128 \
    -mprefer-vector-width=512 -fPIC -shared -std=c89 -pedantic-errors -Wall -Wextra \
    -Werror src/blake3.c src/sha3.c src/keccak.c -o build/digest-plain.so)
old=../previous/build
new=build
taskset -c 0 build/controls "$old/libcvm.so" "$old/libcvm.so" "$new/libcvm.so" >build/native.txt
taskset -c 0 build/controls ../current-base/build/libcvm.so "$new/digest-plain.so" \
    "$new/libcvm.so" >build/scalar.txt
taskset -c 0 build/controls "$old/libcvm.so" "$old/digests-v3.so" "$new/libcvm.so" \
    "$new/digests-v3.so" >build/avx2.txt
```

For the earlier digest controls replace the candidate (`.`, `build`) with
`../second` and its build directory, use `../original` in place of
`../current-base` for the compression control and select CPU 7.

For the 100 blocks use the [pinned local fixtures, constants and Patricia
oracle](../../perseverance/results/window.md#reproduce). No fixture contents
are distributed in this report. Use absolute paths for all three. The
unchanged profiler snapshots headers matching `*.h`. The new API also
requires `include/hint.def`, so its own include directory is supplied on
`CPATH` for both revisions. The copies of this file on the updated hosts share
SHA-256 `8772446cc7cc318d5e1c9ad595dea57a27148daf5acd5174b7cbb27d1519f331`.

```sh
for cpu in 0 1; do
    taskset -c "$cpu" python3 -IB bench/crypto/window_pair.py "$FIXTURES" "$CONSTANTS" \
        --baseline ../current-base --pairs 4 --oracle "$ORACLE" >"build/blocks-$cpu.jsonl"
done
for n in 2 4; do
    taskset -c 2 python3 -IB ../prefix/bench/crypto/window_pair.py "$FIXTURES" "$CONSTANTS" \
        --baseline ../current-base --pairs "$n" --oracle "$ORACLE" >"build/prefix-$n.jsonl"
done
taskset -c 8 python3 -IB ../integrated/bench/crypto/window_pair.py "$FIXTURES" "$CONSTANTS" \
    --baseline ../product --pairs 2 --oracle "$ORACLE" >build/integrated.jsonl
taskset -c 3 python3 -IB ../after-dictionary/bench/crypto/window_pair.py "$FIXTURES" "$CONSTANTS" \
    --baseline ../product --pairs 2 --oracle "$ORACLE" >build/dictionary.jsonl
(cd ../second && taskset -c 4 python3 -IB bench/crypto/window_pair.py \
    "$FIXTURES" "$CONSTANTS" --baseline ../original --previous ../previous \
    --pairs 3 --oracle "$ORACLE") >build/blocks-original.jsonl
for tree in ../current-base . ../prefix ../product ../integrated ../after-dictionary ../second; do
    sha=$(git -C "$tree" rev-parse HEAD)
    case "$tree" in
        .) cpu=7; sha=113f80e8bde1c5a8d08d9403a9a1a1ec85e56ea1 ;;
        ../prefix) cpu=7 ;;
        ../current-base) cpu=1 ;;
        ../after-dictionary) cpu=2 ;;
        *) cpu=5 ;;
    esac
    CPATH="$(realpath "$tree/include")" python3 -IB bench/live_instructions.py \
        window --cpu "$cpu" --source "$tree" --commit "$sha" --fixtures "$FIXTURES" \
        --constants "$CONSTANTS" --json "build/ic-$sha.json"
done
```
