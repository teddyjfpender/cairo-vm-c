# Measuring the speed

```sh
make bench
```

This compares the C VM with [cairo-vm](https://crates.io/crates/cairo-vm)
4.0.0, the newest release of the Rust VM behind Starknet's Blockifier.
(`blockifier` 0.21.0-rc.1 itself still uses 3.2.0.) It needs Linux or macOS, a C
compiler, Python 3.11 or later and Rust. Everything it runs is in this
repository or on crates.io. On four cores the first run takes about 13
minutes, nine of them to compile the Rust side twice. Install Valgrind to also
get instruction counts.

[The stored result](public/results/github-runner.md) has every number and
[the raw times](public/results/github-runner.json) are beside it. **It comes
from a shared GitHub machine.** Read it to see where C is far ahead and where
it is not. On another CPU the ratios move: one earlier version of the programs
gave 0.62 on one machine and 0.81 on another for the hashes of the portable
build.

## What runs

[One contract](public/contract/src/lib.cairo), written for this benchmark and
compiled with Scarb 2.22.0, called in five ways. The C side is
[one small program](public/drive.c) around `cvm_worker_call`, with the prices
of Starknet 0.14.4 and the default limits, except for the cache (see below):

| Call | What it stresses |
| --- | --- |
| Integer arithmetic | The instruction loop, range checks and integer division hints |
| Dictionary | 200 reads and 200 writes of a `Felt252Dict`, then its squash |
| Token transfer | Ten syscalls, four storage keys and one event in only 327 steps |
| Signature check | One ECDSA check, so mostly curve arithmetic |
| Pedersen and Poseidon | 100 hashes of each kind, so mostly the hash code itself |

There are two builds, and the Rust side gets the matching flags:

* **portable**: strict C89 for any 64-bit machine, with `-O3 -flto=auto`, all
  C files in one step. Plain `make` has `-O3` without `-flto`. Its field arithmetic has no 128-bit integers, which is why it loses on hashes.
* **tuned**: x86-64-v3 with ADX, and 128-bit integers in C. This is a fixed
  CPU level and not `-march=native`, so the binary can be shipped. On ARM both
  sides do use the flags of the machine.

## Why you can trust the numbers

1. **The same result first.** Both VMs must report the same steps, syscalls,
   gas, return value, storage writes and events. Otherwise nothing is timed.
   One call of each kind of the mix below is compared as well, without timing.
2. **The same core, taking turns.** The report gives the median of 24 pairs and
   its 95% bootstrap interval. The side that goes first changes every time.
   Every sample is a new process, because the place of a process in memory
   changes its speed by up to 2%.
3. **The noise is known.** Each program first runs against a second copy of
   itself. When the two differ by more than 2%, the report says so and prints
   no headline, and the chart cannot be made.
4. **No average over the calls.** One would hide the weak ones.
5. **A fair opponent.** cairo-vm is the published crate, built with fat LTO.
   Its hints run in StarkWare's own `cairo-lang-runner`, the code that
   Blockifier uses, and it gets the mimalloc allocator.

"Times as fast" leaves out what Rust needs to set up a call: a new runner, and
the program copied into its memory. The C time always includes its set-up. An
embedder pays for both, which is the column "With Rust's set-up". The
instruction counts also cover the whole call on both sides. The signature check
needs random curve points. C makes them from the seed of the request inside the
timed call, Rust gets the same points ready-made.

Two costs lie outside: C prepares a class once, when it is loaded, and cairo-vm
decodes an instruction when a call first reaches it. The other parts of a node,
such as the database and the fee, are not measured at all.

```sh
make bench BENCH="--build portable --pairs 6"   # a quick look, no headline
make bench BENCH=--check-only                   # compare the results only
python3 bench/public/report.py build/bench/result.json
```

After a new stored result, `report.py RESULT --write` makes its table and the
chart of the README. `make check-results` fails when they differ from the data.

A worker normally keeps 4096 Pedersen results from one call to the next. The
benchmark repeats the same call, so C would find nearly all its hashes there
while Rust computes them. It therefore keeps one result, which never helps from
call to call. That is hard on C: it computes the 100 Pedersen hashes twice, in
the run and in the check at its end, where a normal worker finds them the
second time.

## Where the time goes in real blocks

```sh
make mix            # needs Valgrind
```

The five calls above are extremes. `make mix` runs calls of the same contract whose
instructions are spread over the parts of the VM as in 100 mainnet blocks, and prints how
far each part is from [the profile of those blocks](crypto/round3/data/ic-release.json).
Nothing of the blocks themselves is in it. [bench/public/mix.py](public/mix.py) says which calls
and how many. The mix is the score for [speed research](../research/README.md).

## The speed check on pull requests

`make check-speed` counts the instructions of the five calls with Valgrind and
fails when one needs over 0.1% more than [the baseline](public/baseline.json). A
sixth row is the first call with `CVM_COUNT_HOLES`, which steps-metered classes
always pay for. Five more rows are the small programs of
[loops.c](public/loops.c): the main loop, one hint that the loop runs itself,
and the general handler of all others with a system call and with a dictionary.
[rows.c](public/rows.c) adds two kinds of instructions that a loop can run in groups.
Its rows with `traced` and `proof` are the same work while the VM records the
registers before each step. `proof` has no table of hints, as in `cvm_proof_run`.
Counts stay the same on a busy machine, times do not. When a change is worth
the cost, say why in the commit and store the new counts with
`make check-speed UPDATE=1`. They depend on the compiler: with another one the check lets 2%
pass and says so. To store new counts from another system, take the file `new-baseline` from the failed run on GitHub.

## On a quiet machine

Use a dedicated x86-64 Linux server, not a virtual one: 4 or more cores, 16 GB
of memory, 20 GB of disk, Ubuntu 24.04 and a CPU with AVX2, BMI2 and ADX.
Nothing else may run on it. [quiet.sh](public/quiet.sh) fixes the clock speed,
rests the second thread of the core, refuses a busy machine and runs two full
batches of 40 pairs, the second in reversed order. It puts the settings back
at the end and fails when the batches differ by more than 2%. Allow half an
hour, compiling included.

```sh
sudo apt-get install -y build-essential python3 valgrind   # and rustup
make bench-programs
sudo bench/public/quiet.sh public 3 build/quiet "Dedicated server"
```

### The private mainnet comparison

The 100 mainnet blocks and the signed swaps compare with Perseverance's own
VM. They need inputs that are not in this repository. Prepare them as the
[window report](perseverance/results/window.md#reproduce) and the
[swap guide](contracts/signed_swaps.md#reproduce) describe, then set:

| Variable | Input |
| --- | --- |
| `ORACLE` | `tools/oracle` of cairo-vm-lean at `804f25e7`, with the fixtures of blocks 20,061,000 to 20,061,099 and their state proofs |
| `CONSTANTS` | `blockifier_versioned_constants_0_14_4.json` of the sequencer at `4e8183bc` |
| `LIVE` | The program `live` of [bench/rust](rust), built on that machine against Perseverance's cairo-vm |
| `EKUBO` | The folder with the compiled Ekubo v5.1.0 classes |
| `ERC20` | The compiled OpenZeppelin token, `erc20.casm.json` |
| `ACCOUNT` | The compiled OpenZeppelin account, `account.casm.json` |

```sh
make CC=clang CFLAGS="-O3 -march=native -DCVM_USE_INT128" all build/routes.so build/window-meter.so
sudo -E bench/public/quiet.sh window 3 build/quiet-window
```

Each of the two batches has 20 pairs of the whole window and 20 of the swaps.
Compare `paired_median` in `window-1.json` and `window-2.json` before you quote
either.

## Compact memory for plain programs

[The compact worker](../include/compact.h) takes the same compiled
`CvmProgram`, segment capacities and public values as the ordinary
CPU. Use `cvm_compact_new(program, caps, n)` and the `cvm_compact_*`
functions on this handle. Only the base CPU is available. Use the
ordinary worker for extensions, hints, builtins, contracts, temporary
segments, generated modules and proof preparation.

Each mutable slot takes 32 bytes instead of 40 on LP64. A zero top
limb marks an empty slot. Numbers have one added to that limb, so a
stored field zero is distinct from a hole. Pointers have an all-ones
top limb. This is private storage. The public values, program image,
trace rows and exported formats keep their original layout. Peak RSS
also includes the program, allocator and process, so measure it separately.

```sh
make -j4 drivers build/test-compact build/test-paths
build/test-compact && build/test-paths
build/speed fib 500004 fast
build/speed fib 500004 compact
build/real recur 500004 compact
```

The first field of a driver result is elapsed nanoseconds inside the
run. The rest are the completed steps, PC segment and offset, AP, FP
and a digest of the execution segment. For all four workloads, cell
comparisons with Rust, fresh process times and peak RSS, run

```sh
cargo build --release --locked --manifest-path bench/rust/Cargo.toml
python3 -B bench/compare.py --engine fast compact --steps 500004 --samples 9 --json build/compact.json
```

For mixed instructions, pre-step rows and padded or STWO proof preparation,
see [the span measurements](spans.md). They include reset and setup of a
warm worker and compare all outputs against the checked interpreter.

## Older measurements

The [release tables](results/README.md) and the
[Perseverance reports](perseverance/README.md) come from other drivers.
`make check-results` recomputes their tables from the raw data. To repeat the
release suite, pass the inputs that you have:

```sh
cargo build --release --locked --manifest-path bench/rust/Cargo.toml
make -j4 all drivers build/meter.so build/routes.so CFLAGS="-O3 -flto=2 -fno-semantic-interposition"
python3 -B bench/suite.py --cpu "$CPU" --output build/full --fixtures "$FIXTURES" \
    --erc20 "$ERC20" --ekubo "$EKUBO" --account "$ACCOUNT" --assigned "$ASSIGNED"
python3 -B bench/report.py build/full
```

For the native variant add `-march=native -DCVM_USE_INT128` to `CFLAGS` and
set `RUSTFLAGS="-Ctarget-cpu=native"`. [bench/contracts](contracts/README.md)
explains the inputs, the profile-guided variant and the block tables, and
[this guide](../tools/lean_assigned.md) the `--assigned` requests.

### Host instructions per Cairo step

```sh
make -j4 all drivers build/count.so
python3 -B bench/instructions.py --json build/ir.json
python3 -B bench/contracts/count.py "$FIXTURES" --json build/archived-ir.json
```

Valgrind counts the instructions inside `cvm_run`, or inside `cvm_frame` of
`bench/contracts/frame.c` for the contract entries. The script divides them by the Cairo steps.
