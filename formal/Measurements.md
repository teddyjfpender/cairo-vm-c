# Cost of checked C execution

## Source checks and performance on the updated parent

[Raw pairs and SHA-256 digests](source/samples.json) include every sample
of the completed runs. GCC 14.2.0 used `-O3 -march=native -DCVM_USE_INT128`
on a shared AMD EPYC 9V74 guest. Each series alternates execution order,
baseline first on sample 0. The ratio column is the median of paired
baseline time divided by candidate time. It can differ from the ratio
of column medians.

| Workload | Unit | Baseline median | Candidate median | Paired ratio | Candidate faster |
| --- | --- | ---: | ---: | ---: | ---: |
| Fresh public write, including reset | ns/write | 5.9884 | 5.6386 | 1.073× | 15/21 |
| Equal public write | ns/write | 10.4744 | 5.1296 | 1.990× | 21/21 |
| Word × RC128 multiplication | ns/product | 3.4480 | 3.2196 | 1.089× | 20/21 |
| 100-block window | ms/sweep | 507.63 | 510.83 | 1.050× | 6/12 |

**The public equal-write speedup is reproducible in this test. A block
speedup is inconclusive.** The window ratios range from 0.76× to 1.32×.
The full-window comparison is against #232 at 137960f0
with #240 at ecc1934b.
It sums the existing window host's per-frame thread CPU time, excluding
callbacks, on CPU 7. All 12 pairs matched every block journal, step count,
frame count, cache evidence and priced resource summary. The first pair
also checked every transaction and final block root. The 374 transactions
include 95 reverts. The opt-in journal host has a separate correctness
suite. Two earlier attempts ended when a worker exited without a complete
series. The driver now releases root state and collects callback cycles
between sweeps outside timing, and reports early exits explicitly.

[The kernel benchmark](source/speed.c) measures 1,024 rounds of 4,096
operations using process CPU time on CPU 6. It checks return codes, final
cells and all product limbs. Both binaries use the same headers and archive.
Only the two named translation units come from the compared revisions.
Run from this checkout's `cairo-vm-c` with a clean `common` worktree's
`cairo-vm-c` at `a0e1449cdba411aad444a7d4fe9187891c31cb7e`.

```sh
set -eu
native="-O3 -march=native -DCVM_USE_INT128"
make -C "$common" CFLAGS="$native" all
mkdir -p build
for rev in 562fee51361cef0a66ad366734ad91c53de45aec 153b866e80ed404c9addc4fc48e62181b613ed57
do
    for src in store felt
    do
        git show "$rev:cairo-vm-c/src/$src.c" >"build/$rev-$src.c"
    done
    cc $native -std=c89 -Wall -Wextra -Werror -pedantic-errors -I"$common/src" -I"$common/include" \
        formal/source/speed.c "build/$rev-store.c" "build/$rev-felt.c" \
        "$common/build/libcvm.a" -o "build/bench-$rev"
done
python3 -B formal/paired.py source build/bench-562fee51361cef0a66ad366734ad91c53de45aec \
    build/bench-153b866e80ed404c9addc4fc48e62181b613ed57 --samples 21 --cpu 6
```

For the window use the inputs below, build both worktrees with the same
native flags and targets `all build/routes.so build/window-meter.so`, then run

```sh
python3 -B formal/window_check.py "$oracle/fixtures" "$constants" --oracle "$oracle" \
    --baseline "$parent" --engine "$candidate" --samples 12 --cpu 7
```

## Native clock diagnostic on the integrated branch

The [native frame clock](../bench/contracts/window_clock.c) added on #232
also excludes the Python boundary overhead around each syscall. We repeated
the 100-block comparison on 65eb17bb
against 91e7319f.
Both builds again agreed on all per-block evidence in every sweep and the
full root sequence on the first pair. Their shared libraries and the
fixture digests are recorded with [all twelve pairs](source/samples.json).

**This run favored the parent.** The baseline median was 469.93 ms and
the candidate median was 494.13 ms. The median paired ratio was 0.945×
(0.646–1.392×), with 3 of 12 faster pairs. Treat this as a possible
regression. The primary and diagnostic runs differ in revision as well
as clock boundaries. Neither establishes a throughput gain for this window.
Static copy counts cannot explain how much CPU time a path saves.

Build `build/window-clock.so` in both worktrees alongside `all`,
`build/routes.so` and `build/window-meter.so`. Run the same window
command with both revised paths and `--native-clock`. The driver checks
that both processes used the requested clock and returned positive times.
The default remains the existing Python-boundary clock.

## Link-time optimization on the same window

The most promising whole-window change in this experiment was enabling
two existing release flags together. The first comparison holds the C VM
and host source fixed across revisions `91e7319f` and `c960ccdc`. It
adds `-flto=2 -fno-semantic-interposition` to the native GCC flags above.
This permits cross-file optimization and assumes internal calls need
not honor a different interposed definition. Use it only in builds that
support that assumption. The standard library build remains unchanged.

The second comparison gives both #232 and #240 the identical optimized
flags. Both experiments used the native clock, CPU 7 and 12 alternating
pairs. The [raw data](source/samples.json) records every pair, build
stamp and binary digest under `window_compiler` and `window_matched_lto`.

| Change | Median before | Median after | Median paired ratio | Range | Faster |
| --- | ---: | ---: | ---: | ---: | ---: |
| #240 native → #240 native with LTO and local binding | 600.08 ms | 539.97 ms | 1.127× | 0.830–1.474× | 10/12 |
| #232 → #240, both with LTO and local binding | 493.42 ms | 487.97 ms | 1.011× | 0.823–1.474× | 7/12 |

Every sweep agreed on the per-block journal, counts, cache evidence and
fees. The first pair of each experiment checked all roots. The compiler
comparison favors the optimized profile in both execution orders. In
the branch comparison, the medians split by order were 0.929× and 1.029×.
The shared guest was also running verification jobs. Absolute times vary
substantially between experiments. Only compare paired rows within a run.
There is no clear overall speedup attributable to this patch.

To repeat, build both clean worktrees with the following command.
For the compiler comparison, omit the final two flags for the baseline.

```sh
flags="-O3 -march=native -DCVM_USE_INT128 -flto=2 -fno-semantic-interposition"
make CFLAGS="$flags" all build/routes.so build/window-meter.so build/window-clock.so
```

Then use the native-clock command above. The existing
[release instructions](../bench/MEASURING.md) describe the other workloads.

### Require the checked window before comparing patches

For future same-flag comparisons, supply the scalar capture from
[the strict replay](../docs/loop.md). Each trusted checkout must have
the live CPU reader, the four shared libraries and the Makefile flag
stamp. The following command checks both builds against the pinned
witness in normal fast mode and in fast mode with register tracing.
It fails before timing on a mismatched stamp or witness. It checks
library hashes again before reporting the final ratio. The flag stamp
records command-line options. It does not attest compiler provenance.

```sh
python3 -IB formal/window_check.py "$oracle/fixtures" "$constants" \
    --baseline "$parent" --oracle "$oracle" --native-clock --cpu 7 \
    --samples 12 --checked-witness "$work/window"
```

The driver prints build evidence to stderr. Use a final summary only
after a successful exit. This mode requires matching flags, so omit
`--checked-witness` for an intentional flags experiment and check the
two builds individually. The 12-pair series above predate this extra
gate. A separate two-pair gate test on CPU 2 accepted both fast modes
for both builds, checked roots on the first pair and rejected mismatched
build flags and an empty witness in negative controls. The hashes matched
the prior 12-pair LTO experiment. See `checked_witness_smoke` in the raw
data. The Lean reader and its seven negative controls run separately.

### Check the library that was timed

The LTO candidate had SHA-256
`e8550463345e47c3dc7316626964126d0849e73548764118c6177381918e855e`.
The same shared library passed the following independent comparisons
with the historical Lean oracle. The CPU checks compare all registers,
cells, outcomes and committed counts. For the five contract frames the
host reconstructs extra cells, so these are conditional CPU comparisons.
The trace check also runs the native contract host and compares the
host outputs with the captured calls.

| Check | Observed |
| --- | --- |
| CPU, including the five contract frames | 7,055 matched, 2,273 executed and 4,782 rejected |
| C traces | 143 accepted, 11 mutations rejected |
| Builtins | 1,137 cases, 12 types |
| Runner and relocation | 126 cases, 14 layouts |
| Histories | 7 accepted with and without files, 36 mutations and 7 changed files rejected |
| Assigned memory | 844 cases, 135 successful and 709 errors |

Use the repository's historical Lean dependencies for this test, separate
from the strict v4 profile. The 46 CairoVM dependencies were compiled
directly with the pinned Lean compiler, Mathlib and upstream semantic
modules. The axiom audit checked 113 statements. Run with the resulting
`LEAN_PATH` or use the equivalent `make check-lean` in a populated
checkout. Omit both `--contracts` arguments to reproduce the smaller
default-build test (7,050 CPU cases and 138 valid traces).

```sh
python3 -B tests/lean_axioms.py --lean-bin lean
python3 -B tests/lean.py --lean-bin lean --stress --rounds 256 --contracts "$oracle/fixtures"
python3 -B tests/lean_trace.py --lean-bin lean --contracts "$oracle/fixtures"
for suite in builtins runner history assigned_errors
do
    python3 -B "tests/lean_$suite.py" --lean-bin lean
done
```

## Temporary segment finalization

[The finish harness](source/finish.c) measures a separate opt-in API.
It constructs two 16,384-cell permanent buffers on either side of a
one-cell buffer and a destination. A temporary cell holds a pointer to
itself. Each timed call resolves the pointer and moves the cell. In the
first case the permanent cells are all felts. The isolated case has a
single negative pointer in the middle buffer. The dense case has negative
pointers in all three buffers. All cells are checked after every round.
The timer excludes preparation and inspection. Each process averages 80
calls, with 17 alternating pairs on CPU 6.

| Permanent pointers requiring translation | Baseline µs | Interval µs | Paired ratio | Faster pairs |
| --- | ---: | ---: | ---: | ---: |
| None | 37.0125 | 34.5875 | 1.197× | 12/17 |
| Isolated | 36.5500 | 30.2250 | 1.353× | 14/17 |
| Dense | 106.7125 | 103.6750 | 1.067× | 12/17 |

An earlier implementation updated the interval on every pointer and
lost 11/17 dense pairs. The measured implementation updates once per
affected segment. It still scans all segments during preflight. Only the
second traversal can shrink, so dense improvements may be noise. The
100-block experiment above does not exercise this API.

Use a common clean archive at `ecc1934b` built with the flags above. Only
`temporary.c` varies. The [sample file](source/samples.json) records both
source hashes and all pairs.

```sh
git show cf6d6805a6cf066d305bb55e061cc6fe5e1239ff:cairo-vm-c/src/temporary.c > build/before.c
git show 8098e66bafd710a3afbeacaaca3b6ae903be4c37:cairo-vm-c/src/temporary.c > build/after.c
for build in before after
do
    cc $native -std=c89 -pedantic-errors -Wall -Wextra -Werror -Isrc -Iinclude \
        formal/source/finish.c "build/$build.c" "$common/build/libcvm.a" -o "build/finish-$build"
done
python3 -B formal/paired.py finish build/finish-before build/finish-after --samples 17 --cpu 6
```

## Earlier comparison against 2d2e44fb

These are paired C comparisons on a shared AMD EPYC 9V74 guest with
GCC 14.2.0, `-O3 -march=native -DCVM_USE_INT128`. The parent is
#232 at 2d2e44fb
and the measured C sources are 2df5cff0.
[All observations](samples.json) include the first pair and any outliers.
Within each pair the first build alternates, starting with the parent.
Times are column medians. Ratios are the median of parent time divided by
candidate time **within each pair**. Ratios above one favor the change.

## Isolated operations

Fifteen pairs each on CPU 6 using process CPU time. The compiler, input
generation, iteration counts and checks are the same within each pair.

| Operation | Unit | Parent | Candidate | Paired ratio | Faster pairs |
| --- | --- | ---: | ---: | ---: | ---: |
| AP[-1] copy | ns/step | 3.5346 | 1.0244 | 3.31× | 15 |
| AP[-1] copy via class runner | ns/step | 3.4351 | 0.9980 | 3.37× | 15 |
| Flat memory export | ns/cell | 4.6194 | 1.6730 | 2.71× | 15 |
| u64 division with CASM checks | ns/call | 307.71 | 226.32 | 1.35× | 15 |
| Squash initialization, equal keys | µs | 262.300 | 9.457 | 27.57× | 15 |
| Squash initialization, sorted large keys | µs | 254.243 | 9.262 | 27.11× | 15 |
| Squash initialization, shuffled byte keys | µs | 268.575 | 16.340 | 16.87× | 15 |
| Squash initialization, shuffled wide keys | µs | 241.940 | 213.695 | 1.09× | 11 |
| Squash initialization, descending keys | µs | 249.377 | 226.230 | 1.15× | 13 |

[Copy and export](throughput.c) execute 4,096 consecutive feedback
instructions 4,000 times, with VM reset, input write, step count and AP
checks. The class runner has an empty hint table. Export traverses 8,193
dense cells 4,000 times and checks the checksum on every pass. These are
deliberately favorable layouts.

[DivMod](hints.c) executes 250,000 complete short calls including input
generation, checked return, range validation and result comparison.
[Dictionary setup](dict.c) repeats 400 times on preloaded 4,096-row
access logs after warm-up. Both dictionary objects use the candidate's
library for all other operations, including temporary-segment support in
the untimed tests. This isolates cursor preparation. Entry construction,
traversal and CASM squash constraints are outside that clock. The two
general-key cases still use heapsort. The earlier portable experiments in
[Dict.md](Dict.md) and [Hints.md](Hints.md) use a different parent and flags.

## Archived mainnet window

**No dependable whole-window speedup was established.** Across 12
alternating pairs the candidate won 7. The median paired ratio was
1.022× with individual ratios from 0.773× to 1.393×. The separate
column medians went the other way, 670.493 ms for the parent and
677.477 ms for the candidate. This workload spends only part of its
time in the changed paths. The isolated improvements should not be
multiplied into published node or VM comparisons.

As a sensitivity check, earlier experiments with a different dispatcher
on parent `fe627fd2` gave 0.958× over 12 pairs and 1.064× over six.
Those earlier results are excluded from the table and the current raw
samples because they compare different binaries.

Each sweep re-executes blocks 20,061,000–20,061,099 using the shared
[host and archived workload](../bench/perseverance/results/window.md).
The clock counts C execution between callbacks, excluding host work,
setup, resource reconstruction and root computation. Both workers must
match the same per-block journal digests, steps, frames, cache counters
and transaction counts, plus the aggregate fee-vector digest. On the
first pair each worker also independently recomputes and checks all 100
roots. The two persistent workers run sequentially on CPU 7. Each sweep
starts from the captured parent state.

The window has 374 transactions, 95 reverts, 4,113,856 steps, 3,837
frames including 497 discarded, and 1,525 surviving events. This is
evidence about this workload under the existing window host. The new
opt-in nested call host is checked separately by the [call suite](Calls.md).
No node throughput or new Rust comparison is implied.

## Reproduce on Linux

Run `make check-formal` first. Set `parent` to the parent checkout's
`cairo-vm-c` directory and run from the candidate directory. Pick CPUs
available on your machine. Use trusted checkouts, fixtures and oracle
code. The Python drivers import modules from those checkouts.

```sh
set -eu
native="-O3 -march=native -DCVM_USE_INT128"
flags="-std=c89 -pedantic-errors -Wall -Wextra -Werror $native"
make -C "$parent" CFLAGS="$native" all build/window-meter.so
make CFLAGS="$native" all build/window-meter.so build/formal-throughput
cc $flags -I"$parent/include" formal/throughput.c "$parent/build/libcvm.a" -o build/base-copy
cc $flags -I"$parent/include" -Ibuild formal/hints.c "$parent/build/libcvm.a" -o build/base-hint
cc $flags -Iinclude -Ibuild formal/hints.c build/libcvm.a -o build/new-hint
cc $flags -Iinclude -Isrc formal/dict.c "$parent/src/dict.c" build/libcvm.a -o build/base-dict
cc $flags -Iinclude -Isrc formal/dict.c src/dict.c build/libcvm.a -o build/new-dict
build/base-hint && build/new-hint && build/base-dict && build/new-dict
python3 -B formal/paired.py throughput build/base-copy build/formal-throughput --cpu 6
python3 -B formal/paired.py hints build/base-hint build/new-hint --cpu 6
python3 -B formal/paired.py dict build/base-dict build/new-dict --cpu 6
```

Use #229
at `804f25e7be81934143bfda3439a732cf109b9023` for `V4` and Perseverance
at `f358b43cd5554214ccc314d3e473b9a5781ae79b` for `PERSEVERANCE`.

```sh
oracle="$V4/tools/oracle"
constants="$PERSEVERANCE/protocol/execution/blockifier/resources/blockifier_versioned_constants_0_14_4.json"
python3 -B formal/window_check.py "$oracle/fixtures" "$constants" \
    --baseline "$parent" --oracle "$oracle" --samples 12 --cpu 7
python3 -B tests/live_window.py "$oracle/fixtures" --constants "$constants" --oracle "$oracle"
python3 -B bench/contracts/native.py "$oracle/fixtures" --samples 4 --repeats 100
```
