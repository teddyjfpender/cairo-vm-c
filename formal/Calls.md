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

## C code and cost

[src/call.c](../src/call.c) runs calls and [src/state.c](../src/state.c) keeps
their effects. [docs/host.md](../docs/host.md) has the interface.

A call notes **three cursors** when it starts: writes, events and messages. A
successful call needs no storage copy. A failed one reverses the writes since
then, including repeated writes and newly occupied slots, then restores the
other cursors. This costs O(1) to open and O(writes since entry) to undo. Gas,
steps and syscall counts of a failed call stay. The receipt keeps its record,
marked `undone`.

The 0.14.4 resource table charges 100 per step and 70 per range check. The
compiler prepaid 10,000 per syscall, so the library subtracts the excess over
that. All of these numbers come from the caller's
[rules](../examples/starknet_0_14_4.h).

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
returns the child's panic words followed by `ENTRYPOINT_FAILED`. Any other
error ends the whole request.

## C proof boundary

The library and the [VeriFast entry](source/calls_verifast.c) include the
same C89 functions, [src/journal.h](../src/journal.h) and
[src/gas.h](../src/gas.h). The loop proof
has no unrolling limit. The storage model associates every physical index
with its occupancy flag and all four unsigned long limbs. Its separation
predicate leaves keys, addresses, marks, output payloads and resource
counters outside the writable footprint during rollback.

| Function family | Machine-checked C postcondition |
| --- | --- |
| `journal_store` | Saves the prior occupancy and value at the chosen index, installs the new value, increments the cursor and preserves the result of replaying the inverse log. |
| `undo_rows`, `restore_effects` | Fold every row of the suffix newest first and restore the three cursors. Repeated writes may hit the same slot. |
| `checkpoint`, `reserve_item` | Save exact cursor values. A reservation publishes the old index and advances once, or leaves both words unchanged when the list is full. |
| `close_call` | A failed call loses its writes, events and messages. A successful one keeps all of them. |
| `charge` | Takes the exact price, or leaves the counter alone if it is too small. |
| `valid_counter` | A returned counter is good up to the start of the program plus the entry charge, without wrapping. |
| `syscall_debit` | Price less the prepaid part plus the items, without wrapping for every price below 2^32 and up to 2^31 − 1 items. |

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
swaps. [Mutation checks](source/calls_mutants.py) require VeriFast to reject
nine faults in temporary copies, including loss of the high limb, event
leakage and a one-unit error at the refund boundary.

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
  runs them twice through the public interface. The driver compares storage,
  ordered writes, event and message contents, gas, failure and the numbers of
  calls and syscalls. Negative controls inject a 161-bit destination,
  message exhaustion, a CPU assertion in a grandchild and an excessive
  refund. These finite checks cannot establish C source refinement.

The model assumes gas-threading CASM. The handler cannot enforce all compiler
charges in arbitrary bytecode. Only the four syscalls above are covered, with
known deployed targets and Ethereum L1 destinations. Steps-metered calls,
library calls, deployment, class replacement, the other syscalls, validation
and fees are outside the claim. [tests/calls.c](../tests/calls.c) and
[tests/syscalls.c](../tests/syscalls.c) test those by example.

## Run it

```sh
make check-source-calls   # VeriFast, CBMC and the nine broken versions
make check-formal-lean    # Calls.lean and Journal.lean, with the other theorems
make check-quint          # the model, and its paths replayed on the library
make verify-quint         # bounded search
```
