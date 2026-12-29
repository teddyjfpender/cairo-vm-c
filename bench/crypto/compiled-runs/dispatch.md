# Final VM dispatch and cryptography measurements

The target of over 10× Perseverance remains open. The measured
[revision](https://github.com/teddyjfpender/cairo-vm-c/commit/bd47c73cb15915c9971e8a495bb6ff3499a15ae2)
contains the dispatch correction in `04d0e40` and its trace regression test.
The control is the previous round, `fd3085ca7e131eb8c384b7cdbba7da0d4657b367`.
Both VMs used the same Blockifier host, `dbc06afcbce7ee151e10b4ec411ab00ddb7636ae`.

## Mainnet execution

| Series | Workers | C ms | Perseverance ms | Rust / C | Old C / new C | Middle 50% of C pairs | Old p95 / new p95 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 first | 1 | 285.18 | 1409.88 | 4.944× | 1.072× | 1.038–1.095× | 1.012× |
| 100 first | 4 | 293.44 | 1346.42 | 4.588× | 1.035× | 0.966–1.058× | 1.021× |
| 100 repeat | 1 | 297.85 | 1501.72 | 5.042× | 1.036× | 0.982–1.051× | 1.078× |
| 100 repeat | 4 | 330.94 | 1261.66 | 3.812× | 1.008× | 0.982–1.053× | 0.992× |
| 200 connected | 1 | 414.77 | 2144.53 | 5.170× | 1.066× | 1.022–1.177× | 1.055× |
| 200 connected | 4 | 434.17 | 2123.60 | 4.891× | 1.040× | 1.032–1.056× | 1.067× |

Each Rust/C ratio divides the median Rust time by the median C time
over three fresh traversals. Each direct C result uses **seven more
pairs** alternating at each height. The two final columns show the
interquartile range of total time ratios and the median ratio of
nearest-rank per-block p95 times. Values below one favor the previous
build. The 200-block series includes the first hundred. It ran between
the two 100-block series. No trials were discarded.

The signed control used eleven rounds at 4, 32 and 128 transactions.
Rust/C measured 2.65×, 4.11× and 4.47× on the first run. It measured
2.83×, 4.13× and 4.52× on repeat. Every fourth transaction was a paid revert.

The [earlier report](round-two.md) describes the inputs and the original
changes to curve arithmetic, signature verification, hashing and run
preparation. These replays used the same Intel Xeon Platinum 8573C,
GCC 14.2, Rust 1.101.0, local Perseverance execution crates, vendored
Cairo VM 4.0.0, chained OS pricing and default allocator. Both sides
used CPU 5 for serial and CPUs 2,5,6,7 for parallel execution.
The machine was shared. Small paired changes are uncertain.

In the repeated 100-block parallel run, the 0.8% direct improvement
is smaller than the variation between pairs. Its p95 ratio fell slightly
below one. The 200-block replay showed a 6.6% throughput improvement
with one worker and 4.0% with four. Neither is sufficient for 10×.

The first 100 blocks start at 20,061,000 and include 279 successful
transactions and 95 paid reverts. The connected 200 blocks include
505 successes and 119 paid reverts, 2,562 events and 83 classes. Every
height passed the receipt, state, root and block commitment checks.
The four-worker runs checked speculative reads. The 200-block serial
runs checked migration. All 38 compiled VM object files matched between
the standalone and paired candidate harnesses.

These clocks cover Blockifier execution. C emits compact receipts and
Rust builds full execution information. Input preparation, independent
verification, capture, persistence and proving are outside these times.
The replay requires the pinned fork and state archive. The public tests
below run without those inputs.

## Correcting the instruction regressions

At `34eaf41`, four of 52 instruction limits failed on this compiler.
The final build passes **all 52** under the existing cross-compiler
allowance of 2%. The control failed portable arithmetic. No stored counts
or tolerances changed. Cachegrind 3.24 counted instructions in the
repository's portable and tuned LTO builds, separately from native timing.

* The VM distinguishes arithmetic spans from appends only when dispatching
  a prepared span. Both paths share accounting and trace reconstruction.
  On an empty prefix, indirect instructions retain their original handler
  and arithmetic instructions retain inverse deduction. A hint runs once.
* Multiplication appends require two assigned field elements. Dictionary
  entry initialization accepts a validated constant key directly. Tests
  include zero, the field maximum, conflicts, updates and squash.
* Against the control, the tuned dictionary loop used 11.4% fewer
  instructions. Metered arithmetic used 10.8% fewer. Sixteen of the 52
  rows used more instructions, at most 5.19% for the tuned hint loop.
  Passing the historical budget does not guarantee every row improved.

## Paired public tests

The [CI job](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52269537337/job/161643208454)
used AMD EPYC 9V45 and GCC 13.3. The local run used the Xeon above.
Each component alternated the control and candidate across eleven pairs.
CI times are medians in ns. Ratios are medians of within-pair speedups.

| Case | CI before | CI after | CI ratio | Local ratio |
| --- | ---: | ---: | ---: | ---: |
| Valid Stark signature | 31250.00 | 26140.62 | 1.200× | 1.161× |
| Signature batch | 992500.00 | 830500.00 | 1.193× | 1.285× |
| FieldSqrt | 4124.99 | 3111.22 | 1.335× | 1.237× |
| Fresh full EC_OP | 23356.28 | 23499.43 | 0.995× | 0.972× |
| Warm EC_OP | 7758.44 | 7004.20 | 1.110× | 1.103× |
| Full Pedersen | 4511.39 | 4053.39 | 1.110× | 1.180× |
| Scalar Poseidon | 1690.25 | 1490.19 | 1.134× | 1.232× |
| Poseidon per row, four independent | 1682.98 | 757.08 | 2.223× | 2.240× |
| Poseidon per row, seven independent | 1688.28 | 452.38 | 3.721× | 3.741× |
| Poseidon per row, eight independent | 608.64 | 398.56 | 1.526× | 1.206× |
| Poseidon per row, 64 independent | 607.67 | 399.54 | 1.516× | 1.195× |
| Arithmetic contract | 130316.62 | 123968.21 | 1.050× | 1.054× |
| Dictionary contract | 103881.87 | 87124.98 | 1.192× | 1.177× |
| Transfer contract | 9002.63 | 8485.27 | 1.057× | 1.060× |
| Signature contract | 42945.70 | 38640.86 | 1.115× | 1.184× |
| Hash contract | 1130935.10 | 1017748.50 | 1.120× | 1.113× |
| Metered interval per step | 0.92 | 0.92 | 0.996× | 0.941× |
| Mixed appends per step | 2.23 | 2.22 | 0.995× | 0.967× |
| Curve table setup | 1138430.71 | 1520327.43 | 0.759× | 0.741× |

The public signed ledger improved 1.055×. The instrumented 96-transaction
heavy block improved 1.023× with one worker and 1.036× with four workers.
Independent Poseidon rows are a throughput test. Sequential hashes cannot
use those same lanes. The shared curve table trades 130 KiB more memory
and increased setup time for faster warm calls. General 2.5× crypto and
2× step-loop targets remain unmet.

## Checks and reproduction

All four CI jobs passed. The [C fault tests](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52269537337/job/161643208808)
detected all 244 planted mistakes, including a missing trace suffix at
the shared row writer. The [assurance job](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52269537337/job/161643208711)
passed GCC and Clang ASan/UBSan and rejected all 45 specification
mutations. On the portable build Valgrind Memcheck reported zero errors
and zero bytes allocated at exit for each of the calls, EC, Poseidon
dispatcher and step binaries. The portable dispatcher uses scalar lanes.
The native tests exercised IFMA on the two benchmark hosts.

The local checks covered 657,232 VM runs, 2,400 parallel schedules,
2,022 EC_OP inputs, 1,813 FieldSqrt inputs and 918 ECDSA vectors.
Lean's axiom audit checked 183 named theorems in 23 files. The executable
specification agreed on 30,000 step cases, 15,000 grouped cases, 500
proof cases, 850 curve cases and 60 Pedersen cases, including refusals.
The proofs cover selected guard properties and arithmetic identities.
Complete C source refinement remains open.

Run the [public commands](round-two.md#reproduce-the-public-comparison)
from `bd47c73cb15915c9971e8a495bb6ff3499a15ae2`. Run
`python3 -IB bench/crypto/compiled-runs/check_samples.py` in this checkout
to recompute both public reports from [raw timings](dispatch.json).
The checker recomputes the Blockifier summary, 87 component ratios per
machine and 52 instruction budgets per revision. The [CI run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52269537337)
records the build and test commands. The additional local memory check
used Valgrind 3.24 on a separate portable worktree.

```bash
unset CFLAGS
make -j4 build/test-calls build/test-ec build/test-poseidon_rows build/test-steps
for test in calls ec poseidon_rows steps; do
  valgrind --tool=memcheck --leak-check=full --error-exitcode=99 --vgdb=no "build/test-$test" || exit 1
done
```
