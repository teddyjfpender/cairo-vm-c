# Second round on the compiled-run branch

The [final revision](dispatch.md) supersedes these intermediate numbers
and corrects the instruction budget misses shown below.

**The 10× execution target was missed.** The 100-block replay measured
about 5× serially. The previous and current VMs also ran side by side.
Serial throughput improved 3–5%. Four-worker throughput fell 1–4% on
these mainnet windows. The median block p95 improved in each comparison.

| Input | Revision |
| --- | --- |
| Previous round | `fd3085ca7e131eb8c384b7cdbba7da0d4657b367` |
| Candidate | `34eaf41a1b092030621603568de928ec58a23689` |
| Unchanged Blockifier host | `dbc06afcbce7ee151e10b4ec411ab00ddb7636ae` |

## Matched execution on mainnet

| Window | Workers | C ms | Perseverance ms | Rust / C | Previous C / new C | Previous block p95 / new p95 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 initial | 1 | 304.79 | 1520.80 | 4.990× | 1.049× | 1.064× |
| 100 initial | 4 | 320.37 | 1521.85 | 4.750× | 0.973× | 1.036× |
| 100 repeat | 1 | 381.59 | 1929.76 | 5.057× | 1.031× | 1.021× |
| 100 repeat | 4 | 617.04 | 2281.51 | 3.697× | 0.961× | 1.057× |
| 200 connected | 1 | 687.75 | 3940.03 | 5.729× | 1.053× | 1.051× |
| 200 connected | 4 | 1076.49 | 4111.26 | 3.819× | 0.986× | 1.028× |

Each row uses three fresh paired traversals and the ratio of median
executor wall times. Both sides used the default allocator, native CPU
targeting, class streaming, equal worker counts and chained OS pricing.
The host was a shared Intel Xeon Platinum 8573C with GCC 14.2 and Rust
1.101.0. The first series overlapped other checks. The repeat ran after
they finished. Both are shown because absolute times and especially
parallel timings varied substantially. The 200-block window **includes**
the first 100. It is a separate stress test.

The last two columns come from seven additional direct C pairs per row.
The [paired driver](https://github.com/teddyjfpender/cairo-vm-c/blob/dbc06afcbce7ee151e10b4ec411ab00ddb7636ae/blockifier/oracle/paired.py)
alternated which build ran first at each height, then reversed the order
on the next traversal. It checked every receipt and state change. Each
column gives the median of seven ratios. A ratio below one means the
new build was slower. The direct C ratios cannot be multiplied into the
Rust comparison. The four-worker paired totals were variable, including
0.949× to 1.266× across seven connected comparisons.

The [window driver](https://github.com/teddyjfpender/cairo-vm-c/blob/dbc06afcbce7ee151e10b4ec411ab00ddb7636ae/blockifier/oracle/window.py)
verified the results against state openings, block commitments and roots
starting at 20,061,000. The first 100 blocks contained 279 successes,
95 paid reverts and 1,525 events. The full 200 contained 505 successes,
119 paid reverts and 2,562 events across 83 classes. Parallel runs audited
speculative reads. The connected serial runs checked migration. All 38
C object files in the standalone candidate VM matched the candidate
objects used by the paired build. Replaying these windows requires the
archived inputs and the Perseverance execution fork.

These are Blockifier execution clocks. C returns compact receipts and
Perseverance builds full execution information. The clocks exclude input
acquisition, independent checking, capture, persistence and proving.
The published Rust package in the [first comparison](README.md) uses a
different Cairo VM. Its ratios do not measure Perseverance.

## What changed

* Mixed addition for public curve operations and Pedersen keeps the square
  and cube of the projective denominator. Signed signature windows share
  one inversion across their odd multiples. Scalar inversion reuses the
  field's batched divstep implementation with the scalar modulus.
* FieldSqrt resolves two bytes per stage. The shared read-only curve table
  grows by 130 KiB to 878,600 bytes. On the CI host table construction
  increased from 1.38 to 1.89 ms. Reuse the table across calls. The
  steady-state improvement does not recover that cost on small jobs.
* Scalar Poseidon forwards the squared value into the next multiplication.
  The IFMA path also uses private padding for four to seven remaining
  independent rows. Dependent calls cannot use that throughput.
* The class loader prepares runs of three to eleven arithmetic and range
  instructions, including runs following eligible hints. The executor
  checks each equality and commits only the successful prefix. The original
  handlers still perform missing operand deduction and handle exceptions.
  The class loop also folds more sum predicates into their branches.
* Additional experiments with whole-kernel inlining and profile-guided
  builds showed no consistent mainnet gain and were left out.

## Public inputs and raw samples

The [CI comparison](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52265781034/job/161630482324)
used a Xeon 6975P-C and GCC 13.3. A second run used the Xeon 8573C and
GCC 14.2. [Raw samples](round-two.json) contain all 87 component rows
from both machines, plus the signed and synthetic CI comparisons. Each
component ran in 11 alternating pairs with matching outputs. Times below
are CI medians in ns per invocation, per Poseidon row or per step where
indicated. Speedups are medians of paired ratios.

| Case | CI before | CI after | CI ratio | Second host ratio |
| --- | ---: | ---: | ---: | ---: |
| Valid ECDSA | 42812 | 35109 | 1.217× | 1.208× |
| Full EC_OP, cold | 30642 | 30613 | 1.001× | 0.989× |
| Warm EC_OP | 10143 | 8974 | 1.133× | 1.149× |
| FieldSqrt | 5589 | 4317 | 1.295× | 1.286× |
| Full Pedersen | 5846 | 5233 | 1.114× | 1.130× |
| Scalar Poseidon | 2317 | 1963 | 1.183× | 1.254× |
| Poseidon, four rows | 2406 | 1072 | 2.247× | 2.280× |
| Poseidon, seven rows | 2408 | 633 | 3.802× | 3.801× |
| Poseidon, eight rows | 736 | 563 | 1.307× | 1.124× |
| Poseidon, 64 rows | 735 | 563 | 1.303× | 1.181× |
| Arithmetic contract | 174840 | 159060 | 1.098× | 0.966× |
| Dictionary contract | 136513 | 114578 | 1.191× | 1.184× |
| Hash contract | 1486518 | 1313295 | 1.133× | 1.120× |
| Signature contract | 54990 | 49447 | 1.112× | 1.135× |
| Transfer contract | 11031 | 10364 | 1.066× | 1.092× |
| Metered interval, per step | 1.027 | 1.068 | 0.963× | 0.959× |
| Plain interval, per step | 0.762 | 0.814 | 0.935× | 0.969× |
| Table construction | 1376687 | 1886175 | 0.730× | 0.735× |

The public signed ledger improved 1.057× on CI. The instrumented
96-transaction heavy workload improved 1.044× with one worker and 1.043×
with four. These synthetic numbers do not predict the parallel mainnet
result. The general crypto and step targets of 2.5× and 2× remain open.

## Validation of 34eaf41

All four [workflow jobs](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52265781034)
passed, including native GCC and Clang ASan/UBSan, portable execution,
243 of 243 planted C faults detected and 45 of 45 planted specification
mistakes rejected. The local audit checked 183 named Lean theorems in 23
files. The differential checks included 30,000 step cases, 15,000 groups
and 500 proof cases. The new proofs cover the mixed-addition formulas,
word bounds, cancellation and arithmetic span guards. A full refinement
of the C sources remains open.

A separate `make check-speed` with GCC 14.2 and Cachegrind 3.24 used
the existing 2% cross-compiler margin. The prior build missed one of
52 limits, portable loop arithmetic. The candidate missed that row and
three more, portable hinted execution and both dictionary loops. Relative
to the previous build, the tuned dictionary loop used 7.17% more
instructions. The tuned contracts used fewer instructions for arithmetic
(6.09%), dictionary (7.79%), hashes (4.75%), signature (5.33%) and transfer
(2.74%). All 52 pairs and the unchanged stored counts are in the raw file.

## Reproduce the public comparison

Use fresh Linux worktrees in a directory with room for two Blockifier
builds. Run from the candidate checkout with the three revisions available.
The second host used the same component command on CPU 8 with
`-DCVM_USE_MMAP` appended to CFLAGS. Check the CPU before running a
native binary on another system.

```bash
set -eu
git worktree add --detach ../control fd3085ca7e131eb8c384b7cdbba7da0d4657b367
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD"
for side in control candidate; do
  git worktree add --detach "../host-$side" dbc06afcbce7ee151e10b4ec411ab00ddb7636ae
  root="$PWD"
  if [ "$side" = control ]; then root="$PWD/../control"; fi
  make -j4 -C "$root" all
  make -j4 -C "../host-$side/blockifier" CVM="$root" all build/test-profile
done
python3 -IB bench/crypto/block_pairs.py ../host-control/blockifier ../host-candidate/blockifier > blocks.json
python3 -IB bench/crypto/measure.py ../control --pairs 11 --baseline-digests \
  --poseidon-tails --drivers append_calls curve_calls field_calls pedersen_calls poseidon_rows primitives ecdsa_calls public > pairs.json
unset CFLAGS
rc=0
for side in ../control .; do
  make -j4 -C "$side" check-speed || rc=1
done
exit "$rc"
```
