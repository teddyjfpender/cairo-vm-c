# Prepared class runs and native curve and hash kernels

The [integrated measurements](https://github.com/teddyjfpender/cairo-vm-c/tree/perf/compiled-runs-blockifier/bench/crypto/compiled-runs)
cover the prepared-copy fix, batched Pedersen and the V3 hash scheduler.
The [full receipt comparison](https://github.com/teddyjfpender/cairo-vm-c/blob/perf/compiled-runs-full-receipts/blockifier/oracle/full_receipts.md)
separates native execution from retention and encoding.

[Earlier dispatch results](dispatch.md) include the direct Perseverance comparison,
two 100-block series and a connected 200-block replay. The measured VM
passes all 52 local instruction budgets. Execution remains below the
10× target. [Earlier measurements](round-two.md) preserve the intermediate
build that missed four instruction limits and regressed in parallel.

## First round

The
[host comparison](https://github.com/teddyjfpender/cairo-vm-c/blob/dbc06afcbce7ee151e10b4ec411ab00ddb7636ae/blockifier/oracle/crossed.md)
previously measured 4.791× and 4.904× on 100 blocks against Perseverance.
Those are earlier builds. The new public tests below use signed payloads
and controlled synthetic work. No percentage from those runs is extrapolated
to mainnet.

| Revision | Purpose |
| --- | --- |
| `1def5eb55258f6f757caa9e7ab2a8bcaff862f14` | #36 control, including its existing arithmetic and hash optimizations |
| `d8df2c44dc6391056f1ac3eae1b9297113329c71` | Measured candidate |
| `dbc06afcbce7ee151e10b4ec411ab00ddb7636ae` | #33 host, fixtures and Rust adapter used unchanged on both sides |

[Paired measurements](measurements.json) preserve all 63 driver rows from
each of five runs on four CPU models, the C execution comparisons, the instruction
counts and the public Rust summaries. The linked jobs contain the commands
and print the same results. The C and Rust measurements use separate jobs.
Compare ratios within a job. While the CI artifacts are retained,
the [signed samples](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196404321/artifacts/18011675201)
and [VM samples](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196404321/artifacts/18010616424)
also include individual trials.

## Public Rust and typed signed transactions

[Signed comparison](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196404321/job/161407800743) on AMD EPYC 7763 64-Core Processor using the default allocator. Rust ms is the median from the candidate's paired Rust runs. Each Rust/C ratio uses the Rust runs paired with that particular C revision. The last column is the median within-process-pair C speedup.

| Tx | #36 ms | New ms | Rust ms | Prior Rust/C | New Rust/C | #36 / new |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | 1.237 | 1.079 | 9.943 | 8.07× | 9.22× | 1.15× |
| 32 | 6.394 | 5.398 | 79.507 | 12.41× | 14.73× | 1.18× |
| 128 | 23.402 | 19.386 | 329.239 | 14.04× | 16.98× | 1.21× |

Applying the #33 glibc settings to both executors in a separate pass gave Rust/C ratios of 13.49×, 23.32×, 26.98× for the same counts. At 128 transactions that changed Rust from 329.24 to 526.47 ms and C from 19.39 to 19.51 ms. The allocator effect is separate from the VM change.

The benchmark clocks already signed Invoke V3 payloads, including a paid
revert every fourth transaction. Each Rust binary uses the same pinned
Blockifier 0.21.0-rc.1 and Cairo VM 3.2.0. Cargo resolves the C bindings
and native sources to the selected VM. Both bridge binaries must differ.
Six process pairs alternate which revision runs first. Within each process
four rounds alternate C-first and Rust-first. Each timed output is
checked by the existing Rust bridge. Its checks cover the host's compact
receipt and resulting effects. Rust builds execution information beyond
those fields. Signing inputs and checking equivalence are outside the
timers. These times exclude full native call capture, persistence and
proving. They cannot settle a full-receipt or node-level claim.

## C execution and phase profiles

The uninstrumented C test checks byte-identical signed traces and runs
a deployment, transfer and paid revert. Eleven alternating pairs each
use the median of 50 rounds. The two heavy workloads below include
phase counters. Times in milliseconds are medians, and ratios are the
median of the within-pair ratios. The columns can therefore differ
slightly from dividing the two displayed medians.

| AMD EPYC 9V45 | #36 ms | New ms | Speedup | Interquartile range |
| --- | ---: | ---: | ---: | ---: |
| Signed three-transaction workload | 0.579 | 0.504 | 1.153× | 1.137–1.162× |
| Heavy synthetic, one worker | 6.225 | 5.567 | 1.123× | 1.103–1.127× |
| Heavy synthetic, four workers | 2.937 | 2.635 | 1.105× | 1.087–1.131× |

[EPYC checked job](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196404321/job/161407800752) and
[Xeon 6975P-C replication](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196068001/job/161406703583) used GCC 13.3.0.
The Xeon used the identical runtime at `3d59fc48dfbd`.
The subsequent edits changed the validation harness. On Xeon the
corresponding three ratios were 1.191×, 1.125× and 1.084×.

## Where the time changed

| Operation | EPYC 9V45 | Xeon 6975P-C | EPYC 7763 |
| --- | ---: | ---: | ---: |
| 128 × 128-bit felt multiplication | 3.465× | 2.837× | 3.572× |
| Full-width felt multiplication | 1.184× | 1.192× | 1.387× |
| Felt square | 1.300× | 1.320× | 1.527× |
| Field division | 1.011× | 1.003× | 0.995× |
| EC_OP fresh full scalar | 1.263× | 1.334× | 1.274× |
| EC_OP generator | 1.433× | 1.434× | 1.454× |
| EC_OP repeated base | 1.616× | 1.677× | 1.663× |
| ECDSA valid signature | 1.195× | 1.319× | 1.260× |
| Pedersen varying both inputs | 1.056× | 1.128× | 1.078× |
| Pedersen fixed right | 1.681× | 1.773× | 1.699× |
| Single Poseidon | 1.416× | 1.378× | 1.354× |
| Eight independent Poseidon rows | 3.873× | 4.417× | 1.328× |
| Eight independent rows with session cache | 3.774× | 4.299× | 1.326× |
| Metered repeated interval | 2.463× | 2.731× | 2.816× |
| Metered noncontiguous copies | 1.143× | 1.229× | 1.165× |
| Metered mixed appends | 1.079× | 1.146× | 1.097× |
| Hash contract | 1.243× | 1.298× | 1.152× |
| Signature contract | 1.086× | 1.124× | 1.072× |
| Arithmetic contract | 1.013× | 0.992× | 0.998× |
| Dictionary contract | 0.995× | 0.998× | 1.022× |
| Transfer contract | 1.035× | 1.059× | 1.028× |

The [EPYC 7763 run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52198315040/job/161413984914)
used scalar execution for all application rows. Its vector arithmetic
tests use a software model. The 9V45 and 6975P-C runs executed native
IFMA instructions. Two more replications used the
[Xeon 6975P-C](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52197187335/job/161410299505) and
[Xeon 6973P-C](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196540994/job/161408242607).
Across the five jobs, the signed three-transaction speedup was 1.15–1.19×
and the four-worker profile speedup was 1.04–1.12×. These are observed
ranges on shared runners. A [later test-only rerun](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52199800129/job/161418736822)
on EPYC 9V74 measured 1.171× on signed execution, 1.115× on the serial
profile and 1.075× on the four-worker profile. Metered intervals were
2.432×, mixed runs 1.142× and eight Poseidon rows 4.228×.

The 2.5× crypto target was exceeded on the narrow multiplication and
independent vector cases. The 2× step target was exceeded on the long
periodic copy. Mixed rows and dependent hash chains cannot use either speedup in full. These kernel rates cannot be multiplied together. For example,
if crypto accounts for fraction c of initial execution and stepping for s,
a 2.5× and a 2× local gain give an overall factor of
`1 / (1 - c - s + c/2.5 + s/2)` when the regions do not overlap.
Even if these two regions covered the entire run, improving exactly
4× to strictly above 10× requires more than 2.5× overall.

## Implementation and checks

* Short products with 128-bit or 64-bit operands use their actual width. Full
  products share the x86 ADX/BMI2 carry chains where the compiler and
  target support them. Field and group-order reductions are distinct.
  A slower division-table experiment was reverted. Division timing is
  still close to #36.
* EC_OP shares a denominator across addition and doubling, recovers
  prior generator checks from one final inverse and builds triples for
  repeated bases with one inverse for up to sixteen slopes. An 8 KiB
  immutable generator filter only rules out impossible low-word matches.
  A possible match still goes through the original exact check. Known
  generator use requires equality of both coordinates. ECDSA's public
  scalar products now use Montgomery reduction. None of these
  variable-time helpers is intended for secret signing keys.
* Pedersen can reuse a fixed right or left component and compute the
  final x-coordinate directly. Full input keys are checked on reuse.
  Poseidon's scalar partial rounds carry the sum and difference of the
  first lanes. An eight-row AVX-512 IFMA path uses radix 2^52 and falls
  back for tails, cache hits and errors. Output validation precedes any
  publication. The small and dependent calls keep their scalar path.
  This follows the kernel and input-size approach of
  [the referenced BLAKE3 implementation](https://github.com/servil-software-factory/BLAKE3).
  The required Starknet hash functions and their outputs are unchanged.
* Class planning stores run length and depth in the existing byte tags.
  Compact hint indices stop a run at hints. PC and AP advance only by
  the successful prefix. Assigned stack seeds can double through
  disjoint copies. Tails, holes, branch entries, tight budgets, stops
  inside immediate data and source offsets at the encoding limit have
  single-step differential tests. Full traces and stack metering have
  independent compiled loops. The isolated Xeon build added 4,512 bytes
  to `touch.o` and 248 bytes to `ec.o` in the
  [component comparison](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196068001/job/161406703956).

The [executable Lean run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196404321/job/161407801488)
checks 123 named theorems, including the partial-round arithmetic and
prepared-run bounds. It compares the C implementation with 30,000 step
and 15,000 group cases, among other checks. This leaves compiler lowering,
the byte-tag selector and full C source refinement outside the proofs.
The native C job additionally exercised 512 IFMA products and 512 states,
2,022 EC_OP inputs (1,336 collisions), 1,813 field roots and 918 ECDSA
vectors. The [software lanes](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52197187335/job/161410299596) exercised an additional 512 products and 512 full states without IFMA.
GCC and Clang ASan and UBSan passed. Earlier, a custom GCC sanitizer run
faulted while copying the 64-byte SHA initial state in Cairo 0. The code
now initializes it by word. The
[PIE rerun](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52194826044/job/161402718738)
passed on EPYC 7763. The standard non-PIE sanitizer suite also passed on
a Xeon 8573C with IFMA. The fault's original cause is unconfirmed.

The [C mutation run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196540994/job/161408242013)
detected all 206 planted errors. The first attempt had failed its clean
build precheck. The rerun built all prerequisites first and checked
each mutation location before testing. The new cases deliberately cross
a hint, erase a copied tail and omit a destination mark.
The [Lean and differential mutation suite](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52199800129/job/161418737157)
also rejected 45 of 45 mistakes. Its EC_OP comparisons include deterministic
fresh and sparse clear-bit collisions. The BLAKE2s mutation now removes
the final-block marker in both mutually exclusive implementations, so a
vector build cannot leave the affected code untested. The final clean run
matched 850 EC_OP cases including 254 refusals.

### Outstanding instruction budget

The unmodified [Cachegrind check](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196068001/job/161406704010)
failed 9 of 52 rows on the candidate and 10 on #36 against the same stored
budget. Against #36 the worst increase was 1.51% on tuned arithmetic
counting holes. Tuned hash and signature instructions fell 18.47% and
8.97%. The previous reference counts and tolerance are unchanged. Some
dictionary and arithmetic cases still need work. This check uses its
own portable and tuned builds, independently of the native clocks.

## Reproduce

Run on a Linux x86-64 host with the C, Python, OpenSSL and Rust build
dependencies of the two pinned branches. Use fresh worktrees with the
commit objects available locally. The public CI configuration is
[vm-pairs.yml](../../../.github/workflows/vm-pairs.yml). Native binaries
must run on a CPU supporting the selected instructions.

```bash
git fetch origin refs/pull/33/head refs/pull/36/head perf/compiled-runs-and-crypto
work=$(mktemp -d)
git worktree add --detach "$work/control" 1def5eb55258f6f757caa9e7ab2a8bcaff862f14
git worktree add --detach "$work/candidate" d8df2c44dc6391056f1ac3eae1b9297113329c71
for side in control candidate; do
  git worktree add --detach "$work/host-$side" dbc06afcbce7ee151e10b4ec411ab00ddb7636ae
done
export CFLAGS='-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD'
for side in control candidate; do
  make -j4 -C "$work/$side" all
  make -j4 -C "$work/host-$side/blockifier" CVM="$work/$side" all build/test-profile
done
cd "$work/candidate"
make -j4 check-c check-heap check-stack
make -C ../host-candidate/blockifier CVM="$PWD" check
python3 -IB bench/crypto/block_pairs.py ../host-control/blockifier ../host-candidate/blockifier > build/blocks.json
python3 -IB bench/crypto/measure.py ../control --pairs 11 --baseline-digests \
  --drivers append_calls field_calls pedersen_calls poseidon_rows primitives ecdsa_calls public > build/pairs.json
FIELD_FLAGS="$CFLAGS" python3 -B tests/poseidon.py
FIELD_FLAGS="$CFLAGS" python3 -B tests/field.py
python3 -B bench/crypto/ec_oracle.py --seed 1 build/libcvm.so
python3 -B bench/crypto/ecdsa_oracle.py --seed 1 build/libcvm.so
```

Use a common Cargo target directory so unchanged Rust dependencies
compile once. Each VM gets its own native archive. Keep both executables.

```bash
export RUSTFLAGS=-Ctarget-cpu=native CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16 CARGO_BUILD_JOBS=3
export CARGO_TARGET_DIR="$work/target"
unset MALLOC_ARENA_MAX MALLOC_MMAP_THRESHOLD_ MALLOC_TRIM_THRESHOLD_
for side in control candidate; do
  export CAIRO_VM_C="$work/$side"
  python3 -B ../host-candidate/blockifier/oracle/build.py --public
  cp "$CARGO_TARGET_DIR/release/bridge" "build/$side"
done
python3 -IB bench/crypto/typed_pairs.py ../host-candidate/blockifier build/control build/candidate > build/default.json
MALLOC_ARENA_MAX=2 MALLOC_MMAP_THRESHOLD_=131072 MALLOC_TRIM_THRESHOLD_=1048576 \
  python3 -IB bench/crypto/typed_pairs.py ../host-candidate/blockifier build/control build/candidate > build/allocator.json
```

Use separate clean builds for the independent gates. The mutation
harness and diagnostics on the branch include follow-up fixes beyond
the measured runtime. Keep the JSON results outside `build/` before
cleaning. Use the pinned test revision for the following checks, so the
fault suites include both EC_OP clear-bit paths and both BLAKE2s kernels.

```bash
cp build/*.json "$work/"
git switch --detach 33a9a56bb2e7187243379deadf3076236e2f9d44
unset CFLAGS CAIRO_VM_C
make clean && make -j4 check
make -j4 all && make -j4 check-faults
make clean && make -j4 sanitize SANBUILD='-DCVM_USE_INT128 -DCVM_USE_SIMD -march=native'
make clean && make proof-tools TOOLS=lean && make -j4 check-spec
make check-spec-planted
make clean && make -j4 check-speed
```
