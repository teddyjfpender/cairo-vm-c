# Mixed execution and proof preparation

The fast path for plain programs now uses the same loop as compiled classes.
A sequence can change operands, widths and operations without going back
through the outer dispatcher. The slower interpreter remains the oracle.
Generated modules, assigned-only replay and programs without an allocated
tag table retain their own paths.

A run of at least four identical additions or multiplications can take one
dispatch when each instruction appends a result from `[ap-1]` and either
`[ap-2]` or an immediate. A hint inside the planned run prevents grouping.
Stops, remaining steps and stack capacity limit the committed prefix. If
a guard fails the VM can still deduce a missing operand at the next step.
With two assigned felt inputs, all later recurrence inputs must be felts.
Inlining the same addition as `felt_add` lets the compiler keep those
two values in registers.

The VM writes the pre-step PC, AP and FP for every committed step.
The program counter advances by two for an immediate, with one trace row.
The padded runner reconstructs overlapping stack accesses once per run
of identical direct appends. FP-relative inputs stay fixed, AP-relative
ones advance together, and the range-check offsets stay constant.
Inverse deductions, indirect accesses and control flow keep the general
accounting path. The checked proof runner still reconstructs every row.

## Repeat the comparison

Run from the repository root. Pick a logical CPU allowed on your Linux
host, or omit `--cpu` for an unpinned run. Use matching compiler options
and clean builds in both trees.

```sh
git worktree add --detach ../cvm-before 43b6b287681a7099145cbb029aef1ce830b9ab3f
make -C ../cvm-before -j4 all
make -j4 all
python3 -B bench/spans.py --baseline ../cvm-before --cpu 1 --samples 15 --rounds 2000 --json build/spans.json
python3 -B bench/spans.py --report bench/results/spans.json
```

The [driver](spans.c) builds against both versions of the library. For
each workload it checks final registers, stack extent and every stack
cell against the checked C interpreter before and after timing. For the
traced cases it also compares every register row. For proof preparation
it compares the output structs and, where applicable, the access bitmap.

Each measured run starts with an already compiled program and allocated
worker. Timing includes reset, setup and execution. The proof calls also
include runner initialization, finalization, metadata and any padding.
These are witness preparation costs. No prover runs. There are no contract
syscalls or builtin-heavy workloads here.

* **Plain** and **trace** run 1,020 steps from seeds 2 and 3. Trace writes
  one row per step.
* **STWO** uses `cvm_proof_unpadded` with the `all_cairo_stwo` layout.
  Two pushes set up the seeds and the mandatory end jump gives 1,023 rows.
* **Padded** uses `cvm_proof_run` with the plain layout and 1,024 rows.
* **Mixed** repeats six steps that increment, copy, add the last two,
  push 5, add the last two and multiply the last two. **Recur** runs
  127 rounds of the compiled [recursive function](real.cairo), including
  calls, branches and returns. It has no proof-mode end label.

## Results on one shared Linux host

The [raw CPU and elapsed times](results/spans.json) compare `43b6b28` with
`1b0e70d`. GCC 14.2 built both in strict C89 mode at `-O3`. Each of 15
paired samples rotated the order of the three executables on logical
CPU 1 of an AMD EPYC 9V74. Each measurement ran 2,000 jobs. The numbers
below are medians of process CPU nanoseconds per instruction or trace
row. Speed is the median of paired baseline time divided by candidate
time, so it can differ from dividing the two displayed medians.
Brackets show the middle half of the paired ratios.

| Workload | Baseline | Fast | Fast speed | Compact | Compact speed |
| --- | ---: | ---: | ---: | ---: | ---: |
| sum · plain | 1.23 | 1.33 | 0.94× [0.88, 1.02] | 1.26 | 1.01× [0.94, 1.09] |
| sum · trace | 8.54 | 1.99 | 4.03× [3.48, 4.62] | 2.12 | 3.96× [3.62, 4.24] |
| sum · stwo | 8.65 | 2.39 | 3.59× [3.49, 3.75] | — | — |
| sum · padded | 22.20 | 3.05 | 7.46× [6.19, 9.72] | — | — |
| fib · plain | 10.33 | 2.67 | 3.75× [3.46, 4.15] | 2.29 | 4.61× [4.17, 4.85] |
| fib · trace | 9.92 | 3.30 | 3.17× [2.81, 3.34] | 3.16 | 3.23× [3.14, 3.38] |
| fib · stwo | 10.23 | 3.64 | 2.89× [2.73, 3.04] | — | — |
| fib · padded | 25.67 | 4.54 | 5.52× [5.01, 6.28] | — | — |
| mul · plain | 45.69 | 43.19 | 1.06× [0.92, 1.10] | 44.68 | 1.00× [0.94, 1.04] |
| mul · trace | 47.65 | 44.08 | 1.05× [0.95, 1.13] | 44.62 | 1.04× [1.02, 1.11] |
| mul · stwo | 47.08 | 44.07 | 1.09× [0.92, 1.10] | — | — |
| mul · padded | 62.38 | 44.38 | 1.43× [1.35, 1.54] | — | — |
| mixed · plain | 12.01 | 7.52 | 1.64× [1.54, 1.82] | 9.91 | 1.22× [1.19, 1.26] |
| mixed · trace | 7.67 | 7.69 | 1.04× [0.98, 1.08] | 10.27 | 0.76× [0.67, 0.80] |
| mixed · stwo | 8.17 | 8.11 | 1.02× [0.98, 1.06] | — | — |
| mixed · padded | 22.78 | 15.88 | 1.40× [1.37, 1.60] | — | — |
| recur · plain | 12.29 | 7.41 | 1.65× [1.56, 1.78] | 11.80 | 1.08× [0.99, 1.12] |
| recur · trace | 9.18 | 9.33 | 1.00× [0.98, 1.02] | 12.81 | 0.73× [0.70, 0.76] |

The largest reductions came from repeated sums and two-term additions.
For mixed and recursive execution, most of the gain was in the plain
loop. The old trace loop already grouped mixed instructions. Padded mixed
runs also gained from the new access accounting. Multiplication still
spends much of its time in field arithmetic.

The plain sum was slightly slower on the ordinary worker, and the
middle half of the paired ratios includes parity. The compact worker
was faster on the Fibonacci recurrence but slower on mixed and recursive
traces. It remains opt-in. It does not implement proof preparation.
