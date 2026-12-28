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
The session retains each worker's transaction arrays, selector constants,
curve workspace and bounded caches for full-input hash evaluations. It clears
the executor's borrowed pointers, logical lengths, diagnostics and counters
on release, including after a rejected candidate. The session also recycles
the empty tables for the block state, bouncer marks and per-lane overlays.
Release disconnects every live cell, undo record, alias, migration and
savepoint. The next block installs its reader and recomputes prices from
its own configuration. A cached read or class lookup never crosses blocks.

Both parallel APIs check the pending transactions before reading a nonce.
The reader waits only for the latest earlier transaction that can advance
that account's nonce. For senders A, B, A, the second A can start validation
as soon as the first A commits, while B is still executing. A wakeup can
release both the next publisher and a later nonce reader.

For other reads a parallel session keeps 32 scheduling hints (512 bytes
on LP64). The first stale read of a failed attempt records a tag derived
from the namespace, address and key. For up to 16 later speculative first
touches of a matching tag, the reader waits for its turn before consulting
the parent. The head transaction never waits. Each wait releases the lock,
rechecks the committed prefix after wakeup and exits on cancellation.
Each thread has just one outstanding transaction, so waits always point
to an earlier index.

The hint contains no value, class, pointer or validation decision. A
collision, changed parent or rejected block can change the amount of
speculation. All first touches still consult the current parent and every
attempt still goes through ordered validation, including a worker that
waited mid-execution. The bounded delay lets a key that becomes read-only
stop inhibiting parallelism. A fresh session and the one-shot API begin
without hints.

Within a candidate, workers share 16 class slots on the dispatcher's
stack. The host callback lock protects each slot during parallel execution.
Every hit checks the entire class hash. A failed resolution adds no entry.
The VM still reads the declared flag and contract class hash when required,
and the bouncer still computes the transaction's resource charge. In
`test_parallel.c`, a 24-transaction workload using two images makes 140
resolver callbacks in the one-shot serial runner and two in a session,
with identical receipts, exported state and reads. Callback counts depend
on the class mix and collisions.

Table retention ends above 8,192 buckets, 8,192 undo entries, 8,192 alias
items, 16,384 address-set slots or 64 savepoints. The bouncer discards its
queue above 1,024 reserved migrations. These limits apply at release.
Larger blocks still run normally and return the excess storage afterward.
The VM handles each new request with the same reset as within a block.

Thread zero runs on the caller. A session starts up to peak width minus
one persistent pthreads. Each sleeps on its own condition variable until
the dispatcher lends it a job. Completion clears the job under the same
mutex before the dispatcher releases the block's storage. No worker has
the lane mutex while executing a callback. Changing widths, early stops
and serial fallback all wait for the dispatched jobs before returning.
Destroy an idle session to join those threads. The one-shot API continues
to create and join threads within each call. Use width one if the host or
thread-local context requires it.

A one-shot candidate begins at 128 segments. A session begins at 256,
with an 8 GiB virtual memory ceiling per worker. This adds about 41 MiB of
virtual space per instantiated call depth on LP64. The worker allocates
depths on demand. The extra segments avoid discarding the worker and its
caches on the array-heavy call in mainnet block 20,061,022.
A segment limit before receipt collection permits one retry at 512,
provided the host has not failed.
The expanded worker can serve subsequent calls in the same session.
The incremental `bf_create` API always honors the caller's explicit limits.

A transaction that still ends with `BF_LIMIT` runs once more on a separate large worker
if `BfHost.large` allows it, see [Limits and memory](README.md#what-cairo-vm-c-does-and-what-is-here).
Only the worker whose turn it is does this, so there is never more than one, and it reads
the final state before the transaction.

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
   Private writes supply any read-after-write values. For an Invoke,
   mark the number of distinct leaves after validation. A mismatch
   among those leaves invalidates the entire attempt. If the first
   mismatch is later, roll back the execute savepoint and erase its new
   first touches in reverse insertion order. Restore gas, the receipt,
   the word arena cursor and diagnostics. Only execute runs again. All
   other transaction types restart from the beginning on any conflict.
   Both forms retry at most once against the now stable prefix.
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
and failing indices. They also check sequencer payment conservation and
require zero retries on otherwise independent, interleaved nonce chains.

One warm session then runs 600 small blocks with one to four workers. The version
changes between 0.14.4 and 0.14.5 in both directions, and block prices, fee policies
and calldata are replaced in place. Half of the blocks have an input with a fault, a
few are too small, and between any two comes one whose version has no rules. Each must
equal a run that keeps nothing, with a new executor, worker and hash cache for every
transaction: the first error, all receipts, hashes and totals, and the state.

[test_mixed.c](test_mixed.c) is for the code that runs after a conflict. It draws 1,500
blocks from a seed. Their transactions pay each other, call, deploy, declare and replace
classes, get messages from L1, fail, and share a few slots, and some senders can pay only
after an earlier transaction. The reader waits now and then, so that attempts become
stale. Each block runs serially, with new threads and in a warm session with one to six
workers, and every byte that a caller sees must be equal. About 1,800 attempts are
repeated. `build/test-mixed BLOCKS SEED` draws others. Five mistakes planted in the
restart and in the serial rest must be found (`make mutations`).

`make race` runs the three tests of this folder's threads under ThreadSanitizer. Then it
removes a lock, and the sanitizer has to report that.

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

## Session allocation measurements

On mainnet blocks 20,061,000–20,061,099, direct allocation requests from
the state, bouncer, candidate and parallel modules fell as follows.
The [recorded measurements](session_allocations.json) compare `8371ea8`
with the bounded reuse change in `ae3cee1`. Each row includes cold session
setup, any growth and all 100 blocks.

| Worker limit | Before | After | Reduction factor |
| ---: | ---: | ---: | ---: |
| 1 | 2,384 | 46 | 51.83× |
| 4 | 3,905 | 108 | 36.16× |

The [allocation driver](session_allocations.py) injects atomic counters
at compile time for direct malloc, calloc and realloc requests in those
four C files only. It checks all four reports, including the zero count
for candidate.c. Counts exclude Rust, VM and executor allocations, libc
internals such as qsort, OpenSSL and pthreads. Four-worker counts can vary
with speculative reads. They measure allocator traffic only. For timing,
use uninstrumented binaries in the [paired replay](oracle/paired.py).

The [archive verifier](oracle/window.py) checked each build and width
against the same archive, including all 374 receipts, 95 reverts, state
diffs and 100 resulting roots. Both builds used the same compiler flags.
From the repository root, set `ORACLE` to the pinned private oracle directory
and `FEES` to the published Rust class hash helper as in the
[replay instructions](oracle/window.md#reproducing-the-modern-comparison).
On Linux with GCC, run the following in a fresh checkout.

```sh
set -eu
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
work=$(mktemp -d)
git worktree add --detach "$work/old" 8371ea8
git worktree add --detach "$work/new" ae3cee1
cp blockifier/session_allocations.py "$work/new/blockifier/"
make -C "$work/new" all build/frame.so build/block.so build/routes.so build/window-clock.so build/window-meter.so build/meter.so
python3 -B "$work/new/blockifier/session_allocations.py" "$ORACLE" "$FEES" "$work/old"
```

### Session Pedersen table

Only the session wrappers ask for 2,048 pairs per worker, 156 KiB more than
the 512 of the short-lived executor. Explicit caller limits are unchanged.
The VM compares both complete inputs before reusing a result.
