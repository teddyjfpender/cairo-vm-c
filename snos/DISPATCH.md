# Typed Cairo 0 and SNOS hint provider

`dispatch.h` exposes a bounded **subset** for one 0.14.4 full-output block.
The embedding program supplies the pinned bytecode and its complete, trusted
hint map. This module does not load a sequencer artifact, recognize Python
source, or select a mainnet OS. Passing the synthetic test does not establish
mainnet execution, PIE parity or proving performance.

```c
SnosDispatch *d;
CvmError error = snos_dispatch_new(&map, &d);
if (error) return cvm_error(error);
SnosProvider provider = snos_dispatch_provider(d);
const char *why = snos_block(input, workspace, state, &provider, out, report);
if (why) {
    SnosProgress p = snos_dispatch_progress(d);
    /* p.site is the last attempted site, SIZE_MAX before dispatch. */
    fprintf(stderr, "%s (site %zu, %zu hints, %zu txs)\n", why,
            p.site, p.executed, p.transactions);
}
snos_dispatch_free(d);
return why;
```

## Map contract

* Sort `SnosSite` by program counter, preserving hint order within each
  instruction. The header lists operand order. Zero unused operands.
  Resolve Cairo AP tracking and structure offsets when producing the map.
  The dispatcher evaluates references at the current registers before
  execution. For example, `{SNOS_FP_INDIRECT, -3, 2}` means
  `memory[memory[fp-3]+2]`. The integer operand form is input-only.
* Pin the exact map alongside the program. Reject **every** unsupported
  site at lowering time. A PC without entries is an ordinary instruction.
  No dispatcher can detect a hint silently removed by its loader. Dynamic
  bytecode, OS syscall and call tracking, Patricia traversal and the full
  state update and class loaders remain unsupported.
* Supply all segment capacities in allocation order. Segment 15 has four
  modular zero cells. Segment 16 starts the extra segments. Empty spans
  still allocate a segment. No direct writes to program, frame, output or
  return cells are allowed. The Cairo VM enforces write-once semantics.
* Use one dispatcher per simultaneous execution. Sites are copied once.
  Borrowed plan data must stay alive per `os.h` and `dispatch.h`.
  Reuse with `snos_block` after success or failure. Every prepare resets
  counters, trackers and scopes. Read progress before the next prepare.
  An error before `prepare` (for example a rejected proof) leaves the prior
  progress intact. Inspect `report` first.

## Supported operations and budgets

The per-PC index uses one 32-bit offset per word plus a sentinel.
`snos_index_hints` adds one 16-bit span per word when seeding the VM so
the CPU can batch fallthroughs without a callback at each instruction.
Scope depth includes the root. Dictionary entries are keyed by tracker and
all four limbs of a felt. Values may be relocatable. Copies cost one
entry per copied key. A copy visits only its own entries. Sparse resets
clear only the occupied probe slots in reverse insertion order.
Squashing sorts at most `squash_limit` rows by
felt and original index with an in-place heap. Only one squash may be
active. The hint and CPU step limits are independent. Storage for the
dispatcher is allocated at construction, with no allocation on a step
callback. Size `key_limit` for the initial state and class entries, all
copies and every distinct default-dictionary key touched in this block.
The scratch arrays cost `4 * max(read_limit, squash_limit)` bytes for row
indices plus `32 * squash_limit` bytes for squash keys.

In addition to generic loops, scopes and dictionaries, the provider
supports block info, chain config, output mode, historical hash, block
hash comparison, transaction counts, V3 envelope fields and spans,
revert status, fees, alias counter reads and compression comparisons.
Transaction handling requires load, start, hash comparison and end.
The native receipt is checked against the supplied transaction identity
on load. The alias counter must have a unique captured parent read.
Finish requires the block hash comparison, every transaction completed,
all extra segments allocated and no pending scopes or squash.

## State and class dictionaries

Pass authenticated readers and the transition check through `snos_block`.
The dispatcher consumes the hydrated `SnosCapture.os_reads` once during
initialization. It does not verify storage proofs itself. Keep
`read_limit` at least as large as the number of hydrated rows, including
when using only the alias counter. Raw first touches are unnecessary.

The following sequence corresponds to the two dictionaries in
[os.cairo](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/apollo_starknet_os_program/src/cairo/starkware/starknet/core/os/os.cairo).

1. `SNOS_INITIALIZE_STATE_CHANGES` groups all touched contracts in
   ascending address order, including those with no net writes. Each
   requires exactly one class hash and one nonce. For each address
   reserve an empty storage access log, then a three-cell
   [StateEntry](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/apollo_starknet_os_program/src/cairo/starkware/starknet/core/os/state/commitment.cairo)
   containing the parent class hash, storage pointer and parent nonce.
   Give the log enough capacity for future accesses. Storage slots are
   not written into it at initialization.
2. `SNOS_DICT_NEW` consumes the pending initial dictionary and writes
   the contract tracker pointer at AP. Each value points to a StateEntry.
3. `SNOS_INITIALIZE_CLASS_HASHES` selects the separate class hash to
   compiled hash map from the same initial reads. Follow it with another
   `SNOS_DICT_NEW`, even for an empty class map. Reserve a segment for
   each tracker. The Cairo program advances AP between calls.
4. `SNOS_STATE_ENTRY` accepts the current contract dictionary pointer,
   a contract address and a destination. It returns the tracked pointer
   without advancing the cursor. Use a constant input of 1 for the
   block hash mapping, or a runtime address for a contract.

Missing parent leaves, duplicate reads, inconsistent previous values,
duplicate OS writes and a missing or incorrect buffered block hash stop
execution. Declaration flags do not have an OS leaf. The class registry
and transition provider are responsible for authenticating them. The
initial dictionaries alone cannot service contract calls, storage syscalls
or Patricia updates.

## Verification

`test_dispatch_block.c` uses the synthetic block at height 17 generated
by the smoke suite. It rejects a corrupt alias before dispatch, then
runs the real Blockifier empty-block path and checks both state entries
in VM memory. Its tiny Cairo program asserts the alias counter, historical
hash and transaction count. Fixed test roots and synthetic output stay
in the test binary.

`test_dispatch.c` exercises the provider through `snos_execute` using a
small assembled program. The CPU writes the output and returns the
builtin stop pointers. Cases cover disordered or malformed maps, stale
dict pointers, inconsistent previous values, skipped or excessive
accesses, denied writes, stale receipts, exhausted budgets, failed
binding, dispatcher reuse and incomplete finalization.

The reference behavior comes from the [sequencer hint implementations](https://github.com/starkware-libs/sequencer/tree/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_os/src/hints/hint_implementation)
and [Cairo VM hint definitions](https://github.com/lambdaclass/cairo-vm/blob/06700cbdb710ba8dc59cdb194c20c648624d6a0d/vm/src/hint_processor/builtin_hint_processor/hint_code.rs).

## Call and access hints

Enable witness capture only with a map that consumes the complete ordered
call list and VM access log. The following six typed operations require a
started transaction and a checked transaction hash. They read the capture
directly in constant time per row, plus the span length for copies.
No additional heap storage or searches are needed.

* `SNOS_CHECK_CALL` consumes the next receipt call after matching its index,
  caller, contract, class and selector. Parent indices must precede the child.
* `SNOS_CALL_INPUT` and `SNOS_CALL_RESULT` copy a checked call's argument or
  result span into a new reserved segment. `SNOS_CALL_INFO` returns the
  Blockifier phase, VM entry point kind, delegate flag and failure flag.
* `SNOS_NEXT_ACCESS` consumes the next VM access, matching the checked
  call index, access kind, contract and key before assigning the value.
  `SNOS_ACCESS_FLAGS` returns undone and apply for the most recent record.

The numeric tags here are C API tags. Lower the pinned program's references
explicitly. A transaction cannot end with an unconsumed call or access when
a witness is supplied. The provider checks order within each list and
requires a call to be checked before its accesses. It does not reconstruct
a general syscall trace, drive dynamic contract bytecode or infer a
mainnet site map. The [test](test_dispatch.c) checks a reverted call,
missing arguments, trailing accesses, wrong identities and recovery.
