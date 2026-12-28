# Cairo CPU calls against Perseverance

See [mainnet block execution](MAINNET.md) for the separate comparison
that includes Blockifier, EC operations and transaction processing.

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

On the 4,224-step mixed loop, Blood took 46.39 µs versus 128.71 µs
in Perseverance and 35.54 µs in the updated C VM. With plain-layout
padding to 8,192 rows, Blood took 59.36 µs versus 160.38 µs and
79.52 µs respectively. A large padded trace already has enough range
checks for every possible 16-bit operand displacement. When even the
upper bound on memory holes fits, Blood only checks the PC segments
before emitting the extra end rows.

Earlier Blood and this build were tied on simple sums with full output
scanning (1.00× warm). The ordinary C worker took longer on that case
(0.81× with full scanning, 0.98× with two outputs). A follow-up change
that accelerated reads exceeded the repository's dictionary instruction
budget and was reverted. The published measurements use the C code from
83e9391. The final C tree is identical and the rebuilt binaries match
the recorded SHA-256 hashes.

Median microseconds per call with two returned cells. The speed column
is the median of the 16 paired Perseverance / Blood ratios. Brackets
give the 95% bootstrap interval. All times include the selected trace
or proof preparation. The larger ratios for repeated arithmetic depend
on long homogeneous spans. Use the loop and recurrence to judge code
with frequent branches and calls.

| Program and mode | Rows | Perseverance warm | Blood warm | Blood speed | Perseverance cold | Blood cold | Cold speed |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Short · plain | 20 | 8.64 | 0.18 | 47.43× [46.28, 52.68] | 8.87 | 0.38 | 23.04× |
| Short · trace | 20 | 8.61 | 0.19 | 45.25× [43.66, 46.33] | 8.72 | 0.41 | 21.12× |
| Recur · plain | 4,100 | 100.87 | 36.60 | 2.75× [2.69, 2.82] | 113.44 | 41.06 | 2.77× |
| Recur · trace | 4,100 | 108.64 | 45.92 | 2.32× [2.16, 2.56] | 107.74 | 45.33 | 2.28× |
| Loop · plain | 4,224 | 128.71 | 46.39 | 2.76× [2.45, 3.01] | 129.53 | 45.35 | 2.86× |
| Loop · trace | 4,224 | 140.25 | 49.94 | 2.73× [2.51, 3.01] | 142.72 | 52.95 | 2.74× |
| Loop · proof | 4,228 | 133.71 | 49.73 | 2.68× [2.59, 2.81] | 144.13 | 53.43 | 2.66× |
| Loop · padded | 8,192 | 160.38 | 59.36 | 2.64× [2.39, 2.90] | 144.79 | 60.58 | 2.56× |
| Mixed · plain | 1,024 | 103.58 | 12.00 | 8.59× [8.10, 9.20] | 115.57 | 30.51 | 3.71× |
| Mixed · trace | 1,024 | 105.27 | 13.79 | 7.47× [7.35, 7.91] | 102.25 | 28.07 | 3.63× |
| Mixed · proof | 1,023 | 122.29 | 13.95 | 8.91× [8.53, 9.12] | 134.66 | 27.48 | 4.88× |
| Mixed · padded | 1,024 | 133.17 | 21.00 | 6.30× [5.44, 6.71] | 143.20 | 36.64 | 3.81× |
| Sum · plain | 1,024 | 91.52 | 1.08 | 86.32× [80.09, 90.14] | 94.77 | 13.46 | 7.09× |
| Sum · trace | 1,024 | 92.67 | 2.20 | 42.55× [40.20, 43.17] | 99.47 | 15.04 | 6.68× |
| Sum · proof | 1,023 | 129.16 | 2.27 | 56.67× [50.31, 57.50] | 153.34 | 14.85 | 10.27× |
| Sum · padded | 1,024 | 135.69 | 2.37 | 57.38× [51.30, 64.91] | 168.20 | 15.84 | 10.17× |
| Fib · plain | 1,024 | 98.26 | 3.47 | 28.29× [26.25, 29.38] | 99.56 | 14.63 | 6.72× |
| Fib · trace | 1,024 | 110.77 | 4.87 | 22.26× [21.25, 23.77] | 108.00 | 15.19 | 7.01× |
| Fib · proof | 1,023 | 110.02 | 4.69 | 23.19× [21.24, 24.60] | 108.68 | 15.57 | 7.00× |
| Fib · padded | 1,024 | 104.29 | 4.61 | 23.36× [21.94, 24.78] | 108.50 | 15.16 | 7.07× |
| Multiply · plain | 1,024 | 110.55 | 22.46 | 4.96× [4.68, 5.24] | 107.70 | 31.67 | 3.40× |
| Multiply · trace | 1,024 | 109.68 | 22.26 | 4.86× [4.76, 5.08] | 110.05 | 32.29 | 3.42× |
| Multiply · proof | 1,023 | 111.37 | 22.01 | 5.07× [4.98, 5.11] | 119.60 | 33.80 | 3.58× |
| Multiply · padded | 1,024 | 116.34 | 22.46 | 5.20× [5.09, 5.30] | 118.27 | 32.87 | 3.64× |

### Reading the whole result

Median warm microseconds per call including full memory and trace checks.
Earlier Blood is [efaa1fd](https://github.com/teddyjfpender/cairo-vm-c/commit/efaa1fdd7b0d65f5acfde7cb3aec95bfeb6fd768),
after reuse and tracing, before mixed batching, compact decoding and
arithmetic changes. Its driver predates the proof modes.

| Program and mode | Perseverance | Earlier Blood | Blood | Speed vs earlier | Speed vs Perseverance |
| --- | ---: | ---: | ---: | ---: | ---: |
| Short · plain | 8.42 | 0.35 | 0.24 | 1.44× | 34.55× |
| Short · trace | 9.46 | 0.45 | 0.33 | 1.36× | 28.21× |
| Recur · plain | 169.43 | 84.65 | 60.12 | 1.43× | 2.85× |
| Recur · trace | 216.64 | 98.58 | 73.32 | 1.32× | 2.97× |
| Loop · plain | 198.60 | 95.94 | 63.40 | 1.54× | 3.17× |
| Loop · trace | 243.81 | 105.84 | 81.95 | 1.30× | 2.96× |
| Loop · proof | 251.05 | — | 85.78 | — | 2.93× |
| Loop · padded | 264.59 | — | 101.06 | — | 2.60× |
| Mixed · plain | 114.86 | 24.62 | 16.42 | 1.50× | 6.99× |
| Mixed · trace | 131.67 | 28.87 | 21.93 | 1.28× | 5.94× |
| Mixed · proof | 152.35 | — | 21.52 | — | 6.86× |
| Mixed · padded | 151.08 | — | 27.60 | — | 5.49× |
| Sum · plain | 108.54 | 5.76 | 5.81 | 1.00× | 18.52× |
| Sum · trace | 123.42 | 10.88 | 11.05 | 0.99× | 11.47× |
| Sum · proof | 174.29 | — | 11.95 | — | 15.78× |
| Sum · padded | 163.60 | — | 10.78 | — | 14.85× |
| Fib · plain | 115.95 | 12.37 | 8.34 | 1.44× | 13.54× |
| Fib · trace | 119.10 | 15.69 | 12.45 | 1.26× | 9.64× |
| Fib · proof | 128.57 | — | 12.65 | — | 10.20× |
| Fib · padded | 124.46 | — | 12.40 | — | 10.03× |
| Multiply · plain | 130.43 | 38.91 | 27.44 | 1.43× | 4.79× |
| Multiply · trace | 135.46 | 41.28 | 30.11 | 1.37× | 4.38× |
| Multiply · proof | 137.42 | — | 30.46 | — | 4.54× |
| Multiply · padded | 139.03 | — | 30.14 | — | 4.62× |

### Where C still helps

Median warm microseconds per call with two outputs. The ordinary C
worker leads on the compiled recurrence and the unpadded loop.
The optional compact C worker saves 20% per mutable slot and has a
different time tradeoff. It cannot prepare proof witnesses.

| Program and mode | C base | C updated | C compact | Blood |
| --- | ---: | ---: | ---: | ---: |
| Short · plain | 0.25 | 0.15 | 0.23 | 0.18 |
| Short · trace | 0.17 | 0.17 | 0.23 | 0.19 |
| Recur · plain | 54.47 | 29.97 | 42.84 | 36.60 |
| Recur · trace | 38.29 | 37.52 | 52.00 | 45.92 |
| Loop · plain | 61.71 | 35.54 | 62.67 | 46.39 |
| Loop · trace | 36.61 | 35.98 | 59.07 | 49.94 |
| Loop · proof | 36.45 | 35.78 | — | 49.73 |
| Loop · padded | 110.04 | 79.52 | — | 59.36 |
| Mixed · plain | 16.38 | 10.32 | 15.92 | 12.00 |
| Mixed · trace | 10.67 | 10.27 | 15.55 | 13.79 |
| Mixed · proof | 10.49 | 10.57 | — | 13.95 |
| Mixed · padded | 26.37 | 18.90 | — | 21.00 |
| Sum · plain | 1.41 | 1.43 | 1.50 | 1.08 |
| Sum · trace | 7.43 | 1.88 | 2.25 | 2.20 |
| Sum · proof | 7.59 | 2.28 | — | 2.27 |
| Sum · padded | 23.01 | 2.25 | — | 2.37 |
| Fib · plain | 4.88 | 4.55 | 2.64 | 3.47 |
| Fib · trace | 8.65 | 5.24 | 3.87 | 4.87 |
| Fib · proof | 7.65 | 5.33 | — | 4.69 |
| Fib · padded | 22.29 | 5.10 | — | 4.61 |
| Multiply · plain | 27.49 | 26.11 | 25.91 | 22.46 |
| Multiply · trace | 28.53 | 24.26 | 24.30 | 22.26 |
| Multiply · proof | 28.35 | 24.00 | — | 22.01 |
| Multiply · padded | 42.95 | 24.39 | — | 22.46 |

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
git worktree add --detach ../cairo-c 83e9391a156e594d54255e66b0afac9fbee9fd21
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
