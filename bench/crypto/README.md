# Stark curve and hash experiments

**[Prepared runs and server crypto](compiled-runs/README.md)** compares
this branch with VM #36 on a pinned Blockifier host. It includes a public
Rust comparison, remaining performance gaps and reproduction commands.

[Round three against main](round3/README.md) contains the preceding results. [Round two](round2/README.md)
used the earlier host branch. The rest of this page records the first
round at [3083bae](https://github.com/teddyjfpender/cairo-vm-c/commit/3083bae9604820985fba8875b3506196662e803e).
Run its commands from that checkout.

## First round

This is an exploratory comparison against [5db2d55](https://github.com/teddyjfpender/cairo-vm-c/commit/5db2d5579dc9936d88df6a20d764d1b29047d967)
from #12, the host interface that supplies both SHA syscalls. The last change
to the measured library is [d1bc989](https://github.com/teddyjfpender/cairo-vm-c/commit/d1bc989666fe17e8e398ef8a33e283d21896d418).
The results **do not pass the acceptance criteria of #13**. The combined
judge is unavailable, timing regressions exceed 2% in several workloads and
the full window is far from the 2× target. This change leaves existing
tests, proofs, models and benchmark baselines intact.

## What changes

- **EC_OP** keeps the per-bit x-coordinate comparison, even when the bit
  is clear. Dense walks share a Jacobian denominator. Sparse walks keep
  independent denominators. The generator path deduplicates the original
  comparisons in each 4-bit window. The paths for zero and one still
  check both points and preserve cache accounting.
- **FieldSqrt and ECDSA** reuse the existing square-root and generator
  tables. Validation covers both public-key signs and has a complete
  group-law fallback for exceptional additions. Tables built in another
  field representation are ignored. These routines process public VM
  inputs and make no constant-time guarantee for secret material.
- **BLAKE2s** checks and packs operands in order. SIMD batching needs a
  validated prefix with all inputs already present and consecutive
  writes beyond the used extent of a plain segment. Hints, stop addresses,
  budgets, dependencies and malformed inputs bound the prefix. The next
  instruction runs with the committed state. Tracing and assigned replay
  retain single steps. Independent host messages can refill free lanes.
- **SHA-2** uses width-specific C compression and, when explicitly built
  for it, SHA-NI for SHA-256. The ABI, word order and gas costs are unchanged.
- **Byte hashes** in [digest.h](../../include/digest.h) are host APIs.
  BLAKE3-256 uses a bounded tree stack and parallel complete chunks.
  SHA3-256 and SHAKE128/256 share the Keccak permutation with the VM.
  No new syscall, VM instruction, library dependency or result cache was added.

## Measurements

The [raw samples](results.json) include every timed pair, library hashes,
flags and seeds. Run `python3 -IB bench/crypto/summary.py` to see all rows,
including failing calls, controls, interquartile ranges and slower cases.
Each pair is [baseline ns, candidate ns]. A null baseline means no API.
Times shown here are independent medians. Speed is the **median of the
within-pair ratios** of baseline to candidate. It can differ from the
ratio of the displayed medians. A ratio below 1 is slower.

Linux x86-64, shared Intel Xeon Platinum 8573C guest, Clang 19.1.7.
The SIMD build used `-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD
-mprefer-vector-width=512`. The standard build used the repository profiler's
`-O3 -march=native -DCVM_USE_INT128`. The portable build used `-O3`.
Both revisions used identical flags in each run. SIMD is a compile-time
choice. Deploy a native binary only on a compatible CPU.

### Whole calls and programs

15 alternating pairs on CPU 6 with the SIMD build. CPU times except for
the public contract driver, which uses monotonic wall time. The second
table separates the cost of individual kernels from the cost at the API.

| Workload | Baseline | Candidate | Paired speed |
|---|---:|---:|---:|
| SHA-256 worker, one block | 3.745 µs | 2.252 µs | 1.72× |
| SHA-256 worker, 128 chained blocks | 264.88 µs | 86.15 µs | 3.32× |
| SHA-512 worker, one block | 4.072 µs | 2.841 µs | 1.43× |
| SHA-512 worker, 128 chained blocks | 331.58 µs | 159.00 µs | 2.01× |
| ECDSA builtin, one valid signature | 569.88 µs | 127.31 µs | 4.60× |
| ECDSA builtin, 32 copies | 16.99 ms | 4.26 ms | 4.26× |
| ECDSA builtin, wrong message | 582.28 µs | 140.84 µs | 4.01× |
| ECDSA builtin, valid without a curve table | 540.41 µs | 303.22 µs | 1.85× |
| Public Cairo signature contract | 367.15 µs | 334.89 µs | 1.18× |
| BLAKE2s program, one instruction | 1.664 µs | 1.670 µs | 1.06× |
| BLAKE2s program, 1,024 independent | 1.229 ms | 0.979 ms | 1.27× |
| BLAKE2s program, 1,024 chained | 1.154 ms | 0.954 ms | 1.20× |

- [SHA](sha_calls.c) times arguments, the complete worker call and
  checking the final eight words, status, gas, step and syscall counts.
  Each case compiles a contract and warms up once outside the timer.
- [ECDSA](ecdsa_calls.c) includes reset, signature registration, memory
  writes and validation on a prepared VM. The batch uses 32 copies of
  one public fixture. It measures neither distinct traders nor 32 full
  transactions. The separate public contract uses the unchanged
  [Cairo benchmark](../public/drive.c) and compares the printed receipts.
- [BLAKE2s](hash_calls.c) creates a fresh VM, transfers inputs, executes,
  reads back **all** words, checks them and tears down. Expected outputs
  are calculated outside the timer. Execution alone on 1,024 independent
  instructions improved 3.32×, compared with 1.12× on the dependent chain.

### Kernel and host controls

| Operation | Baseline | Candidate | Paired speed |
|---|---:|---:|---:|
| SHA-256 compression | 1,627 ns | 119 ns | 14.27× |
| SHA-512 compression | 2,010 ns | 668 ns | 2.90× |
| Keccak-f[1600] | 1,264 ns | 790 ns | 1.61× |
| EC_OP, zero multiplier | 767 ns | 251 ns | 3.08× |
| EC_OP, one | 3.68 µs | 2.83 µs | 1.33× |
| EC_OP, 16 bits | 10.45 µs | 9.04 µs | 1.27× |
| EC_OP, full random multiplier | 109.84 µs | 109.72 µs | 1.05× |
| EC_OP, generator | 29.71 µs | 25.73 µs | 1.11× |
| BLAKE2s, 15 felt pairs | 4.047 µs | 0.735 µs | 5.66× |
| BLAKE2s, 16 uneven messages | 340.82 µs | 105.03 µs | 3.06× |
| BLAKE2s, 1,024 pairs | 47.63 µs | 46.28 µs | **0.91×** |
| BLAKE2s compression | 200 ns | 209 ns | **0.95×** |

[primitives.c](primitives.c) checks EC outputs against the simple walk
and uses 64 inputs per group with the per-base cache disabled. The digest
controls consume outputs and compare checksums across builds. The full
vector comparisons run separately. The last two BLAKE2s rows missed the
regression target. A second experiment, [controls.c](controls.c), alternated
shared libraries inside one process for 60 trials and compared the entire
output. It measured 1.05× and 1.00× respectively, with wide dispersion.
Both measurements are retained. The change in sign prevents a reliable
claim at the 2% level.

### New byte-hash APIs

The base has none of these functions. The following 60 pairs compare this
candidate with and without `CVM_USE_SIMD`, keeping other compiler options
fixed. Times are for complete one-shot digests with 32 bytes of output.

| Digest | 32 B without → with SIMD | Speed | 1 MiB without → with SIMD | Speed |
|---|---:|---:|---:|---:|
| BLAKE3-256 | 146 → 100 ns | 1.55× | 2.943 → 0.493 ms | 5.38× |
| SHA3-256 | 1,034 → 643 ns | 1.65× | 7.884 → 4.820 ms | 1.58× |
| SHAKE128 | 983 → 632 ns | 1.46× | 6.794 → 3.743 ms | 1.77× |
| SHAKE256 | 1,043 → 620 ns | 1.67× | 8.158 → 5.173 ms | 1.54× |

### Portability and slower cases

The other two builds ran 11 pairs each, with the same tools and seed.
Comparisons are within each build only. Substantial variation on this
shared machine affects both CPU and wall clocks.

| Paired speed | Portable | Standard | SIMD |
|---|---:|---:|---:|
| ECDSA validation | 1.91× | 4.21× | 4.60× |
| 32 ECDSA validations | 2.02× | 4.06× | 4.26× |
| Public signature contract | 1.10× | 1.09× | 1.18× |
| SHA-256 worker, 128 blocks | 1.81× | 1.68× | 3.32× |
| SHA-512 worker, 128 blocks | 1.84× | 1.73× | 2.01× |
| Independent BLAKE2s program, 1,024 | 1.05× | 1.19× | 1.27× |
| Chained BLAKE2s program, 1,024 | 0.96× | 0.96× | 1.20× |

In the standard run the other median ratios below 1/1.02 were raw
BLAKE2s, the single BLAKE instruction program, chained execution alone,
2,000 felts, the generator walk and the dictionary contract. In the portable
run they were chained execution alone, invalid public keys, uneven messages,
the hash contract and the transfer contract. Some controls use the same
source on both sides. Run more pairs on quiet dedicated machines before
drawing conclusions about small differences.

### Mainnet window

[window_pair.py](window_pair.py) runs the existing live CASM host on
blocks 20,061,000 through 20,061,099. Each revision advances its own
overlay in a separate process pinned to CPU 4. The first process alternates
by height and pass. Each run checks the 100 archived journal digests,
prepayment digest, cache hits and misses, 374 transactions, 3,837 frames,
95 reverts, 28,468 syscalls and 4,113,856 steps. The first SIMD pair also
recomputes all 100 Patricia checkpoints with the pinned oracle on each
revision. All matched. This window contains no BLAKE2s instructions.

The native clock covers VM work between callbacks, with each child
counted once. Host wall time includes the Python block iterator, call
setup, callbacks, gas calculation and receipt checks. The timers exclude
process startup, archive loading, IPC waits, external digest comparisons
and Patricia checks. This measures the repository replay host, not a node.
The cache is the replay's original 512-pair cache cleared at each block.

| Build | Estimated VM instructions | Native CPU speed | Replay host CPU speed | Replay wall speed |
|---|---:|---:|---:|---:|
| Standard | 1,502,072,932 → 1,448,730,383 | 0.889× | 0.993× | 0.994× |
| SIMD | unmeasured | 0.962× | 0.950× | 0.947× |

Four paired passes per build. The median paired ratios imply about 12.4%
more native time on standard and 4.0% more on SIMD. End-to-end wall
time was about 0.7% and 5.6% longer respectively. SIMD native ratios
ranged from 0.93× to 1.08×. The timings do not establish a whole-window
speedup. Keep the separate budgets for VM and host work when interpreting
them.

The unchanged [instruction profiler](../live_instructions.md) checks
byte-identical reassembly before instrumentation. Its [baseline](ic-base.json)
and [candidate](ic-candidate.json) have the same execution journal and their
uninstrumented library hashes match the standard timing pair. The estimate
fell **3.55%**, from 365.13 to 352.16 instructions per step. The ec module
fell 10.26% (542.0M → 486.4M), curve rose 1.01% (221.3M → 223.5M) and cpu
changed by +0.01%. Inlining affects attribution. These are Clang assembly
estimates, excluding external routines, probes, alignment padding and
linker stubs. They are separate from hardware retirement and time.

### Assurance and remaining gates

- The [BLAKE replay](blake_replay.c) ran 50,000 programs twice for 100,000
  runs and 623,466 completed steps. All 18,961 successes and 81,039
  controlled errors matched on status, completed steps, registers, trace,
  compression count, segment lengths and memory, including reset and reuse.
- The independent [EC oracle](ec_oracle.py) checked 2,019 inputs, including
  1,334 collisions, with and without the base cache, plus 1,813 FieldSqrt
  inputs. The [signature oracle](ecdsa_oracle.py) checked 918 vectors across
  both revisions, including unmatched field table representations.
- The [hash checks](verify.py) compare complete, padded SHA-2 chains,
  SHA3 and variable-length SHAKE with Python hashlib, and BLAKE3 boundaries
  and random messages with the independent Python blake3 package. They
  include unaligned and overlapping buffers and output canaries.
- The repository checks, heap and stack checks, and public instruction
  guard passed locally. In matched GCC 14.2 Callgrind runs, signature
  instructions fell from 6,013,963 to 5,623,911 portable and 1,728,496 to
  1,577,547 tuned. The checked-in GCC 13 comparison is a different baseline.
  Clang ASan/UBSan and short wide fuzz runs for field, class, dictionaries,
  loading and relocation passed. LeakSanitizer was disabled under ptrace.
- GCC 14 AArch64 static binaries passed EC, syscall, builtin and nested
  call checks under QEMU, with and without the native options. SHA-2
  worker chains and byte digests also matched. This gives no ARM speed data.
- SIMD shared-library .text grew from 194,070 to 220,342 bytes (+13.5%).
  The table layouts and cache limits are unchanged. No measurement here
  certifies the full working-set or table-construction budgets. The new
  fast paths have differential evidence. Source-level equivalence proofs,
  the combined #13 judge, dedicated x86 and ARM measurements and independent
  signed-swap results remain outstanding.

## Reproduction

Use Linux x86-64, Python 3.11+, Make, Clang 19 and GCC. Select available
logical CPUs for taskset. Start in a checkout of the PR and use a fresh
directory for the baseline. The hash script's optional extended comparison
needs Python blake3 in the test environment only.

```sh
set -eu
git worktree add --detach ../reference 5db2d5579dc9936d88df6a20d764d1b29047d967
flags="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
for tree in ../reference .; do
    make -C "$tree" -j4 CC=clang-19 CFLAGS="$flags" all \
        build/window-clock.so build/window-meter.so build/routes.so
done
python3 -B bench/crypto/verify.py --seed 2896152943409850844 --blake3
python3 -B bench/crypto/ec_oracle.py build/libcvm.so --seed 842103
python3 -B bench/crypto/ecdsa_oracle.py --seed 231221 \
    --baseline ../reference/build/libcvm.so build/libcvm.so
cc -O2 -std=c89 -pedantic-errors -Wall -Wextra -Werror -Isrc -Iinclude \
    bench/crypto/blake_replay.c -ldl -o build/blake-replay
build/blake-replay ../reference/build/libcvm.so build/libcvm.so 50000 123
taskset -c 6 python3 -IB bench/crypto/measure.py ../reference --cc clang-19 \
    --pairs 15 --seed 419432 --drivers sha_calls ecdsa_calls hash_calls > build/calls.json
taskset -c 6 python3 -IB bench/crypto/measure.py ../reference --cc clang-19 \
    --pairs 15 --seed 419432 --drivers primitives public > build/more.json
clang-19 -Iinclude -O3 -march=native -DCVM_USE_INT128 -mprefer-vector-width=512 \
    -fPIC -shared -std=c89 -pedantic-errors -Wall -Wextra -Werror \
    src/blake3.c src/sha3.c src/keccak.c -o build/digest-plain.so
clang-19 -std=c99 -pedantic-errors -O3 -Wall -Wextra -Werror -Iinclude \
    bench/crypto/controls.c -ldl -o build/controls
taskset -c 6 build/controls ../reference/build/libcvm.so \
    build/digest-plain.so build/libcvm.so > build/controls.txt
```

For each other build, rebuild both trees with its flags and run
`measure.py` with 11 pairs, the same seed and no driver filter. To check
cross-build table handling, also pass a saved portable shared library
as an additional argument to both EC oracles. Run `make check check-heap
check-stack`, `make sanitize` and `make check-speed` in separate builds.
See [the public benchmark](../public/) for its prerequisites.

The live replay additionally requires access to the pinned archives,
constants and oracle in the [window instructions](../perseverance/results/window.md#reproduce).
Set FIXTURES, CONSTANTS and ORACLE to their local paths. The standard
replay used the same command without the optional root recheck.

```sh
taskset -c 4 python3 -IB bench/crypto/window_pair.py "$FIXTURES" "$CONSTANTS" \
    --baseline ../reference --pairs 4 --oracle "$ORACLE" > build/window.jsonl
python3 -IB bench/live_instructions.py window --cpu 5 --source ../reference \
    --commit 5db2d5579dc9936d88df6a20d764d1b29047d967 --fixtures "$FIXTURES" \
    --constants "$CONSTANTS" --json build/ic-base.json
python3 -IB bench/live_instructions.py window --cpu 5 --source . \
    --commit d1bc989666fe17e8e398ef8a33e283d21896d418 --fixtures "$FIXTURES" \
    --constants "$CONSTANTS" --json build/ic-candidate.json
```
