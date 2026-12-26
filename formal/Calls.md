# What survives a failed call?

In Perseverance #1181
the transaction effects model
keeps a world snapshot per call. Its T1, T2 and T4 requirements say to drop
every effect in any failed subtree, keep other effects and preserve the
order of each output stream. [Calls.qnt](Calls.qnt) specializes these
rules to one execution phase and adds a Sierra gas counter. This is host
policy around a Cairo 1 contract. A Cairo CPU assertion is a VM error.
A program returning the failure variant of `PanicResult` can be caught by
the caller of `CallContract`.

In `caughtTest`, A writes 7, emits and sends. B writes 8, emits and sends,
then calls A again. That grandchild rewrites A's original slot to 9 and
then 10 before returning successfully. B panics. A catches the failure,
emits and sends again. A's slot ends at 7, B's returns to zero, and both
streams contain A's two notes in order. Gas consumed in B and its child
stays spent. `propagateTest` instead has A panic. `siblingTest` reuses B
after the caught failure. The separate validation, nonce and fee phases
of an admitted reverted transaction remain outside this projection.

## C interface and cost

[The opt-in route host](../bench/contracts/routes.h) accepts a
`RouteMessages` with a caller-owned array and capacity in elements.
Call `route_execute_effects` with the same raw top-level gas convention as
`route_execute`. Supply verified class metadata, disjoint valid buffers
and exclusive access to the VM during a call. Only entries below
`messages.count`, and payload words below each entry's count, are valid.
Old bytes in unused capacity may remain. The default benchmark and ABI 1
retain their original interfaces and semantics.

A child checkpoint stores **five cursors** for the write journal, events,
results, result words and messages. Successful calls need no storage copy.
A caught failure reverses the writes since the checkpoint, including
repeated writes and newly occupied slots, then restores the other cursors.
This costs O(1) to open and O(writes since entry) to undo. Call and syscall
work counters remain visible. The receipt exposes only surviving successful
returns. This projection omits the full diagnostic call tree of Blockifier.

The 0.14.4 resource table
charges 100 per step and 70 per range check. The compiler prepaid 10,000
per syscall. The handler
subtracts the excess over that base.

| Request | Additional handler debit |
| --- | ---: |
| StorageWrite | 599 × 100 + 70 − 10,000 = 49,970 |
| EmitEvent | 0 |
| SendMessageToL1, n words | 127 × 100 + 70 − 10,000 + 600n = 2,770 + 600n |
| CallContract | 901 × 100 + 18 × 70 − 10,000 = 81,360 |

For a valid request below the handler debit, the response leaves gas
unchanged with `Out of gas`. For a known child with less than 10,000
remaining after the handler, entry fails before execution.
The caller gets the counter after the handler debit, `Out of gas`, then
`ENTRYPOINT_FAILED`. Otherwise the child starts with the post-handler
counter less 10,000. Its exit
may refund unused entry gas on either outcome up to the post-handler
counter. A caught panic
returns the child's panic words followed by `ENTRYPOINT_FAILED`. A VM,
capacity or unsupported-target error aborts the entire batch.

## C proof boundary

The route host and [VeriFast entry](source/calls_verifast.c) include the
same [C89 functions](../bench/contracts/route_journal.h). The loop proof
has no unrolling limit. The storage model associates every physical index
with its occupancy flag and all four unsigned long limbs. Its separation
predicate leaves keys, addresses, dirty bits, output payloads and resource
counters outside the writable footprint during rollback.

| Function family | Machine-checked C postcondition |
| --- | --- |
| `journal_store` | Saves the prior occupancy and value at the chosen index, installs the new value, increments the cursor and preserves the result of replaying the inverse log. |
| `undo_rows`, `restore_effects` | Fold every row of the suffix newest first and restore all five visibility cursors, including the optional message stream. Repeated writes may hit the same slot. |
| `checkpoint`, `reserve_item` | Save exact cursor values. A reservation publishes the old index and advances once, or leaves both words unchanged on capacity failure. |
| `catch_child` | Only a tagged contract panic with the assertion status rewinds the child and clears the panic metadata. Other outcomes leave these effects untouched for the caller. |
| `route_budget`, `valid_counter`, `message_debit` | Exact entry thresholds, nonwrapping gross refund comparison and payload charge for 0–96 words. |

In [Calls.lean](Calls.lean), `undo_projection` proves that mapping the
indexed list fold to the partial slot view commutes with the undo operation.
`journal_refines` then applies `rollback_suffix` to recover the pre-call
view. The correspondence between the VeriFast fixpoint and the Lean
definition is reviewed manually. Neither checker imports the other.
The proof requires a valid allocated table and initialized disjoint
journal, in-range indices, correctly paired prefixes and cursor bounds.
The C caller still owns key resolution, buffer capacities, appending
the actual note and return bytes, packet validation, recursion and the
decision to invoke these primitives. In particular a proof of cursor
restoration alone cannot establish that earlier payloads were never
overwritten by intervening host code.

[CBMC](source/calls_cbmc.c) exercises the same functions at three writes
on two buckets. It enumerates all 16 combinations of the second and third
indices and the two child outcomes. Payload limbs and gas words remain
symbolic. The output streams start at different lengths to detect cursor
swaps. The full 8,192-bucket host exceeded the available solver resources.
[Mutation checks](source/calls_mutants.py) require VeriFast to reject seven
faults in temporary copies, including loss of the high limb, event leakage
and a one-unit error at the refund boundary.

## Evidence and limits

* [Calls.lean](Calls.lean) proves `CCalls.rollback_suffix` for arbitrary
  suffixes of the journal with one undo row per write, independent of the
  number of repeated slot updates. `CCalls.child_exit` proves exact
  acceptance and effects for a started child with an arbitrary return
  counter. The proofs abstract payloads as numbers, results as lists of
  words and bucket identity as an index.
* [Journal.lean](Journal.lean) starts from an oldest-first physical log.
  `trace_refines` derives the live table and the exact inverse suffix.
  `nested_replay` proves the surviving call tree has the same visible state
  as replaying every action with checkpoints and reverse restoration.
  `parent_failure` includes a successful child, a failed parent and further
  execution on the restored image. `nested_exit` checks the validated
  gas left on success or a caught panic. These proofs quantify over
  arbitrary finite trees with resolved, in-range indices and correctly
  paired prefixes. They assume publication preserves previous outputs
  and leave the gas consumed by the child, the classification of its
  outcome and any capacity failure to the caller.
* Quint uses two addresses, two keys per address, depth up to four and
  one-word messages. It checks the reverse journal against replay of
  operations filtered by their enclosing frame IDs. A separate fold over
  **all** attempts computes expected gas. Explicit ticks represent program
  costs. Fixed tests cover below and exactly at each debit and entry boundary.
* [calls.py](calls.py) compiles the complete Quint test traces and closed
  seeded random traces into actual CPU words and typed syscall hints.
  The CASM checks failure flags, payload words and lengths. [calls.c](calls.c)
  runs the real route host twice with rewind. The driver compares storage,
  ordered writes, event and message contents, gas, panic, work counts and
  surviving return count. Negative controls inject a 161-bit destination,
  message exhaustion, a CPU assertion in a grandchild and an excessive
  refund. These finite checks cannot establish C source refinement.

The model assumes gas-threading CASM. The handler cannot enforce all compiler
charges in arbitrary bytecode. Only the Sierra handler profile above is
covered, with known deployed targets, Ethereum L1 destinations, at most 96
payload words per message and up to 127 words per caught panic before its
marker. The host's existing depth, arena and step limits still apply.
CairoSteps accounting, L3 rules, actual delivery, arbitrary syscalls,
authentication, validation, fees, class replacement, deployment, and
sequencer or proof-system acceptance are outside the claim.

From `cairo-vm-c/`, the following commands reproduce the call checks.

```sh
lean formal/Calls.lean
verifast -target Linux64 -c -I include -I bench/contracts formal/source/calls_verifast.c
python3 -B formal/source/calls_mutants.py
cbmc -Iinclude -Ibench/contracts formal/source/calls_cbmc.c --function nested --unwind 4 --unwinding-assertions --unsigned-overflow-check
quint run formal/Calls.qnt --backend=typescript --invariant=inv --max-samples=500 --max-steps=24 --seed=0xb
make build/libcvm.a
cc -std=c89 -O3 -Iinclude -Ibench/contracts formal/calls.c bench/contracts/routes.c build/libcvm.a -o build/formal-calls
python3 -B formal/calls.py build/formal-calls
```
