# Blockifier C and VM metering on 100 mainnet blocks

This pass compares the previous PR head `8371ea8` to two revisions.
The first, `19ffcc0`, meters common stack operations while executing
them. The second, `e44776f`, extends that work to indirect ranges and
equations, and shares immutable class descriptions within a candidate.
Both include the new Rust payload buffer and bounded session storage.

## Against Rust

Each row covers a full 100-block traversal or a single batch of 128 signed
payments including 32 paid reverts. All times are milliseconds. Each
ratio divides the Rust median by the corresponding C median. The
[final comparison](session-rust.json) and [earlier comparison](stack-rust.json)
contain all samples, executable hashes, additional read counts and CPU
affinities. The earlier comparison is retained to show variability.

| Rust reference | Workload | Final Rust ms | Final C ms | Final ratio | Earlier ratio |
| --- | --- | ---: | ---: | ---: | ---: |
| Public | 100 blocks, 1 worker | 9,018.05 | 604.02 | **14.93×** | 13.00× |
| Public | 100 blocks, 4 workers | 6,862.84 | 412.29 | **16.65×** | 14.84× |
| Public | 128 payments | 589.70 | 35.45 | **16.63×** | 17.30× |
| Perseverance | 100 blocks, 1 worker | 2,456.10 | 602.84 | **4.07×** | 4.06× |
| Perseverance | 100 blocks, 4 workers | 1,848.95 | 451.62 | **4.09×** | 4.89× |
| Perseverance | 128 payments | 124.91 | 33.75 | **3.70×** | 3.79× |

The public comparison cleared 10× for all three workloads. The combined
gate returned 1 because the optimized fork remained below 10×. At the
measured fork medians, 10× requires completing the window in under
245.61 ms serial or 184.90 ms at four workers. That calls for another
2.45× reduction in C execution time in either configuration.

The public build uses Blockifier 0.21.0-rc.1 and Cairo VM 3.2.0. The
Perseverance build uses its optimized fork and vendored Cairo VM 4.0.0
with chained OS pricing. Each build ran both engines inside one process
with matching worker limits. They alternated execution order by height.
Three fresh processes ran each window and seven rounds ran each payment
batch. Both engines hashed the transactions, executed, accounted for gas,
applied admission checks and finalized the block. C includes the typed
adapter and native callbacks. The comparison uses compact C receipts and
full Rust execution information. The clocks exclude loading classes,
independent commitment checks, persistence, networking, capture retention,
SNOS and proving. These are execution-library times.

## Against the previous C build

The four series below share a baseline executable, which was the candidate
in the [first report](../README.md). The driver alternated execution order
by height and pair. The time columns show separate medians of seven
whole traversals. The ratio columns show medians of within-pair ratios.
For p95 the driver takes the 95th smallest of 100 block intervals first.

| Revision | Workers | Total ms before → after | Paired ratio | Faster pairs | Block p95 ms before → after | Paired p95 ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Stack](stack-1.json) | 1 | 451.76 → 410.05 | 1.084× | 5/7 | 16.76 → 15.44 | 1.087× |
| [Stack](stack-4.json) | 4 | 403.35 → 388.00 | 1.055× | 6/7 | 17.89 → 16.83 | 1.094× |
| [Final](session-1.json) | 1 | 420.24 → 412.76 | 1.080× | 5/7 | 16.17 → 15.79 | 1.075× |
| [Final](session-4.json) | 4 | 416.12 → 415.20 | 1.027× | 5/7 | 19.57 → 16.76 | 1.248× |

The final total ratios ranged from 0.950× to 1.256× serial and 0.879× to
1.268× at four workers. All seven serial pairs improved p95. At four
workers p95 improved in four of seven pairs. The median four-worker totals
are nearly identical. The host was shared with other jobs. Comparisons
across rows cannot isolate the effect of worker count or class reuse.
One earlier attempt stopped on signal 9 during verification at block
20,061,035. The tables contain only complete reruns.

## Work removed

* The [VM counters](../../../meter_rows.md) show 3,723,042 metered steps in
  both builds. Only 7,673 needed the separate scan in the final worker,
  down by a factor of 485.21. The checked and tracing paths retain all rows.
* [Session allocation counts](../../../../blockifier/parallel.md#session-allocation-measurements)
  fell from 2,384 to 46 across four instrumented Blockifier modules in the
  serial run. A separate 24-transaction fixture with two distinct classes
  required 2 successful resolutions instead of 140. A 16-slot cache uses
  full class-hash equality. It retains no reader miss or prior candidate.
* [Typed conversion](../../../../blockifier/oracle/adapter.md) took 3 heap
  requests for 128 invokes, down from 264. Allocation, callback and row
  counts are separate diagnostics. They do not predict elapsed speedup.

## Correctness and scope

All 100 state roots and commitments matched for heights 20,061,000 through
20,061,099, covering 75 classes, 279 successes, 95 paid reverts and 1,525
events. Each serial comparison additionally tested a synthetic migration on
the first parent. Each parallel comparison audited OS reads against an
extra serial Rust run. C matched serial Rust. Parallel Rust can retain
extra reads from speculative attempts. Each extra read had to match its
authenticated opening. Across the three final four-worker trials, extra Rust reads occurred at
14, 13 and 13 heights respectively in each Rust profile.

Separate untimed producer checks wrote and reopened 100 captures
(7,847,678 bytes) for each of serial public Rust and four-worker
Perseverance. The [producer checks](../../../../blockifier/oracle/window.md#durable-producer-captures)
compare per-phase calls, ordered effects, fee inputs, resources, revert
details and exact Sierra versions.
[Native receipt limitations](../../../../blockifier/rust/perseverance.md#native-receipt-comparison)
still apply. Captures use Rust for execution data missing from compact
receipts. The [genesis check](../../../../blockifier/failure.md#genesis-replay)
also matched 100 roots for 1,588 Cairo 0 transactions, 3,255 calls and 467
messages. These two windows do not establish intervening fork coverage,
byte-identical parallel OS inputs, or equivalence on every input.

## Reproduce

Run `make check-results` from the repository root to check the committed
samples offline. For new samples use the [paired build instructions](../../../../blockifier/oracle/window.md)
with separate public and Perseverance release directories. Point `PUBLIC`
and `FORK` at those directories and `ORACLE` at the authenticated archive.
Build each Rust pair on the C revision under test. The local runs used
Linux on a shared Xeon Platinum 8573C, GCC 14.2 and Rust 1.101.0. The
[dependency reuse procedure](../../../../blockifier/oracle/adapter.md)
used already-built Rust dependencies with matching Cargo fingerprints.
The bindings, oracle and C libraries were rebuilt for each profile with
native CPU targeting, Rust opt-level 3 and 16 codegen units.

```sh
set -eu
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
work=$(mktemp -d)
make -j3 all build/meter.so build/routes.so build/frame.so build/block.so build/window-clock.so build/window-meter.so
for rev in 8371ea8 19ffcc0 e44776f
do
    git worktree add --detach "$work/$rev" "$rev"
    cargo build --release --locked --manifest-path "$work/$rev/blockifier/rust/Cargo.toml" --example window
done
exe=blockifier/rust/target/release/examples/window
for rev in 19ffcc0 e44776f
do
    for n in 1 4
    do
        cpus=5
        if [ "$n" = 4 ]; then cpus=2,5,6,7; fi
        taskset -c "$cpus" python3 -B blockifier/oracle/paired.py "$ORACLE" "$PUBLIC/fees" \
            "$work/8371ea8/$exe" "$work/$rev/$exe" --workers "$n" --pairs 7 --interleave \
            > "$work/$rev-$n.json"
    done
done
taskset -c 2,5,6,7 python3 -B blockifier/oracle/acceptance.py "$ORACLE" "$PUBLIC" "$FORK" \
    --trials 3 --target 10 > "$work/acceptance.json"
```

The last command returns 1 after emitting a complete report if any median
ratio is at or below 10×. An execution mismatch aborts without a score.
