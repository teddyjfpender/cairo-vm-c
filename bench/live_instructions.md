# VM instruction estimates for the live workloads

[The profiler](live_instructions.py) estimates how many Clang assembly
instructions execute inside `cvm_run_hinted`. The `cpu` subtotal covers
`src/cpu.c`, including inlined operand helpers. The VM total includes every
compiled translation unit, such as field arithmetic, builtins, EC and hints.
Function attribution follows the compiler's inlining decisions.

The denominator includes every Cairo step in the measured journals, including
validation and discarded frames. A parent stops counting during each syscall
callback. A child counts its own native intervals once. Setup, reference
runs, rejected controls, cache initialization, post-run validation and
hole metering stay outside the intervals.

## Check the records offline

From `cairo-vm-c/`, run the synthetic parser and report controls independently
of the recorded files. Then explicitly check all four
[records](perseverance/results/ic) against the [timing builds](perseverance/results/loop.json).

```sh
set -eu
python3 -IB tests/live_instructions.py
records=bench/perseverance/results/ic
python3 -IB bench/live_instructions.py check \
    "$records/before-window.json" "$records/before-signed.json" \
    "$records/after-window.json" "$records/after-signed.json" \
    --timings bench/perseverance/results/loop.json
```

The second command requires all four files. It checks the workload-specific
journal digests, exact work and callback counts, signed input and rejection
digests, function and module totals, matching builds and the checksums of
the serialized records. The checksums detect changes to the records.
They do not authenticate who ran the workloads.

## Reproduce

Use trusted local checkouts and fixtures, Linux x86-64, Python 3.12,
Clang 19, Make and Git. Use the `V4` checkout and allowed logical `CPU`
from the [window instructions](perseverance/results/window.md#reproduce).
Prepare `src`, `build/erc20.casm.json` and `build/account.casm.json` as in
[the signed swap instructions](contracts/signed_swaps.md#reproduce).
Use the public signing fixtures only offline.

This example requires the recorded commits to be available locally.
The optional native self-test uses a tiny synthetic program to exercise
branch flags, register preservation and nested callback accounting.

```sh
set -eu
python3 -IB tests/live_instructions.py --native
out=$(mktemp -d)
timings=bench/perseverance/results/loop.json
constants="$V4/upstream/sequencer/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json"
for rev in before after
do
    commit=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]]["commit"])' "$timings" "$rev")
    python3 -IB bench/live_instructions.py window --commit "$commit" --cpu "$CPU" \
        --constants "$constants" --fixtures "$V4/tools/oracle/fixtures" \
        --json "$out/$rev-window.json"
    python3 -IB bench/live_instructions.py signed --commit "$commit" --cpu "$CPU" \
        --constants "$constants" --artifacts "$src/target/release" \
        --openzeppelin build/erc20.casm.json --account build/account.casm.json \
        --json "$out/$rev-signed.json"
done
python3 -IB bench/live_instructions.py check \
    "$out/before-window.json" "$out/before-signed.json" \
    "$out/after-window.json" "$out/after-signed.json"
```

Add `--library-sha256 HEX` to a run to require a particular uninstrumented
library digest. With `--source DIR`, the driver copies sources from an
exported `cairo-vm-c` tree instead of taking a Git archive. In that mode
`--commit` is caller-supplied provenance. The report records the actual
source manifest digest and both library digests in either mode. Each run
uses a private temporary build. Existing objects and libraries are untouched.

## How to interpret the numbers

The driver requires the unmodified assembly of every VM module to reassemble
byte-for-byte to its normal object before inserting probes. It splits at
labels and control transfers. On entering each straight-line block, a probe
adds the number of original assembly instructions in the block to its
function's counter. MOV and LEA preserve arithmetic flags. A private scratch
word saves RAX without using the stack. The diagnostic library requires
a single thread and no signal handler that enters instrumented code.

Each explicit call counts once plus any instrumented callee. The estimates
exclude probes, assembler alignment padding, linker stubs and external
code, including libc bodies. They assume normal completion of each block
and compiler-generated branch targets at labels. Probe insertion changes
code layout and execution time. The output omits timing. Use the separate
paired timings for speed ratios. These estimates are specific to the
compiler and native CPU target and do not measure hardware retirement.

The VM runs alone here. The harness requires the same execution journals
as the paired benchmark. The window includes all 100 blocks in order and
their transaction deltas. Independent peer execution and Patricia root
checks belong to the [paired benchmark](perseverance/results/window.md).
