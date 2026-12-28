# C checks for the optimistic overlay

Run `python3 -IB blockifier/formal/check.py` from the checkout. It uses
the repository pin for CBMC. Install that version with
`make proof-tools TOOLS=cbmc` or set `CBMC` to a matching executable.

[Serial.lean](../Serial.lean) assumes the scheduler compares answers to every
query, including reads later rolled back. These bounded checks exercise that
comparison and table reuse in [state.c](../state.c). The harness includes
the unmodified translation unit and calls the production functions. There
are no stubs for the hash, probe or comparison. CBMC checks memory safety
and loop unwinding as well as the explicit assertions.

* **Absent key.** A 32-bucket parent has one storage leaf. Both its address
  and slot, the local address and slot, and the compared values range over
  all four 64-bit limbs. The keys differ. The parent leaf can be in any
  bucket, which also covers a probe collision. Validation must accept.
* **Wrapped chains.** Two distinct parent keys and a third absent key hash
  to the last bucket. The harness checks those hashes and places the second
  parent at bucket zero. Reads visit the first leaf, the absent key and the
  displaced leaf. The third read has no net write. Values are symbolic.
  Acceptance must equal the conjunction of the two initial-value comparisons.
  One layout tests storage keys differing in the high limb. The other tests
  nonce leaves and a class-hash query at the same address in a different map.
* **Reuse.** The same chains exercise reverse removal at capacity 128 and
  bulk clearing at capacity 32. Every bucket must become empty. The overlay
  must reset all three logical lengths and preserve its table allocations.

Coverage checks require an accepted changed value, a conflict on the final
read alone and a conflict on the first read alone. A temporary source copy
then compares the speculative final value and removes entries in forward
order. Each fault must produce its own counterexample.

These checks start from constructed tables. They do not establish that every
possible history of inserts, expansions and rollbacks constructs such a table.
[Growth during a publication](#publication-while-the-table-grows) is checked on one table below.
They assume a stable parent and an immutable fallback snapshot. The collision
checks cover the stated layouts and bounds, without establishing correctness
for all table sizes or arbitrary probe lengths.

## Reusing validation

In [Serial.lean](../Serial.lean), `prefixCurrent` proves that every
validation read is current exactly when the first conflict index is at
least the number of first touches recorded through validation. The
index is zero-based. If no conflict exists, the index is the length of
the entire journal. The `validationReuse` theorem covers three decisions.
Accept the whole speculation if every answer matches. On a conflict
after a nonempty current prefix, rerun execution from the saved validation
continuation. Otherwise restart from the beginning. The result and ordered
query trace in all three cases equal serial execution. The continuation
can depend on every validation answer. The proof assumes deterministic
query trees, a stable parent for the retry, complete first-touch coverage
and exact restoration of the continuation.

[overlay.c](overlay.c) checks the production functions on a three-key
collision crossing the end of a 128-bucket table.

* `phase` compares the decision at all four possible validation boundaries
  with an independent check of the two sets of reads. Current, initially
  observed and locally written values each range over four full limbs.
  The three keys share a hot-key slot but have distinct nonzero tags.
  Requesting a tag must preserve the decision. A conflict must identify
  the first stale key. A current overlay must leave an arbitrary
  caller-supplied tag unchanged.
* `cuts` checks every possible `size_t` cutoff and every bucket for a table
  with no live undo. Oversized cutoffs must leave the table intact.
* `discard` starts after validation wrote A and execution overwrote A,
  read B and wrote C. It checks refusal while C still has an undo record.
  After execution rolls back, removal must leave the exact bucket chain
  and A's validation write and original undo. B is retained only if
  validation already read it. Removed reads use the new parent answer.
  A second rollback must restore A's original value. The two possible
  nonempty proper prefixes are checked separately to keep the hash
  inputs concrete. Combining a symbolic cutoff with rollback and rereads
  produced an inconsistent trace in CBMC 6.11.0. In the reduced trace,
  `equal` returned false with both pointers set to `&cells[1].key`.
  The separate checks cover both cutoffs and leave all stored values
  symbolic. The tests also check busy and out-of-range refusals.

The runner checks 17 reachable situations and rejects six planted errors.
They move the cutoff in either direction, report the wrong tag, overwrite
a tag on a current overlay, delete in forward order or check only the
first suffix cell for a live undo. These checks exclude thread scheduling,
expansion, VM execution and the executor's restoration of the gas counter,
receipt and scratch arena.

## Savepoint refinement

[Serial.lean](../Serial.lean) also proves that a validated or retried batch
observes the same ordered key stream as serial execution. Projecting this
stream onto a map of original parent values yields the same witness,
including keys only used by reverted paths. The single-cell merge theorem
keeps the oldest before-image across a child commit and removes a net
cancellation. It ranges over arbitrary values.

[journal.c](journal.c) checks the two C savepoint operations separately.
The child starts with one existing outer record and writes the same key
and a new key. The first key must retain its original undo. The second
must be promoted into the vacated position exactly when needed. The parent
checks start at both resulting record counts with symbolic four-limb
before-images and current values. They check restoration, net cancellations,
promoted records, live indices and preservation of touches. These are local
checks of constructed frames. They exclude allocation, insertion and
general nesting. The harness checks nine reachable cases, including a
second compaction after the first key cancels. Removing the promotion copy
must specifically fail the fourth child assertion.

## Publication of a seeded read

The `publish_seed` harness starts with an occupied storage leaf in the
parent, a private overlay holding a single observed value and no surviving
local writes. The initial parent value, current value and speculative
answer each range over four full limbs. Validation must agree with the
current value and leave the seed untouched. Publication on the accepted
path must set the dependency bit without altering either parent value,
allocating another leaf or adding an undo. The three cover goals include
a rejected stale answer and accepted answers with unchanged and changed
parent values. A negative control restores the original omission for
existing leaves and must violate the publication assertion.

## Session storage

The `rebind` harness in [overlay.c](overlay.c) releases a table with one
live storage key and reattaches it to a second parent. The old and new
values range independently over four limbs. CBMC checks that the idle
table drops the old callback and context, clears its live counts and has
a single owner on checkout. The new read of the same key must return the
new parent's value. Cover goals include both equal and changed parents.
Removing the clear must violate both the empty-table check and the read
check. This is a bounded single-key result. The collision checks above
exercise the shared clearing routine with two entries.

## Admission deduplication

The `membership` harness in [journal.c](journal.c) starts from an occupied
storage key. A bouncer records its net-diff and read-visit charges using
two separate transaction numbers. For arbitrary old marks and any nonzero
transaction number, it checks both update orders, the previous values,
the exact number of undo records and restoration after rollback. Cover
goals exercise new, repeated and mixed marks.

## Publication while the table grows

`grown` in [publish.c](publish.c) publishes an overlay of two leaves into a parent whose
four buckets are full with three. One leaf is there already, the other makes the
table grow to eight buckets after its place was looked up. The four slots are fixed and
differ only in the highest limb. They all start at the last bucket before the growth.
After it a leaf moves away, so the place found before is wrong. All values before the
block, now and in the overlay range over every valid felt.

It checks each leaf by its key, the dependency bits, the values before the block, one
undo per net change, and that a rollback returns all four limbs and keeps the reads.
Two more runs refuse the memory for the buckets and for the cells. The old table must
then be whole, with exactly the unused memory given back. state.c is included as it
is. Only the allocator and `felt_valid` are replaced. The allocator also spoils
the cells that it takes back, and `felt_valid` asserts that no invalid felt arrives.

`witness` asks for the reads of the OS for a contract with one touched slot. The host
fails at the first read, at the second or not at all, after it wrote something into the
answer. No part of the stream may come out, no cell may stay for the failed read, and
the next attempt asks only for what is missing.

Two planted mistakes must fail: the place from before the growth, and a failed
read taken for an answer. The first violates four assertions. While `felt_valid` still
branched, CBMC 6.11.0 reported a fifth, the values by key. That cannot happen: the
write that follows finds or makes the leaf again with the same value. 33,833 compiled
runs of the harness with random values never did it. With the constant answer CBMC agrees.

These are single layouts. Other sizes, orders and longer histories are left to the
random runs of [test_publish.c](../test_publish.c).

## Replacing a fee policy

`replaced` in [policy.c](policy.c) hashes two V3 transactions with one cache, then the
second again. Tips, amounts and prices are free, and each of the two gives L1 gas only
or all three resources: four runs, with policies of three or four words. The policy hash
in the second transaction hash must be that of a run without a cache, and the same policy
must not be hashed again. Poseidon is replaced by an ideal hash without collisions, so
this says nothing about Poseidon. Comparing only the beginning of a policy must fail.
The other keys of the cache are left to [test_admission.c](../test_admission.c).

## Memory

check.py measures the peak memory of every CBMC process and fails above 4 GB, the limit
of [docs/maintaining.md](../../docs/maintaining.md). Its last line names the largest. On
Linux x86-64 with CBMC 6.11.0:

| Check | Peak |
| --- | ---: |
| All checks above these two sections | at most 110 MB |
| Publication while the table grows | 1,530 MB |
| The same with the first planted mistake | 1,520 MB |
| Reads for the OS | 40 MB |
| Two fee policies | at most 460 MB |
