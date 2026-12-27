# Block capacity and class costs

The admission rules follow
[Blockifier 0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier/src/bouncer.rs)
and its constants, whose prices of builtins are the same in Starknet 0.14.4 and
0.14.5. The OS steps of a transaction differ, so `bf_bouncer_try` takes the rules of the
block and refuses all versions but these two. Use a fresh bouncer per block.
`bf_bouncer_defaults` supplies the reference defaults. The node must supply
any network-specific overrides before creation. Zero builtin instance limits
are invalid. The cost of a proving primitive is the proving budget divided
by its instance limit, rounded down.

Set `BfLimits.bouncer` to the returned handle. Keep the handle alive until
after the executor is destroyed. Admission uses the tentative transaction
diff after fee transfer. The bouncer checks eight independent dimensions.

| Dimension | Contribution |
| --- | --- |
| L1 gas | Message memory, counters and Ethereum log costs |
| Message segment length | Payloads plus three words per outbound message and five per inbound message |
| Events | Receipt events, excluding fee transfer |
| State diff size | Two words per new modified contract, one per class replacement, two per slot or compiled hash |
| Sierra gas | Execution, OS, Patricia traversals and class costs |
| Transactions | One per accepted transaction, including a revert |
| Proving gas | Step contribution and primitives at the block proving prices |
| Receipt L2 gas | The receipt's economic L2 gas charge |

The standalone calculation rejects a transaction too large for an empty
block. Marginal accounting then tests whether the transaction fits in the
current block. A journaled index stamps each read, write, contract and class
with its last admitted transaction number. This computes both sets of
weights in one pass over the receipt and transaction diff. Prior visits and
prior writes are tracked separately. Each first visit adds a traversal of
the old Patricia tree and each first write adds a traversal of the new one.
A traversal contributes 384 steps and 24 Pedersens. Canceling a write in
a later transaction does not free its admission weight.

`bf_bouncer_try` is the integration point for independent sequential hosts.
Supply the complete, still-open transaction depth. Only `BF_INCLUDED`
changes the totals. `BF_REJECTED` indicates an oversized transaction and
`BF_FULL` an exhausted block. Data or calculation failures must stop
candidate production. The optional outer begin, commit and rollback cover
a fixed transaction list. Pair these with equivalent state boundaries.

## Class resolution and finalization

Compute `BfClass.hash_resources` and `migration_resources` with
`bf_casm_resources` during class installation. The estimator implements
`execution/casm_hash_estimation.rs`, including the 2^63 split, empty
inputs, partial Blake messages, all three entry groups and one level of
CASM bytecode segmentation. A segmented node containing one leaf differs
from an unsegmented leaf. The Cairo 0 estimate is available separately.
These estimates cover hashing overhead only.

`bf_casm_resources` uses public pricing. For the fork that chains Blake
operations, pass `BF_CHAINED_OS` to `bf_casm_resources_for`. Rust callers
use `casm::compile_for` with `Pricing::Chained`. Include the profile in
the cache key. Both estimates are computed in C. The Rust oracle can
check them with `class_cost.py` and the matching executable. Supplying the
wrong profile can change admission even if fees and state agree.

`bf_class_gas` applies the admission prices to one class. The typed
adapter uses it to reconstruct each per-class map and subtract its sum
from the corresponding block total. It excludes reverted execute phases
while retaining validation and fee calls.

The authenticated resolver supplies the actual compiled hash. For a class
whose nonzero stored V1 hash differs from its V2 hash, set `migrate`,
`compiled_hash` to V1 and `compiled_hash_v2` to V2. The resolver is trusted
to determine this from authenticated class data. The bouncer rejects missing
resource estimates and invalid migration records. It charges a class once
per block and defers the corresponding hash change until
`bf_bouncer_finalize`. Finalization checks the old hashes and applies
aliases and migrations under one savepoint. It seals the bouncer on success.

The bouncer consumes the executor's visit, event and primitive records.
Equivalent block admission depends on those records being complete and on
the exact chain configuration. It does not execute contracts itself.
[test_admission.c](test_admission.c) runs 3,000 random blocks against a reference
that stores no marks. It keeps the sets of each admitted transaction and counts both
sets of weights again from them. One capacity is tight in each block. Statuses, all
eight totals and the migrations at the end must agree, also after a receipt or a class
with a fault, a repeated refusal and a rollback of the outer boundary.

`test_bouncer.c` checks the resource arithmetic, standalone and marginal
limits, failed admission retries, candidate rollback, migration atomicity
and saturation of a negative inferred step contribution.

## Measuring admission

The bouncer tests and updates a membership stamp in a single table probe
sequence. Both the storage visit and state change stamps share one undo
record per key per savepoint. The [bounded check](formal/README.md#admission-deduplication)
covers both update orders and rollback.

The optional [benchmark](test_bouncer.c) runs 75 cold bouncers, each with
24 admissions revisiting a set of 1,024 storage keys. It checks a fixed
gas checksum after 1,843,200 visits. This is an admission microbenchmark
with no contract execution. On a shared Linux x86-64 host, 13 alternating
pairs against the state reuse revision `ae3cee1` gave a median paired
speedup of 1.52×. Absolute thread CPU times varied widely with load.
The samples below are in nanoseconds. Each pair ran the opposite order
from its predecessor, beginning with the baseline first.

| Baseline | Single lookup |
| ---: | ---: |
| 128165732 | 87019139 |
| 194470392 | 88438101 |
| 154401853 | 83522384 |
| 124954008 | 87336161 |
| 138908583 | 89569419 |
| 127144950 | 90003220 |
| 127861609 | 68191892 |
| 82402849 | 49992442 |
| 76413230 | 50160171 |
| 81288718 | 52733480 |
| 81560134 | 61448875 |
| 71292346 | 47761412 |
| 69150851 | 49243343 |

Use the same benchmark source for both builds. From the repository root
on Linux with GCC and an available CPU 4, run the following.

```sh
set -eu
work=$(mktemp -d)
git worktree add --detach "$work/old" ae3cee1
cp blockifier/test_bouncer.c "$work/old/blockifier/"
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
for tree in "$work/old" .; do
    make -C "$tree/blockifier" build/test-bouncer
done
for i in $(seq 1 13); do
    if [ $((i % 2)) = 1 ]; then set -- "$work/old" .; else set -- . "$work/old"; fi
    for tree in "$@"; do
        taskset -c 4 "$tree/blockifier/build/test-bouncer" --bench
    done
done
```
