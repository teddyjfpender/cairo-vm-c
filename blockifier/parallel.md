# Ordered parallel candidates

`bf_run_parallel` in `parallel.h` accepts the same pinned block inputs and
returns the same outputs as `bf_run_candidate`. Link with `-pthread`. A limit
of 1 uses the ordinary serial runner, as does a single sender's nonce
chain. The limit includes the caller and is capped at 64. Budget one
executor, Cairo worker and reusable transaction overlay per active thread.
Start small and measure the actual workload.

All host callbacks are serialized. Any worker may issue them. Use one
worker for thread-affine readers. The input, engine, classes and snapshot
must stay immutable through return. In particular, read and resolve must
be deterministic for each key and tolerate speculative requests beyond
the accepted prefix. Return read failures to the caller of that read.
A speculative failure must not invalidate the host for other requests.
Stage receipts, ordinary and compressed diffs and OS reads until the
whole call succeeds. A failure at block close still invalidates the block.

## Warm workers

Create a `BfSession` with `bf_session_create` and call `bf_session_run`
once per candidate. Destroy it before its engine. The Rust equivalent is
`Session::new(&engine)` and `session.run(...)`. A session has one owner
and cannot execute concurrent candidates. It retains one VM workspace per
worker index reached, including the largest call depths, scratch buffers
and fixed pure hash caches. Budget memory using the peak worker count.
The caller runs slot zero. A session starts the other threads on demand
and joins them at destruction. Each helper accepts exactly one borrowed
block job at a time. It clears that job under its own mutex after the
last read, execution and callback. The caller waits for every active
slot to clear before committing or rolling back the block and returning.
A smaller block leaves surplus threads sleeping. The one-shot API still
joins all its threads on return.

Each slot reuses its receipt arenas, selectors and fixed-size hash tables.
An idle slot holds no active receipt, callback, admission or transaction
counters. The overlay and bouncer are fresh for every block, including the
block following a rejected candidate. No parent or
class lookup is answered from a prior block's state. The VM handles
each new request with the same reset as within a block.

Candidate wrappers begin at 128 segments. A segment limit before receipt
collection permits one retry at 512, provided the host has not failed.
The expanded worker can serve subsequent calls in the same session.
The incremental `bf_create` API always honors the caller's explicit limits.

## Execution and invariants

Each worker handles indices congruent to its slot modulo the width. Only
one transaction per worker can be outstanding. A worker looks up each
first touch in the committed prefix under a mutex, then in the pinned
parent if absent. A speculative read never inserts a parent cell. The
VM runs without the mutex. The worker can observe a mix of prefixes.

Let P(i) denote the serial state immediately before transaction i, including
the bouncer, totals and output streams. The shared state starts as P(0)
after normal block preprocessing. Assume that the next index is i and
the shared state equals P(i).

1. Only worker i modulo width may acquire this turn. Every other worker
   can read the prefix but cannot publish, enter the bouncer or execute
   a fee transfer. The next index stays fixed through publication.
2. Check **all** private initial values against P(i) using the namespace,
   address, storage key if any, and every limb. An absent prefix cell
   still has its pinned parent value. First writes save before-images.
   Rollback restores values but retains first touches. This covers
   nonce, balance, declaration, class and reverted-call dependencies.
3. If all values match, deterministic execution from P(i) produces the
   same sequence of observations by induction on the VM's accesses.
   Private writes supply any read-after-write values. With a mismatch,
   discard the whole attempt and retry once against the stable prefix.
   The same check applies to failures before fee transfer. A current
   host fault stays a host fault. An earlier failed index cancels later
   work without publishing its speculative status.
4. The normal token contract runs on this validated journal, including for
   paid reverts. Any new reads see P(i). This orders the common sequencer
   credit without special-casing a token address, fee amount or storage
   layout. The normal bouncer sees this transaction's net diff, calls
   and visits, together with the prefix's class and capacity accounting.
5. On success import first touches in access order and net writes in
   journal order. Existing parent cells keep their pre-block values.
   Deliver the receipt and advance the index. This yields P(i+1). On
   failure discard the block. No later receipt can escape.

When at least one window's worth of retries covers half or more of the
prefix, join the workers and finish serially on the same state and bouncer.
This limits duplicated work on hot keys. Retry counts are scheduling
diagnostics and have no consensus meaning. Host timing, VM allocation
faults and exhausted machine resources can still affect availability.

## Verification and measurement

From `blockifier/` run the following commands.

```sh
make build/test-parallel
./build/test-parallel
./build/test-parallel --bench
```

The bounded validator check enumerates all 25 ordered pairs of state
namespaces, 16 pairs of binary prefix assignments and 6 interleavings of
two ordered commits with two ordered first touches. It checks the C
validator against equality with the final state, including a blind write
and a read inside a reverted frame. This covers 2,400 schedules. It does
not exhaust arbitrary programs or thread schedules.

Differential tests run the compiled Account and Play fixtures through
both schedulers, comparing ordered receipt fields, nested result data,
events, messages, visits, state streams, fees, totals, bouncer weights
and failing indices. They also check sequencer payment conservation.

The optional benchmark alternates serial and four-worker runs, reporting
the median of seven per workload. Each candidate runs 96 transactions
with validation, a nested call, real fee transfer, a panic every fifth
transaction, block admission and exports. Timings include worker setup
and teardown. Input and class preparation and the full differential
comparison happen outside the timed region. The builtin loop adds 192
Pedersens, four Poseidon permutations, two Blake operations and two bitwise
operations per transaction. The host is in memory. Slow storage, frequent
conflicts, CPU contention, tiny candidates and the ordered fee path can
all erase speedups. Use the node replay to assess replacement readiness.

## Formal scope

[Serial.lean](Serial.lean) proves that matching every observed answer
preserves both the branch taken and the sequence of reads in a finite
adaptive query tree. By induction over an arbitrary ordered batch, accepting
validated continuations or rerunning stale ones before settlement yields
exactly the serial result. The state can include receipts, capacity and a
terminal failure. The proof assumes deterministic queries, immutable parent
responses for each key, complete first-touch records and exclusive
settlement. It does not verify C memory safety, pthread synchronization or
the implementation of those assumptions.

From the repository root run `make proof-tools TOOLS=lean` and
`build/tools/bin/lean blockifier/Serial.lean`.
