# Cairo CPU calls against Perseverance

These are single-core, hint-free CPU calls. The reference is the vendored
cairo-vm 4.0.0 in Perseverance at
`baafacf8c9a62832d825d9c4b7d08b05399e36e4`. The [Rust driver](../bench/rust/src/bin/blood_peer.rs)
links the fork using [a separate lockfile](perseverance.lock).
The run used the fork's production source and manifest, obtained separately
from the node checkout. No node or network requests occur in the benchmark.

Blood and C can amortize prepared code and mutable buffers across requests.
The Rust driver builds a fresh CairoRunner per call over a shared Program
and uses the fork's metered `run_until_pc`, with an empty builtin hint
processor. This follows the [node call pattern](../bench/perseverance/README.md)
on the common CPU subset. It includes the cost of starting the runner.
The 20-step case is particularly sensitive to that cost.

**Scope.** The tests exercise two segments, strict base CPU instructions and
the plain CairoZero proof layout without builtins. They omit hints, syscalls,
contract deserialization, state access, gas, receipts, block scheduling,
full AIR export and proving. They cannot predict Starknet block throughput.
The wider runner also performs bookkeeping outside the scope of the Blood CPU.
Treat the ratios as implementation and lifecycle comparisons on these inputs.

## Results

On the 4,224-step mixed loop, Blood took 41.96 µs versus 118.99 µs
in Perseverance and 34.26 µs in the updated C VM. With plain-layout
padding to 8,192 rows, Blood took 55.52 µs versus 142.44 µs and
72.72 µs respectively. A large padded trace already has enough range
checks for every possible 16-bit operand displacement. When even the
upper bound on memory holes fits, Blood only checks the PC segments
before emitting the extra end rows.

The earlier Blood build and this build are within a few percent on
repeated simple sums with full output scanning (0.97× warm). The ordinary
C worker also lost some speed on plain sums (0.94× warm with two outputs).
The largest times saved on representative CPU workloads came from mixed
execution and avoiding repeated work during padding.

Median microseconds per call with two returned cells. The speed column
is the median of the 16 paired Perseverance / Blood ratios. Brackets
give the 95% bootstrap interval. All times include the selected trace
or proof preparation. The larger ratios for repeated arithmetic depend
on long homogeneous spans. Use the loop and recurrence to judge code
with frequent branches and calls.

| Program and mode | Rows | Perseverance warm | Blood warm | Blood speed | Perseverance cold | Blood cold | Cold speed |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Short · plain | 20 | 8.94 | 0.18 | 51.01× [47.66, 54.16] | 8.94 | 0.39 | 22.77× |
| Short · trace | 20 | 8.50 | 0.20 | 44.10× [38.50, 44.90] | 8.66 | 0.40 | 21.56× |
| Recur · plain | 4,100 | 101.79 | 37.75 | 2.69× [2.45, 2.74] | 107.72 | 38.82 | 2.83× |
| Recur · trace | 4,100 | 97.88 | 42.95 | 2.24× [2.06, 2.38] | 98.06 | 42.91 | 2.29× |
| Loop · plain | 4,224 | 118.99 | 41.96 | 2.84× [2.77, 2.97] | 128.86 | 45.08 | 2.74× |
| Loop · trace | 4,224 | 146.61 | 53.44 | 2.85× [2.61, 3.00] | 147.47 | 53.47 | 2.65× |
| Loop · proof | 4,228 | 136.52 | 49.03 | 2.81× [2.72, 2.91] | 133.28 | 49.77 | 2.69× |
| Loop · padded | 8,192 | 142.44 | 55.52 | 2.59× [2.50, 2.71] | 155.03 | 57.75 | 2.60× |
| Mixed · plain | 1,024 | 101.64 | 12.12 | 8.07× [7.75, 8.45] | 100.31 | 26.36 | 3.80× |
| Mixed · trace | 1,024 | 104.40 | 13.66 | 7.45× [7.01, 7.81] | 103.00 | 28.50 | 3.60× |
| Mixed · proof | 1,023 | 130.55 | 13.96 | 9.22× [8.83, 9.72] | 145.48 | 30.39 | 4.69× |
| Mixed · padded | 1,024 | 124.20 | 20.23 | 6.23× [6.03, 6.57] | 156.49 | 35.81 | 4.01× |
| Sum · plain | 1,024 | 111.93 | 1.24 | 80.48× [67.90, 94.07] | 97.16 | 13.32 | 7.14× |
| Sum · trace | 1,024 | 95.13 | 2.30 | 40.96× [36.88, 44.15] | 103.98 | 15.68 | 6.59× |
| Sum · proof | 1,023 | 146.07 | 2.50 | 55.03× [45.73, 61.08] | 150.95 | 14.47 | 10.35× |
| Sum · padded | 1,024 | 128.84 | 2.37 | 55.04× [51.50, 58.57] | 149.43 | 14.15 | 10.29× |
| Fib · plain | 1,024 | 93.43 | 3.70 | 26.24× [23.78, 26.94] | 96.07 | 13.60 | 7.04× |
| Fib · trace | 1,024 | 98.09 | 4.51 | 20.90× [17.67, 23.34] | 107.18 | 15.08 | 7.16× |
| Fib · proof | 1,023 | 105.90 | 4.99 | 20.83× [18.88, 22.43] | 104.51 | 14.80 | 7.02× |
| Fib · padded | 1,024 | 107.53 | 4.58 | 23.34× [22.42, 23.94] | 109.60 | 14.70 | 7.41× |
| Multiply · plain | 1,024 | 105.66 | 21.63 | 4.88× [4.69, 5.01] | 114.30 | 32.97 | 3.31× |
| Multiply · trace | 1,024 | 130.46 | 24.22 | 4.96× [4.70, 5.19] | 115.65 | 34.96 | 3.42× |
| Multiply · proof | 1,023 | 123.97 | 23.46 | 5.20× [5.08, 5.49] | 121.21 | 33.95 | 3.60× |
| Multiply · padded | 1,024 | 117.22 | 22.50 | 5.12× [5.05, 5.24] | 114.61 | 31.75 | 3.59× |

### Reading the whole result

Median warm microseconds per call including full memory and trace checks.
Earlier Blood is [efaa1fd](https://github.com/teddyjfpender/cairo-vm-c/commit/efaa1fdd7b0d65f5acfde7cb3aec95bfeb6fd768),
after reuse and tracing, before mixed batching, compact decoding and
arithmetic changes. Its driver predates the proof modes.

| Program and mode | Perseverance | Earlier Blood | Blood | Speed vs earlier | Speed vs Perseverance |
| --- | ---: | ---: | ---: | ---: | ---: |
| Short · plain | 8.79 | 0.36 | 0.24 | 1.44× | 35.53× |
| Short · trace | 9.16 | 0.42 | 0.32 | 1.28× | 28.17× |
| Recur · plain | 155.32 | 82.62 | 52.00 | 1.54× | 2.97× |
| Recur · trace | 224.23 | 100.29 | 74.80 | 1.32× | 3.01× |
| Loop · plain | 236.26 | 116.09 | 80.53 | 1.34× | 2.84× |
| Loop · trace | 257.06 | 112.88 | 89.09 | 1.28× | 2.90× |
| Loop · proof | 243.45 | — | 82.22 | — | 2.99× |
| Loop · padded | 274.77 | — | 104.24 | — | 2.66× |
| Mixed · plain | 114.80 | 24.97 | 16.63 | 1.50× | 7.00× |
| Mixed · trace | 130.45 | 27.80 | 21.65 | 1.28× | 5.94× |
| Mixed · proof | 146.08 | — | 21.70 | — | 6.72× |
| Mixed · padded | 154.75 | — | 28.54 | — | 5.45× |
| Sum · plain | 108.01 | 5.73 | 5.95 | 0.97× | 18.13× |
| Sum · trace | 131.74 | 10.96 | 11.41 | 0.95× | 11.67× |
| Sum · proof | 167.52 | — | 10.62 | — | 15.59× |
| Sum · padded | 168.93 | — | 10.46 | — | 16.13× |
| Fib · plain | 106.96 | 11.49 | 7.99 | 1.40× | 13.30× |
| Fib · trace | 119.02 | 16.00 | 12.84 | 1.26× | 9.41× |
| Fib · proof | 126.49 | — | 12.82 | — | 9.91× |
| Fib · padded | 131.00 | — | 12.70 | — | 10.36× |
| Multiply · plain | 123.49 | 37.68 | 26.68 | 1.42× | 4.66× |
| Multiply · trace | 140.99 | 42.26 | 31.01 | 1.39× | 4.40× |
| Multiply · proof | 152.48 | — | 32.19 | — | 4.69× |
| Multiply · padded | 144.71 | — | 30.80 | — | 4.66× |

### Where C still helps

Median warm microseconds per call with two outputs. The ordinary C
worker leads on the compiled recurrence and the unpadded loop.
The optional compact C worker saves 20% per mutable slot and has a
different time tradeoff. It cannot prepare proof witnesses.

| Program and mode | C base | C updated | C compact | Blood |
| --- | ---: | ---: | ---: | ---: |
| Short · plain | 0.26 | 0.16 | 0.24 | 0.18 |
| Short · trace | 0.17 | 0.17 | 0.24 | 0.20 |
| Recur · plain | 53.46 | 29.97 | 42.30 | 37.75 |
| Recur · trace | 35.56 | 35.11 | 46.72 | 42.95 |
| Loop · plain | 56.95 | 34.26 | 58.72 | 41.96 |
| Loop · trace | 39.37 | 38.83 | 62.66 | 53.44 |
| Loop · proof | 37.18 | 36.11 | — | 49.03 |
| Loop · padded | 102.80 | 72.72 | — | 55.52 |
| Mixed · plain | 16.63 | 10.45 | 15.35 | 12.12 |
| Mixed · trace | 10.89 | 10.14 | 15.54 | 13.66 |
| Mixed · proof | 11.73 | 10.96 | — | 13.96 |
| Mixed · padded | 25.23 | 18.63 | — | 20.23 |
| Sum · plain | 1.46 | 1.81 | 1.52 | 1.24 |
| Sum · trace | 7.41 | 1.79 | 2.27 | 2.30 |
| Sum · proof | 8.27 | 2.52 | — | 2.50 |
| Sum · padded | 21.33 | 2.15 | — | 2.37 |
| Fib · plain | 4.56 | 4.34 | 2.52 | 3.70 |
| Fib · trace | 7.92 | 4.60 | 3.51 | 4.51 |
| Fib · proof | 7.81 | 5.23 | — | 4.99 |
| Fib · padded | 22.35 | 4.97 | — | 4.58 |
| Multiply · plain | 25.66 | 24.50 | 23.54 | 21.63 |
| Multiply · trace | 29.60 | 25.11 | 27.34 | 24.22 |
| Multiply · proof | 30.82 | 25.59 | — | 23.46 |
| Multiply · padded | 43.75 | 24.36 | — | 22.50 |

Raw measurements for [two outputs](results/perseverance-return.json)
and [full scanning](results/perseverance-full.json) include every
warm and cold run, including slower cases.

## What the clocks cover

- **Warm** starts after input parsing and immutable program preparation.
  C and Blood reserve and release mutable storage once per batch, inside
  the clock. Each invocation resets the worker and loads the frame. The
  Blood driver checks the heap allocation counter across subsequent calls.
  Rust creates and drops a runner for every invocation.
- **Cold** includes building and dropping the program and worker each
  time from already parsed words. It excludes filesystem reads and
  command-line parsing. Both modes include execution, checking the final
  step count and registers, reading results and teardown. The raw JSON
  stores a separate outer wall clock for the whole batch process including
  startup, parsing and exit. Neither metric is a single-process p99.
- **Return** consumes the final two used cells and leaves any generated
  trace unscanned. **Full** folds every used cell and every recorded row.
  It includes conversion into canonical limbs on each VM. Before timing
  either case, the [harness](perseverance.py) compares exact full-state
  dumps with an independent Python model, and compares both Blood trace
  encoders byte for byte. Each timed call must agree with the first call
  in the batch. Each batch must match the expected output. Checksums alone
  cannot prove equality.
- **Trace** emits one register triple before each successful step.
  **Proof** adds the canonical frame, two or three literal pushes,
  `__end__` and its single mandatory jump. **Padded** enforces the
  plain layout bounds and repeats that jump to the required power of two.
  Rust invokes `cairo_run_program` for both proof modes, including runner
  finalization. C uses its plain runner and an explicit final step for
  unpadded execution, and `cvm_proof_run` for padded execution. Blood uses
  `run_plain`. The measured outputs are register rows and execution
  memory. Encoding to a byte stream is tested outside the clock.
- **Short** and **recur** run [the compiled recurrence](../bench/real.cairo)
  at depths 2 and 512 with calls, returns, jumps and full-width arithmetic.
  It lacks a proof end label. **Loop** repeats 64 mixed operations, a
  decrement and conditional backward jump 64 times. **Mixed** unrolls
  immediate adds, AP and FP copies, additions and multiplications.
  **Sum**, **fib** and **mul** isolate repeated immediate additions,
  Fibonacci additions and dependent field products. Straight-line proof
  programs use 1,020 payload operations so they finish in 1,023 rows
  before padding. The loop takes 4,228 rows before padding and 8,192 after.

## Reproduce

The recorded run used one logical core (6) on a shared Linux AMD EPYC 9V74.
Blood 0.0.25 used Clang 19.1.7 at release optimization level 3.
Clang C used `-O3 -march=x86-64-v3 -DCVM_USE_INT128`. Rust 1.101.0 used
release mode, fat LTO, one codegen unit and `-Ctarget-cpu=x86-64-v3`.
Change or omit the affinity option on another host. Each batch targeted
131,072 rows with an integer number of whole calls. The 16 timed rounds
use fresh processes and rotate and reverse the order after warm-up.
The intervals resample paired ratios 10,000 times with seed 47. They
describe variation on this host and exclude systematic differences.

Use a checkout of the specified node revision. The script prints its
revision and patches Cargo only in the local build directory. A standalone
copy of the fork can also be selected with `CAIRO_VM_PATH`. No private
source is bundled here. The regular Blood checks work without node access.

```sh
export PERSEVERANCE=/path/to/perseverance
export BLOOD_CPU=x86-64-v3
export RUSTFLAGS=-Ctarget-cpu=x86-64-v3
make -C blood check-peer
python3 -B blood/perseverance.py --cpu 6 --samples 16 --outputs return --json build/return.json
python3 -B blood/perseverance.py --cpu 6 --samples 16 --outputs full --json build/full.json
```

To include the ordinary and compact C workers, build the same driver
from [PR 48](https://github.com/teddyjfpender/cairo-vm-c/pull/48) twice.
The C sources in this Blood worktree are unchanged at `43b6b28`.
The compact worker only implements plain and traced execution.
The optional Blood baseline is the first revision with this peer protocol
and already includes worker reuse and basic tracing. Use it with full
output scanning only. These are the extra arms in the recorded run.

```sh
git worktree add --detach ../cairo-c 8c9ba0cb99e4a7ca91902e0d1ad11511054a0818
git worktree add --detach ../blood-earlier efaa1fdd7b0d65f5acfde7cb3aec95bfeb6fd768
make -C ../blood-earlier/blood
cp ../blood-earlier/build/blood-vm build/pre-mixed
export CC=clang CFLAGS="-O3 -march=x86-64-v3 -DCVM_USE_INT128"
make -j4 all
make -j4 -C ../cairo-c all
driver=../cairo-c/bench/perseverance/cpu_peer.c
clang -std=c89 -Iinclude $CFLAGS -DCPU_PEER_BASE "$driver" build/libcvm.a -o build/cpu_blood-work
clang -std=c89 -I../cairo-c/include $CFLAGS "$driver" ../cairo-c/build/libcvm.a -o build/cpu_vm
python3 -B blood/perseverance.py --cpu 6 --samples 16 --outputs return \
  --base-c build/cpu_blood-work --c build/cpu_vm --json build/return.json
python3 -B blood/perseverance.py --cpu 6 --samples 16 --outputs full \
  --base-c build/cpu_blood-work --c build/cpu_vm --before-blood build/pre-mixed --json build/full.json
```

The raw files record tool versions, binary hashes, batch sizes, call
medians, paired ratios and the underlying batch and process times in ns.
The state is steps, PC segment, PC offset, AP, FP, execution checksum and
trace checksum. The checksum folds unsigned 64-bit words with wrapping
FNV-1a, least significant limb first for numbers. Pointers are represented
by segment, offset, zero and an all-ones word. Rows use PC offset, AP, FP.
