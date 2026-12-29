# Cairo VM and Blockifier in Blood

Development moved to [cairo-vm-blood](https://github.com/teddyjfpender/cairo-vm-blood).
This branch retains the cross-engine benchmark and oracle harness.

The `0.2.0-alpha.2` host package can [prepare and execute blocks in Rust](rust/README.md)
or link the Blood static library directly. The implementation runs its own
VM, account validation, execution, fee transfer and ordered state journal.
[Coverage and operating limits](WINDOW.md#operating-envelope) apply to
every entry point. Full Blockifier equivalence remains open.

For an isolated development build, run `python3 -B blood/bundle.py` from
the repository root with Python 3.11+. It packages the **committed HEAD**
and prints the SHA-256 digest and local archive path. The
[build instructions](BUNDLE.md) work in a clean extraction with no peer
engines. This command creates no repository, release, tag or upload.

The CPU implements the **strict v4 base instruction set**.
It uses [Blood 0.0.25](https://github.com/anomalyco/blood/releases/tag/v0.0.25)
and its standard library. The executable contains no C VM or C field bindings.
Building the C engine alone needs no Blood toolchain. Use trusted test programs only. Blood is pre-alpha
and this implementation has no audit or formal refinement proof.

For the combined branch see [measurements and reproduction](SCALING.md)
and [embedding from Rust and C](rust/README.md). Use `make -C blood check-lean`
to compare both CPU modes with an installed Cairo VM Lean checkout.
Earlier measurements below use different builds and machines.

[Mainnet results and operating limits](WINDOW.md) cover **200 SN_MAIN
blocks in two disjoint windows**. Blood executes 1,588 historical transactions
and 374 modern transactions. The modern driver carries state from one parent
through 100 consecutive blocks, including 95 paid reverts. The oracle
independently rebuilds all roots. A separate [1,000-block diagnostic](WINDOW.md#extended-coverage)
includes the modern window and another 900 snapshots. It reports incomplete
blocks and does not check roots. For supported arithmetic and state
invariants, see the [formal checks](formal/README.md).

Run `make -C blood verify` for public tests and proof checks. The
[external JSON adapter](stack/modern/chain.py) and `build/blood-vm chain`
accept a bounded 0.14.4 Invoke V3 batch with trusted CASM and parent state.

For synthetic signed V3 blocks, see the [Rust, C and Blood stack comparison](STACK.md).
The restricted Blood Blockifier profile runs the real account and token CASM,
including validation, fee transfers and rollback.

The [Perseverance comparison](PERSEVERANCE.md) measures
whole CPU calls with the actual vendored runner, both cold and reused,
with tracing off and on. It also measures canonical plain-layout witness
preparation with and without padding.

## Run it

Install the pinned [Blood toolchain](https://github.com/anomalyco/blood#get-started)
and Clang 16 or newer. The comparisons also use Make, a C compiler and Python
3.11 or newer. From the repository root on Linux or macOS, run

```sh
make -C blood
build/blood-vm run bench/real.words 20 21 5 5 fast 0x2 0x2 0x3 1:0 0:14
make -C blood check
make -C blood stress
make -C blood bench BENCH="--steps 1000004 --samples 20 --json ../build/blood.json"
```

The example calls [recur](../bench/real.cairo) with two rounds. The header
`0 20 0 14 21 0` gives the [CvmError](../include/cvm.h) number, completed
steps, PC segment and offset, AP and FP. The last two numbers on the stack
are 7 and 16. The full invocation is

```text
blood-vm run FILE STEPS CAP AP FP fast|ref [0xHEX|SEG:OFF|_ ...]
```

Each nonblank line of FILE holds one canonical hexadecimal word prefixed with
`0x`. Execution starts at 0:0. The execution stack has CAP cells. Supply
initial values in offset order as hex felts, decimal pointers or holes
(`_`). Output lists the used portion of that stack in the same format.
A VM fault returns the committed prefix and a nonzero status **in the header**.
Invalid CLI input instead exits with code 2. The CLI caps steps and stack
capacity at 16 million each. The API accepts a step budget and can resume.

## Standalone CPU scope

- [decode.blood](decode.blood) checks the instruction flags, biased offsets,
  addressing modes and v4 restrictions. Invalid data words fail only on fetch.
- [vm.blood](vm.blood) implements immediate, AP, FP and indirect addressing,
  field and pointer arithmetic, assertions, operand deduction, jumps, calls
  and returns. Every write is checked before any part of a step commits.
- [field.blood](field.blood) keeps four little-endian 64-bit limbs modulo
  `2^251 + 17 * 2^192 + 1`. It uses wide products, reduction for this
  modulus and exponentiation for nonzero divisors.
- [run.blood](run.blood) offers a single-step reference and a fast loop.
  The latter decodes immutable code into 24-byte plans on x86-64, reuses
  equal decodes and checks frame transitions. It batches mixed pushes of
  different widths, and keeps the last two inputs in registers for repeated
  arithmetic. A guard failure retries that instruction with full deduction.
- [trace.blood](trace.blood) stores a 24-byte pre-step row for each successful
  step. Stops, limits and faults preserve the completed prefix. A stop
  inside immediate data only matches if the CPU actually branches there.
- [proof.blood](proof.blood) supports a CairoZero plain proof entry with
  no builtins, its mandatory end jump, optional power-of-two padding,
  range-check and memory-hole accounting for padding, and relocation of
  the two-segment register trace. It exports AP, FP, PC as little-endian
  64-bit integers. A caller-owned buffer is left untouched on failure.

Standalone CPU calls have an immutable program and a write-once execution segment.
The standalone CPU interface excludes additional segments, builtins, hints, opcode
extensions, gas, Starknet calls, relocated memory files, full AIR inputs,
PIE production and proof generation.

## Reuse and trace exports

Construct one `Machine` per worker with a stack capacity. Reserve rows
with `set_trace(limit)` once, or pass zero to disable recording. Use
`restart(regs, frame)` between calls and `run_until(budget, fast, stop)`
to stop before fetching a given PC. The first two calls to reserve the
stack and trace can allocate. Resetting or executing within the reserved
bounds does not allocate. The benchmark checks the heap counter after the
first warm call, including in trace and proof modes.

The CLI can stream a relocated register trace to stdout. A fault exits
with a nonzero code and no partial trace. These commands run 20 steps of
the compiled recurrence and a minimal proof program.

```sh
build/blood-vm trace bench/real.words 20 21 5 5 fast 0x2 0x2 0x3 1:0 0:14 > build/trace.bin
printf '%s\n' 0x480680017fff8000 0x7 0x010780017fff7fff 0x0 > build/demo.words
build/blood-vm witness build/demo.words 16 16 padded fast > build/padded.bin
```

`witness FILE LIMIT CAP proof|padded fast|ref` sets the entry PC to
zero and the end PC to the last pair of words, which must encode
`jmp rel 0`. The initial frame is `1:2, 0`. The API also accepts
explicit labels. `proof` emits the end step exactly once. `padded`
repeats it until the plain layout bounds hold. The limit is checked
before any output is emitted.

## Correctness checks

`check` runs Blood unit and property tests, including a decoder digest over
4,718,592 inputs, and compares both Blood modes with the strict C interpreter
using [parity.py](parity.py). The latter compares the verdict, successful
step count, registers, stack extent, holes, pointers and every assigned cell.
`stress` runs 128 property seeds plus 2,128 differential cases in each
Blood mode. On this revision 349 prefixes succeeded and 1,779 were rejected
per mode. All matched, including the committed state on failure.

[bench.py](bench.py) checks the C reference, fast and generated (AOT) engines
and both Blood modes against [Python integer arithmetic](../bench/compare.py).
The Make targets check every cell at eight budgets per workload, including
the loop boundary and recursive returns. Every timed run must also match the
independent step count, PC, AP, FP and 64-bit memory digest. A digest alone
cannot rule out collisions.

[proof_parity.py](proof_parity.py) checks 118 programs against the C
reference proof runner and requires both Blood execution modes to reject
a one-row-short buffer. Cases include AP gaps, sparse out-of-order writes,
pointer indirection, calls, returns and repeated arithmetic.

## Historical C-only comparison

The original measurements below predate the reuse and trace changes.
Use [the current comparison](PERSEVERANCE.md) for the new execution paths.

The most consistent difference was memory use. Blood used **19.3–19.5% less
peak RSS** than the tuned C fast loop. Small immediate additions were faster.
Fibonacci and the recursive program need a quieter host to resolve the
difference in interpreter time. These are CPU experiments on a shared
machine. They cannot establish a speedup for Starknet transactions or blocks.

### Matched CPU target

Median nanoseconds per Cairo instruction, lower is better. Both compilers
target x86-64-v3. The last column gives the median of the 20 paired
C fast / Blood fast time ratios and a 95% bootstrap interval. Values above
1 favor Blood. The paired median may differ from dividing the two medians.

| Program | C ref | Blood ref | C AOT | C fast | Blood fast | Blood speed vs C fast |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Add immediate | 118.56 | 76.65 | 16.50 | 16.81 | 12.97 | 1.273× [1.175, 1.477] |
| Fibonacci | 103.06 | 75.56 | 20.85 | 21.61 | 22.30 | 0.967× [0.941, 1.022] |
| Multiply | 149.83 | 104.92 | 55.81 | 58.04 | 53.65 | 1.075× [1.024, 1.184] |
| Compiled recurrence | 116.41 | 75.19 | 41.75 | 39.37 | 35.69 | 1.144× [0.989, 1.300] |

Median whole-process wall time includes startup, program preparation, execution,
digest, output and exit. Peak RSS covers the whole process. Both columns in
each pair use fast mode.

| Program | C ms | Blood ms | C peak MiB | Blood peak MiB |
| --- | ---: | ---: | ---: | ---: |
| Add immediate | 28.83 | 24.04 | 38.4 | 30.9 |
| Fibonacci | 31.16 | 30.14 | 38.4 | 30.9 |
| Multiply | 69.30 | 64.25 | 38.4 | 30.9 |
| Compiled recurrence | 54.57 | 46.18 | 34.2 | 27.6 |

### Default C build

A second run used the repository defaults, GCC 14.2 and `-O3`. Blood used
the same executable in both runs. The host was particularly busy during
the default recurrence run, with an interquartile range of 51.35–103.08 ns
for C fast. Compare within each run.

| Program | C fast ns/step | Blood fast ns/step | Blood speed vs C fast |
| --- | ---: | ---: | ---: |
| Add immediate | 16.38 | 13.73 | 1.166× [1.074, 1.260] |
| Fibonacci | 26.25 | 24.35 | 1.080× [0.896, 1.243] |
| Multiply | 90.01 | 57.93 | 1.541× [1.482, 1.659] |
| Compiled recurrence | 87.10 | 72.97 | 1.123× [0.942, 1.297] |

### What is worth testing in C

1. **Pack stack tags into the high limb.** C's tagged union uses 40 bytes on
   this platform. Blood uses 32. Two impossible high limbs mark holes and
   pointers. This saves 8 bytes per execution cell and preserves full-width
   numbers and offsets. The RSS difference is consistent with this layout.
   A C experiment could keep the public CvmValue ABI and pack internal cells only.
2. **Prove one bound for an entire run of constant additions.** The fast
   loop checks the final value with a wide multiply before using word-sized
   additions. Any possible carry takes the full field path. It still writes
   every intermediate value. Test this on instruction mixes from contracts
   before treating the microbenchmark as a product win.
3. **Keep the C compiler and arithmetic flags in the comparison.** The
   multiplication advantage shrank from 1.54× to 1.07× when C used Clang,
   x86-64-v3 and 128-bit intermediates. Several factors changed together.
   These timings cannot isolate a language effect.

### Reproduce

Measured on Linux x86-64, Intel Xeon Platinum 8573C, pinned to logical CPU 6.
Blood 0.0.25 used Clang 19.1.7 and `--release --opt 3`. The matched C build
uses that same Clang with wide intermediates. Neither build requests LTO.
The C sources are from `43b6b287681a7099145cbb029aef1ce830b9ab3f`.
Run from the repository root and change or omit `--cpu 6` where necessary.

```sh
make -j4 -C blood bench CC=clang CFLAGS="-O3 -march=x86-64-v3 -DCVM_USE_INT128" \
  BENCH="--cpu 6 --steps 1000004 --samples 20 --json ../build/tuned.json"
make -j4 -C blood bench \
  BENCH="--cpu 6 --steps 1000004 --samples 20 --json ../build/default.json"
```

Each engine ran 1,000,004 steps per sample after one warmup per workload.
Each round ran fresh processes in alternating and rotating order. The three
arithmetic loops use [64 operations and a jump](../bench/speed.c).
[The compiled recurrence](../bench/real.c) uses 125,000 recursive calls,
including frame writes and returns. The VM clock covers execution only.
The harness also records process CPU time using wait4. The interval uses
10,000 paired resamples with replacement and seed 47. It describes run-to-run
noise on this host and does not account for systematic differences between
implementations, compilers or machines.

The [matched run](results/tuned.json) and [default run](results/default.json)
contain the binary hashes, compiler flags, checked state, summaries and all
800 timed process samples. Each sample preserves execution order.
