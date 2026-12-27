# Cairo execution on 100 consecutive mainnet blocks

The combined executor at `664901b` completed all 374 transactions in
Starknet blocks 20,061,000–20,061,099. This fixture contains 279 successful
Invoke V3 transactions and 95 paid reverts. It exercises 75 classes and
1,525 events. Single-worker execution was **13.74× faster than public Rust
Blockifier** and **1.57× faster than the original C executor** by median
paired ratio. The 10× goal over the previous C code remains open.

## What changed

The first merge combined `main` at `8ba38cf` with #15 at `59625f9`.
The EC and hash work had reached main via #14 and #19, including the
arithmetic corrections in #18. The whole-block executor did not exist
in that main checkout, so the starting executor for the block comparison
is #15 at `59625f9`. The VM comparison below uses main directly.

While measurements were running, #15 incorporated earlier work from
this branch. The second merge brought in #15 through `e282939`, including
its historical schedules, capture support, warm workers and pure result
caches. The second comparison uses that newer snapshot to measure the
remaining incremental changes. The two comparisons overlap and cannot be
multiplied.

| Starting point | Worker limit | 100 blocks, median ms | Median paired speedup | Block p95, median ms | Pairs faster |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Original #15](serial.json) | 1 | 925.69 → 644.08 | 1.57× | 38.89 → 23.13 | 7/7 |
| [Original #15](parallel.json) | 4 | 1,223.60 → 1,030.29 | 1.25× | 56.35 → 37.45 | 6/7 |
| [Newer #15](late-serial.json) | 1 | 447.22 → 484.01 | 0.91× | 17.02 → 22.30 | 2/5 |
| [Newer #15](late-parallel.json) | 4 | 607.74 → 572.14 | 1.06× | 28.45 → 23.65 | 3/5 |

Each sample sums 100 wall-clock intervals around
[`Session::run`](../../../blockifier/rust/examples/window.rs), including
validation, contract calls, fee transfer, admission, rollback, in-memory
state reads, candidate finalization and result collection. Each side starts
a new process and session per window. Ordering alternates by pair. The
four-worker configuration is a ceiling. Small blocks and chains from one
sender can take the serial path. No transactions are added to fill workers.

The p95 is the 95th smallest time within each traversal. The time columns
report the median of each side separately. The speedup is the median of
baseline divided by candidate within each pair. On this shared Xeon
Platinum 8573C guest the first serial ratios ranged from 1.21× to 1.96×.
Four-worker ratios ranged from 0.94× to 1.62×. Builds and other work
competed for the machine. The same candidate binary took 644 ms and 484 ms in the two serial
experiments. Against the newer baseline its block p95 was worse in
all five serial pairs. Treat that as a possible regression. Compare
columns within a row, since the load differed between experiments.
These figures do not establish parallel scaling or production latency.

### Alternating at each height

For the [follow-up serial comparison](alternating.json) against
`e282939`, both executors stayed resident. Each received block N before
either received block N+1. The first engine changed at every height
and every pair. Over nine fresh pairs the 100-block medians were
618.31 and 628.69 ms, with a median paired ratio of 0.996× and four
candidate wins. Median p95 was 22.39 and 23.43 ms. This follow-up
reduced the time between matched measurements and found no clear
additional wall-clock gain over the newer snapshot. Both runs are
reported because the launch order and memory residency differ.

## Comparison with public Rust Blockifier

[Seven fresh processes](public-window.json) compared the typed C adapter
with the published Blockifier 0.21.0-rc.1 and cairo-vm 3.2.0. Both engines
ran on logical CPU 5. The [paired Rust driver](../../../blockifier/oracle/window_rust.rs)
alternates the first engine by height. For the same 100 blocks the
separate median times were **8,844.60 ms for Rust and 650.83 ms for C**.
The median of the seven within-run ratios was **13.74×**, with a
range of 10.44–14.97×. Both clocks include transaction hashing, execution
against in-memory state and block finalization. The C side reuses a
session. Rust creates a TransactionExecutor per block and returns full
execution information. C returns compact receipts and a block summary.
The comparison checks transaction hashes, receipts, initial reads,
state diffs, compressed diffs, bouncer weights and migration lists.
No migration was injected. Archive checks take place outside both clocks.

This comparison uses the public Rust implementation. The optimized
Perseverance fork has a different VM and would need a separate run.
The ratios compare the whole executor implementations. The gain attributable
to this PR over earlier C is measured separately above.

### Signed transfer batches

The [signed driver](../../../blockifier/oracle/signed_candidate.py) uses
the repository's account and token classes and a single sender with
consecutive nonces. Every fourth transfer reverts and pays a fee.
[Seven samples](signed.json) per size alternate the execution order.
The ratios below divide the Rust median by the C median. The transaction
envelopes arrive signed and hashed. C recomputes the hashes during
admission. The timed work includes execution, fees and finalization.
It excludes signing, class import and comparison. These are synthetic
batches, separate from the mainnet window.

| Signed transfers | Paid reverts | Public Rust, ms | C, ms | Ratio |
| ---: | ---: | ---: | ---: | ---: |
| 4 | 1 | 18.31 | 2.13 | 8.61× |
| 32 | 8 | 150.02 | 10.19 | 14.72× |
| 128 | 32 | 663.40 | 34.61 | 19.17× |

## Instruction counts and correctness

The [hosted Valgrind run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52097230397/job/161089613021)
at `664901b` passed all 22 cases against the existing instruction
budgets. The tuned build reduced dictionary instructions by 2.67%,
transfer by 0.91%, arithmetic by 4.81%, hole-counted arithmetic by
8.23% and the five small loops by 6.90–16.69%. These are guest
instruction counts on separate programs. They do not predict a wall
time ratio for the mainnet window.

The portable test run covered 399,950 VM runs, 87 forced worker
allocation failures and zero warm heap calls in the tested paths.
The sanitizer build covered 401,250 VM runs with the grouped BLAKE
path enabled. GCC AddressSanitizer and UndefinedBehaviorSanitizer
passed with leak detection disabled. Both builds passed the serial
versus parallel checks, including 2,400 overlay schedules, partial
thread starts and signed transactions across 14 schedules.
[The CBMC check](../../../formal/source/adjustment.c) passed 273
properties for the signed immediate guard and assignment, using
portable carries and an independent 257-bit sum. This result is local
to those helpers. The unrestricted CASM verdict check ran out of
memory locally.

## Matching outputs

The [replay driver](../../../blockifier/oracle/paired.py) starts by
[verifying](../../../blockifier/oracle/window.py) the initial openings and
V2 compiled class hashes. It checks transaction hashes, statuses,
resources, fees, messages, event contents and order, revert text, state
changes, header commitments and every resulting Patricia root against
the archive. The final root is
`0x79aa40da8f9137d1225175322016328723d5b3dae2b584b9c107c491f45777c`.
The driver then supplies the same parent and transaction inputs to both
executables and compares the emitted receipts, changes and heights on
**every timed pass**. Retries can vary by schedule. The C comparisons store one array of nanosecond samples per traversal
and executable hashes. The public Rust runs store whole-window totals.

The timer excludes process startup, class installation, decoding inputs,
external receipt comparisons, Patricia recomputation, disk persistence,
SNOS, proving, RPC and consensus. This tests the candidate execution
boundary on one consecutive 0.14.4 window. See the
[executor scope](../../../blockifier/README.md#scope-of-replacement) for
other transaction types and remaining integration work.

## VM and isolated operations

The [three VM pairs](vm.jsonl) compare the native interpreter against
main using the repository's [live CASM replay](../../crypto/window_pair.py).
Each process ran a full window before the other engine started, alternating
which ran first. The first pair recomputed all 100 Patricia roots. Every
pass agreed on the journal and gas digests, 3,837 frames and 4,113,856 steps.

The native clock measures thread CPU time in the VM, excluding host
callbacks. Paired ratios were 1.186×, 0.839× and 1.147×. The separate
medians went from 537.71 to 555.98 ms. The Python host wall medians
went from 27.61 to 28.01 seconds. With this much variation, three pairs
do not settle the VM-only speedup. The Python host is a separate
execution harness and is excluded from the native executor comparison.

The [Deploy and circuit drivers](../../deploy_circuit.md) and
[quotient driver](../../quotients.md) measure individual changes on top
of main. Standard table-backed Deploy calls improved 22.89–24.57×.
Repeated divisors improved 14.41× and quotient chains 11.45× in the
native build. Unrelated full-width division was close to flat at 1.02×.
The measured deployment workload and repeated quotient patterns do not
represent the transaction mix in the table above.

## Reproduction

Use a full Git clone with the PR history. Set `V4` to the
[pinned oracle checkout](../../perseverance/results/window.md#reproduce)
at `804f25e7be81934143bfda3439a732cf109b9023`, with sequencer
`4e8183bccb0caf0691067b1e06ab185822268aab`. The archive is access
controlled and omitted here. The measurements used Linux, GCC 14.2,
Rust 1.101.0, OpenSSL, release mode, the checked-in Cargo locks and the
same C flags on both sides. Use available CPUs on the host.

From this checkout, use separate build directories for all revisions.
Run the paired scripts from the branch containing this report.

```sh
set -eu
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
unset CARGO_TARGET_DIR
oracle="$V4/tools/oracle"
constants="$V4/upstream/sequencer/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json"
work=$(mktemp -d)
for sha in 59625f9 e282939 664901b 8ba38cf; do
    git worktree add --detach "$work/$sha" "$sha"
    if [ "$sha" != 8ba38cf ]; then
        cargo build --locked --release --manifest-path "$work/$sha/blockifier/rust/Cargo.toml" --example window
    fi
done
for tree in . "$work/8ba38cf"; do
    make -C "$tree" all build/routes.so build/meter.so build/window-meter.so build/window-clock.so build/frame.so build/block.so
done
exe=blockifier/rust/target/release/examples/window
for sha in 59625f9 e282939; do
    pairs=7
    if [ "$sha" = e282939 ]; then pairs=5; fi
    for n in 1 4; do
        cpus=5
        if [ "$n" = 4 ]; then cpus=2,5,6,7; fi
        taskset -c "$cpus" python3 -B blockifier/oracle/paired.py "$oracle" \
            blockifier/oracle/casm_hash.py "$work/$sha/$exe" "$work/664901b/$exe" \
            --workers "$n" --pairs "$pairs" > "$work/$sha-$n.json"
    done
done
taskset -c 5 python3 -B blockifier/oracle/paired.py "$oracle" \
    blockifier/oracle/casm_hash.py "$work/e282939/$exe" "$work/664901b/$exe" \
    --workers 1 --pairs 9 --interleave > "$work/alternating.json"
taskset -c 8 python3 -IB bench/crypto/window_pair.py "$oracle/fixtures" "$constants" \
    --baseline "$work/8ba38cf" --oracle "$oracle" --sequential --pairs 3 > "$work/vm.jsonl"
python3 -IB bench/results/combined/check.py
```

The final command recomputes the table statistics from the committed
samples without using the private archive. For an independent class
hash implementation, the pinned Rust `fees` executable accepts the
same `--class-hash` protocol as the [Python helper](../../../blockifier/oracle/casm_hash.py).


### Building the public reference

Keep the C flags, oracle and temporary directory from above. In a fresh
checkout, use the following resource settings for the public Rust build.
Only the compiler analysis dependency `cairo-lang-semantic` was built at
optimization level zero to fit the available memory. Both executors used
release optimization. The generated Cargo configuration is local to the
temporary oracle project. The signed test also works without the archive.

```sh
cfg=blockifier/build/oracle-public/.cargo/config.toml
mkdir -p "$(dirname "$cfg")"
test ! -e "$cfg"
printf '%s\n' '[profile.release.package.cairo-lang-semantic]' 'opt-level = 0' 'codegen-units = 128' > "$cfg"
CARGO_TARGET_DIR="$work/public" CARGO_BUILD_JOBS=1 CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16 RUSTFLAGS="-Ctarget-cpu=native" python3 -B blockifier/oracle/build.py --public
rm "$cfg"
ref="$work/public/release"
taskset -c 5 python3 -B blockifier/oracle/signed_candidate.py "$ref/bridge" --counts 4 32 128 --rounds 7 --cpu 5 > "$work/signed.json"
for i in 1 2 3 4 5 6 7; do
    taskset -c 5 python3 -B blockifier/oracle/window.py "$oracle" "$ref/fees" "$ref/window_rust" --pair --workers 1 --rounds 1 > "$work/public-$i.json"
done
```
