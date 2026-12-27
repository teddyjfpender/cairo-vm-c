# Reproducing the measurements

Run from `cairo-vm-c/` on Linux. Pick one allowed CPU using
`python3 -c 'import os; print(os.sched_getaffinity(0))'`. The driver pins
itself and its children. Use a new output directory for every invocation.

## Block execution

Follow [serial block scaling](contracts/README.md#serial-block-scaling)
to prepare matched C checkouts, run the live Rust comparison and check
the archived CPU workloads by height. See the [block tables](results/blocks/tables.md)
for results from this optimization pass.

## Portable release

The C core uses the C89 language checks in the Makefile. For comparisons
with Rust's one-codegen-unit fat LTO release, enable link-time optimization
for C as well. The default make flags work for a quick local run.

```sh
export CARGO_TARGET_DIR="$PWD/build/cargo-generic"
unset RUSTFLAGS
cargo build --release --locked --manifest-path bench/rust/Cargo.toml
make -j4 all drivers build/meter.so build/routes.so \
  CFLAGS="-O3 -flto=2 -fno-semantic-interposition"
python3 -B bench/suite.py --cpu "$CPU" --output build/portable
```

This runs the four CPU workloads in [compare.py](compare.py) including
the reference, fast and generated C engines. It checks every execution
stack cell at eight prefixes per workload and a separately computed
terminal digest for each timed run. The primary clock is the monotonic
wall time of instruction execution. Reports also contain whole-process
times and process peak RSS. Pages first written during execution count
toward the inner clock. Both sides load the program before timing.
C prepares its plan and reserves virtual stack capacity at setup. Rust
decodes each reached instruction on first use and grows its stack inside
the timer. The C reference interpreter still decodes on every step. The
generated arm excludes code generation, compilation and linking.

## All workloads

Obtain the optional public inputs using [the contract instructions](contracts/README.md)
and generate the assigned requests following [the archive instructions](../tools/lean_assigned.md).
Pass the directory of compressed fixtures, **compiled** CASM token and
account, Ekubo release directory, and directory containing the two
assigned requests. Supply only the paths needed for the desired comparisons.

```sh
python3 -B bench/suite.py --cpu "$CPU" --output build/full \
  --fixtures "$FIXTURES" --erc20 "$ERC20" --ekubo "$EKUBO" \
  --account "$ACCOUNT" --assigned "$ASSIGNED" --samples 15
```

* `--fixtures` adds five isolated entries, a signed Argent call sequence,
  and both fresh STRK payment distributions. `--erc20` adds the compiled
  OpenZeppelin token for the two payment distributions and, with fixtures,
  an extra isolated entry. Each payment sample contains 64 transfers.
* `--ekubo` with `--erc20` adds interleaved 32-trader swap batches over
  eight routes and one route, then 64 alternating trades over eight routes.
  `--account` adds a batch with account execution. Each interleaved sample
  covers all five timing arms. Fifteen samples balance the first positions.
* `--assigned` adds warm replay of both sets of assigned memory. The C and
  Rust drivers check each register sequence. These two reports use thread
  CPU time. They omit initial state loading, hint execution and storage.
* `--skip-cpu` omits the four standalone CPU workloads.

Use separate targets and output directories for CPU-specific builds.
The following alternative permits a compiler extension for wide products.

```sh
export CARGO_TARGET_DIR="$PWD/build/cargo-native" RUSTFLAGS="-Ctarget-cpu=native"
cargo build --release --locked --manifest-path bench/rust/Cargo.toml
make -j4 all drivers build/meter.so build/routes.so \
  CFLAGS="-O3 -march=native -flto=2 -fno-semantic-interposition -DCVM_USE_INT128"
```

The published `strict` comparison uses the same native flags and Rust
binaries with `-DCVM_USE_INT128` removed from the C build.

Run the same suite command with a new `--output`. Do not rebuild while
running it. A successful invocation writes a manifest last, including
C flags, the current RUSTFLAGS environment value, input and binary hashes,
and hashes of every raw report. The Rust flags are recorded from the
environment, so keep the same variables for build and run. Report wall
and thread times separately. The load-excluded Rust host comparison,
load-inclusive one and warm repeated input results answer different
questions. No result measures consensus, database commits or proving.

## Optional route profiles

For a separate profile-guided comparison use GCC and the Rust recipe in
[contracts/README.md](contracts/README.md#optional-native-rust-profile-guided-build).
Use the same native flags for the C profile and ordinary C library.
Run the following commands inside the Rust recipe's
subshell after the profile-use build so `$peer` remains set.

```sh
make -j4 profile-routes EKUBO="$EKUBO" ERC20="$ERC20" \
  CFLAGS="-O3 -march=native -flto=2 -fno-semantic-interposition -DCVM_USE_INT128"
CVM_ROUTE_BUILD=profile taskset -c "$CPU" python3 -B bench/contracts/trades.py \
    "$EKUBO" "$ERC20" --live "$peer" --interleave --samples 15 \
    --routes 8 1 --component-cache 512 --json build/swaps-both-pgo.json
```

Both training jobs use nine alternating traders on eight paths. The C
training run includes setup and the same correctness probes, with the
instrumented C host handling all four C arms. The Rust peer observes
the Rust side of the same job. Training and evaluation inputs overlap.
Discard training timings. Rebuild the profile after any source change.
The ordinary library and the default `routes.so` do not use this profile.

## Audit and summarize

```sh
python3 -B bench/report.py build/full
```

The reader checks each raw report against its local manifest, requires the
declared number of positive finite measurements, and computes the table
from the observations. Supply several directories to compare builds.
Checksums catch accidental edits and incomplete transfers. They do not
authenticate an untrusted manifest.

* Rust/C uses the median of sample ratios for CPU, transfers and rotating
  swap batches. For isolated calls, the signed sequence and assigned
  replay it divides the two medians because those arms run separately.
  The last column uses the load-inclusive Rust times where available.
* The p95 column uses the nearest rank across samples. For payments the
  statistic is over 64-transfer batch averages, and isolated entries
  average `--repeats` calls per sample. Neither measures the slowest
  individual calls. Swap times cover the entire batch.
* `CPU ms` denotes thread-clock sums. The other rows use wall time.
  Only compare arms within the same workload, build and clock.

## Host instructions per Cairo step

Use the ordinary non-LTO build with Valgrind and its development headers
installed. Run this separately from the wall-clock suite.

```sh
make -j4 all drivers build/count.so
python3 -B bench/instructions.py --json build/ir.json
python3 -B bench/contracts/count.py "$FIXTURES" --json build/archived-ir.json
```

Callgrind's Ir event estimates dynamic user-space instructions on the
instrumented build. It is distinct from a hardware counter of retired
instructions. The standalone driver toggles collection on `cvm_run`.
The five-entry driver uses explicit instrumentation in a separate shared
library to avoid relying on Callgrind recognizing calls via libffi.
The probe counts a small amount of C wrapper code. Its measurements
exclude Python, class loading, preparation of the table, and comparison.
All three runs check the step count, final registers and data memory.
The denominator is the **sum** of the five entry step counts.

| Mode | Counted region |
| --- | --- |
| assigned | `cvm_run` checking a complete memory assignment |
| deduction | `cvm_run` with host and builtin witnesses supplied and CPU results left for deduction |
| entry | `cvm_frame` of [contracts/frame.c](contracts/frame.c), a driver outside the library, including reset, input seeding, typed hints, builtin work, bounded syscalls and final checks |

The commands do not change production flags or link Valgrind into the VM.

## Compare the goals

```sh
python3 -B bench/targets.py build/full build/native --pgo build/swaps-both-pgo.json
```

Pass one or more **complete** suite directories. The optional `--pgo`
accepts the raw JSON from an interleaved swap run with the same sample
count. It can be supplied multiple times. For an ANSI C profile use the
same native compiler flags without `-DCVM_USE_INT128` during the entire
C build and profile generation.

This command checks that the available workload identities agree across
builds. These include the final CPU digests, input artifacts, signed
transaction, per-batch payment digests, swap receipts and counts, and
assigned request hashes. Profiled runs must match both swap distributions.
It reports separate goals for median latency and the 10× speedup against
execution-only Rust. The two latency goals use the average per payment in
a 64-transfer batch of distinct wallet pairs and the total for 32 serial
two-hop trades spread across eight routes. The tool displays misses and
returns an error on malformed or inconsistent work. It never substitutes
repeated identical-input measurements for a fresh workload.

## Auditing the checked-in run

Use `make check-results` to verify the [published data](results/README.md)
without any external fixtures. It includes all three suites,
two paired profile runs, and the instruction-count observations.
`python3 -B bench/release.py` writes the derived Markdown table to standard
output. A goal miss is displayed explicitly. It does not fail the audit.
A changed report, a different workload or a stale table does fail it.
