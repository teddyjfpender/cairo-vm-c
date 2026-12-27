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
They assume a stable parent and an immutable fallback snapshot. The collision
checks cover the stated layouts and bounds, without establishing correctness
for all table sizes or arbitrary probe lengths.
