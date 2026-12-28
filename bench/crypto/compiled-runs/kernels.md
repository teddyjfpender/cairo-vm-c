# Checked kernels and prepared VM execution

The integrated run remains below 10× Perseverance. The largest repeatable gain
is in independent permutations. The actual block spends only a small share
of its time in the transaction hash loop.

## Block execution

[Integrated C](https://github.com/teddyjfpender/cairo-vm-c/commit/9edff6dbe3662e3474759845847a41a5645f9dc5)
contains the [VM](https://github.com/teddyjfpender/cairo-vm-c/commit/708c6dcf92109118e1f4c2bdd2dc9004001cda03)
and the Blockifier hash scheduler. The previous C side uses VM
`6909ddf24ec320700d362d1dc2024dd1c0180ac5` and host
`dbc06afcbce7ee151e10b4ec411ab00ddb7636ae`. Both use the latter revision's
replay scripts. The Rust fork was Perseverance
`baafacf8c9a62832d825d9c4b7d08b05399e36e4` with its vendored Cairo VM 4.0.0.

This table measures **compact C receipts against full native Rust execution
information**. See the [separate full comparison](https://github.com/teddyjfpender/cairo-vm-c/blob/perf/compiled-runs-full-receipts/blockifier/oracle/full_receipts.md)
for equivalent output records and captures. The execution clocks exclude
class compilation, loading, verification of trie openings and block
commitments, persistence, networking, SNOS and proving.

| Window | Workers | C ms | Rust ms | Rust / C | Prior C / C | Middle half of pairs | Prior p95 / C p95 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 first | 1 | 270.64 | 1284.32 | 4.745× | 1.085× | 1.062–1.113× | 1.089× |
| 100 first | 4 | 292.25 | 1307.63 | 4.474× | 0.921× | 0.885–0.999× | 0.903× |
| 100 repeat | 1 | 264.79 | 1343.39 | 5.073× | 1.060× | 1.005–1.102× | 1.076× |
| 100 repeat | 4 | 297.15 | 1268.55 | 4.269× | 0.978× | 0.901–1.019× | 0.967× |
| 200 connected | 1 | 373.53 | 2008.29 | 5.377× | 1.023× | 1.004–1.077× | 1.049× |
| 200 connected | 4 | 454.00 | 2051.56 | 4.519× | 1.019× | 1.001–1.039× | 1.027× |

For batches of 4, 32 and 128 signed transfers, one in four a paid revert,
the ratios of the 11-round medians were
2.72×, 4.64× and 5.34× initially and
2.71×, 4.73× and 5.21× on repeat.

The 100-block window covers 20,061,000 through 20,061,099 with 75 classes,
279 successes, 95 paid reverts and 1,525 events. The connected window extends
that same start through 20,061,199 with 83 classes, 505 successes, 119 paid
reverts and 2,562 events. Each execution must pass the independent receipt,
state, commitment and root checks. Parallel Rust reads are audited against
serial execution. The connected serial runs also check migration.

Each Rust ratio divides medians of three fresh traversals. Each C comparison
uses seven interleaved pairs and the median ratio of complete traversals.
The p95 column uses nearest-rank block latencies. The middle half uses
inclusive quartiles. C comparisons and Rust comparisons use separate runs.
The four-worker results vary enough that a general parallel gain is unproven.

The shared host ran on an Intel Xeon Platinum 8573C with GCC 14.2 and Rust
1.101.0. CPU 5 was pinned for serial work and CPUs 2, 5, 6 and 7 for parallel
work. Both engines used default allocator settings and chained OS pricing.
The standalone and paired executables contained matching object hashes
for all 38 VM and 11 C Blockifier objects. The full-record executable
contained the same 38 VM objects. Diagnostic counters were absent from
every scored traversal.

## Where the faster kernel helps

The measurements below compare batched calls with repeated scalar calls
within the same build. These 12 alternating pairs per size were collected
before the final stack-copy edit. The hash kernels did not change.
The original fast table is used on both sides of each Pedersen pair.

| Work | Width | Median paired gain | Middle half |
| --- | ---: | ---: | ---: |
| Poseidon | 2 | 0.980× | 0.942–1.024× |
| Poseidon | 3 | 1.386× | 1.326–1.448× |
| Poseidon | 8 | 3.500× | 3.387–3.795× |
| Poseidon | 16 | 3.566× | 3.329–4.076× |
| Random Pedersen | 16 | 1.185× | 1.148–1.243× |
| Two 64-bit operands | 16 | 1.771× | 1.708–1.851× |
| Prepared left operand | 16 | 1.428× | 1.413–1.492× |
| Prepared left, 64-bit right | 16 | 2.350× | 2.143–2.355× |

The V3 scheduler looks ahead at most 16 entries along the worker's stride.
It caps signature and calldata lookahead at 256 words each. It schedules
independent fee, calldata and outer sponge work, preserving dependencies
and the transaction's original slot. The [diagnostic](../../../blockifier/oracle/hash_probe.c)
recomputed all hashes from the 100-block inputs with separate cold caches
for both schedules, checking every answer against direct hashing. It
prepared 343 of 374 transactions. Over 11 traversals the scalar and scheduled
CPU medians were 13.343 and 7.170 ms, with a median paired gain of 1.847×
(1.795–1.904×). The median difference is about 6 ms across 100 blocks.
These are separate diagnostic clocks and cannot be subtracted from a
particular traversal to predict an end-to-end gain.

## Step loop and arithmetic

The prepared class stores an operand selector and displacement per code
word for mixed append runs. The final fix resolves a literal address only
on an immediate instruction. An AP/FP hole test checks exactly which writes
and access marks survive an early stop. In 23 randomized process pairs
against the previous C VM, the copy loop gained 1.115× plain and 1.088×
metered. Mixed runs gained 1.099× and 1.110×. The interval controls were
0.992× and 1.009×. Versus the intermediate build, the plain copy fix
alone measured 1.265×. Processes ran on CPU 8 with seeds starting at 130001.
An additional 13 rounds checked full public contract output for each pair.
These targeted measurements were used for tuning. The following 11 fresh
pairs reran the wider public suite after selection.

| Public case | Xeon median | Xeon middle half | EPYC median | EPYC middle half |
| --- | ---: | ---: | ---: | ---: |
| `ec_op_full` | 1.169× | 1.116–1.314× | 1.175× | 1.170–1.180× |
| `pedersen_full` | 1.151× | 1.097–1.362× | 1.225× | 1.218–1.232× |
| `field_sqrt` | 1.026× | 0.957–1.112× | 1.183× | 1.179–1.189× |
| `ec_direct` | 1.068× | 1.027–1.223× | 1.067× | 1.066–1.078× |
| `ec_batch` | 1.113× | 0.998–1.203× | 1.115× | 1.114–1.133× |
| `poseidon_rows_3` | 1.415× | 1.364–1.616× | 1.555× | 1.535–1.567× |
| `poseidon_rows_8` | 1.014× | 0.943–1.104× | 0.995× | 0.982–1.008× |
| `contract_arithmetic` | 1.049× | 0.970–1.106× | 1.027× | 1.015–1.048× |
| `contract_dictionary` | 0.990× | 0.969–1.049× | 0.965× | 0.949–0.970× |
| `contract_hashes` | 1.016× | 0.767–1.130× | 1.099× | 1.095–1.120× |
| `contract_transfer` | 0.923× | 0.829–1.027× | 1.018× | 1.009–1.025× |
| `contract_signature` | 1.118× | 1.000–1.376× | 1.113× | 1.104–1.115× |
| `run_copies_plain` | 1.318× | 1.025–1.782× | 1.013× | 1.000–1.020× |
| `run_copies_meter` | 1.040× | 0.918–1.113× | 1.013× | 1.007–1.019× |
| `run_mixed_plain` | 1.043× | 0.770–1.125× | 0.984× | 0.979–0.987× |
| `run_mixed_meter` | 1.164× | 1.129–1.300× | 0.991× | 0.986–0.994× |
| `run_interval_plain` | 1.032× | 0.993–2.026× | 1.003× | 0.987–1.019× |
| `run_interval_meter` | 0.955× | 0.860–1.008× | 0.989× | 0.972–1.008× |

Across all 87 cases the slowest ratios were `felt_sub` (0.896×) on the Xeon
and `contract_dictionary` (0.965×) on the EPYC. The [second host](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52309807345/job/161777266791)
used an AMD EPYC 9V45 with native flags and the default memory backend.
Its fixed-host synthetic signed ledger regressed (0.926×). Instrumented
single-worker and four-worker profiles measured 0.985× and 1.012×.
These CI runs isolate the VM with the old host on both sides. They
exclude the integrated scheduler. CPU-specific performance varies.

## Assurance and scope

* The implementation retains portable scalar reference paths. Native builds
  inline existing x86-64 ADX/BMI2 multiply and square sequences into mixed
  additions. The clear-bit EC_OP update reuses the fourth power of Z.
  Candidate carry schedules failed to show a reliable wider gain, so the
  original assembly schedule stays in use. The IFMA implementation uses
  targeted intrinsics with runtime dispatch on supported generic Linux
  builds. These variable-time paths process public VM inputs.
* [Machine checks](../../../formal/README.md) cover the emitted SysV wrappers.
  For multiplication, squaring and their Montgomery forms, the checker
  proved 64 discarded flag values zero across two operand constraints.
  It checked the identities and rejected three carry mutations. The IFMA
  checker verified lane identities and bounds in 132 product and 118 square
  instructions and rejected two half-product substitutions. The result
  depends on the instruction models, the disassembler and caller bounds.
* The Lean audit checked 208 named theorems in 23 files. The host scheduler
  [proof](../../../blockifier/formal/Invoke.lean) depends on the permutation
  contract. The executable specification checks included 30,000 steps,
  15,000 grouped cases, 500 proof cases, 850 EC_OP inputs and 60 Pedersen
  inputs. The final step differential ran 663,472 cases and 1,808,964 steps.
  Complete C source refinement remains open.
* All 52 instruction limits passed under the existing 2% cross-compiler
  allowance. Stored counts were unchanged. Local portable Memcheck runs
  before the last copy edit reported zero errors and zero outstanding
  allocations for calls, EC, Poseidon, Pedersen and steps. After the copy
  edit, portable Memcheck reran 656,704 cases covering 1,798,726 steps
  with zero errors and zero bytes outstanding. See the
  [VM workflow](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52309807345)
  and [host workflow](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52309854837)
  for the code revisions.

## Reproduce

Run in this integrated checkout on Linux. The kernel proofs require
GNU objdump, GCC on x86-64 and libz3. For the Lean audit use the toolchain
in the repository. The instruction gate requires Valgrind.

```bash
set -eu
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -DCVM_USE_MMAP"
make -j4 all
make -j4 check
make check-kernels
make check-speed
make proof-tools TOOLS=lean
make check-formal-lean
make -C blockifier CVM="$PWD" -j4 mutations
make -C blockifier CVM="$PWD" proofs-hash
for name in poseidon pedersen; do
  cc $CFLAGS -std=c89 -pedantic-errors -Wall -Wextra -Werror -Iinclude \
    "bench/crypto/${name}_many.c" build/libcvm.a -o "build/$name-many"
  "build/$name-many" > "build/$name.csv"
done
python3 -B bench/crypto/compiled-runs/check_kernels.py
```

The [raw public pairs](kernels.json) include digests, timing order for the
width sweep, standalone timing samples and instruction counts. The offline
checker recomputes the tables' ratios. It cannot replace executing the tests.
For the public component suite, use a second worktree and the same flags.

```bash
git worktree add --detach ../prior-vm 6909ddf24ec320700d362d1dc2024dd1c0180ac5
make -j4 -C ../prior-vm all
python3 -IB bench/crypto/measure.py ../prior-vm --candidate . --pairs 11 \
  --baseline-digests --poseidon-tails --drivers append_calls curve_calls \
  field_calls pedersen_calls poseidon_rows primitives ecdsa_calls public
```

Replaying the block measurements requires the trusted Cairo VM Lean oracle
fixtures and the local fork. The oracle's `tools/oracle/cvm_runs/compare.sh`
selects these exact revisions with `CVM_PROFILE=kernels`. The raw block
samples remain with the fixture archive.
