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
  Recompile callers with this header. `SnosSite.refs` grew from five
  entries to six to accommodate `LoadCommonTxFields` and storage writes.
  Resolve Cairo AP tracking and structure offsets when producing the map.
  The dispatcher evaluates references at the current registers before
  execution. For example, `{SNOS_FP_INDIRECT, -3, 2}` means
  `memory[memory[fp-3]+2]`. The integer operand form is input-only.
* Pin the exact map alongside the program. Reject **every** unsupported
  site at lowering time. A PC without entries is an ordinary instruction.
  No dispatcher can detect a hint silently removed by its loader. Dynamic
  bytecode, general syscall dispatch and the full state update and class
  loaders remain unsupported.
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

### Transaction fields and gas

The following hints run after `SNOS_LOAD_NEXT_TX` and may precede
`SNOS_START_TX`, matching the [account transaction functions](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/apollo_starknet_os_program/src/cairo/starkware/starknet/core/os/execution/transaction_impls.cairo).

* `SNOS_LOAD_COMMON_TX_FIELDS` assigns the tip, paymaster span and both
  DA modes. Reserve a paymaster segment followed by nine cells for three
  resource bounds. Each row contains a name, u64 maximum amount and u128
  maximum price. The order is `L1_GAS`, `L2_GAS`, `L1_DATA`.
* `SNOS_PREPARE_CONSTRUCTOR` assigns the salt, class hash and constructor
  calldata span for deploy-account transactions.
* `SNOS_DECLARE_TX_FIELDS` assigns sender, deployment span, class hash
  pointer and compiled hash for declarations. Reserve a separate cell
  for the class hash after the deployment segment. The Sierra component
  hash preimage still requires a loader.

JSON admission retains its existing restrictions. The low-level hints
also test nonempty paymaster and deployment spans directly. A query or
L1-only resource envelope fails at load. Gas comparisons use full felts,
with an entry point budget of 10000. The block hash buffer test checks
the block identity and excludes the ten newest block numbers.
`SNOS_FILL_RC96` fills holes before the supplied stop pointer, preserving
existing cells and rejecting pointers outside the RC96 segment.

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
initial dictionaries alone cannot service contract calls or Patricia updates.

### Storage updates and reverts

Including a storage operation from `SNOS_WRITE_OLD_BLOCK` through
`SNOS_UPDATE_ALIAS_COUNTER` enables a mutable view over the immutable
hydrated reads. Initialize both dictionaries first. Unknown storage
addresses or keys fail, including attempts to write an uncaptured slot.
The cache compares all limbs and uses a 32-bit bucket per hash slot.
Reserve the next power of two above or equal to `2 * read_limit` buckets.
Only the prefix sized for this block is cleared. Charge `key_limit` one
entry per distinct changed slot, including temporary writes later reverted.
Repeated writes reuse that entry. No new heap allocation occurs on a hint.

1. Before the first transaction, `SNOS_WRITE_OLD_BLOCK` stores the
   authenticated hash at contract 1, key `height - 10`.
2. During a started transaction with a checked hash, lower both storage
   ABIs to `SNOS_CACHE_STORAGE_READ` and `SNOS_WRITE_STORAGE`. Pass the
   modern request key or the deprecated address. The read compares the
   response against current storage. The write returns the previous
   value and the current state entry before changing the cache. Cairo
   still writes DictAccess rows and advances the contract tracker.
3. For a reverted call, `SNOS_DUMMY_OUTPUTS` allocates a three-cell
   carried output and its empty message segment. `SNOS_PREPARE_REVERT`
   binds the contract to the current scope and transaction.
   `SNOS_READ_REVERT` and `SNOS_WRITE_REVERT` follow Cairo's reverse log.
4. After all transactions, `SNOS_ALIAS_COUNTER` reads the current counter.
   `SNOS_INITIALIZE_ALIAS_COUNTER` promotes zero to 128.
   `SNOS_READ_ALIAS` and `SNOS_WRITE_ALIAS` operate on large keys in
   contract 2. `SNOS_UPDATE_ALIAS_COUNTER` stores the resulting counter.

Finish requires the old block write and exact agreement with the native
net storage diff, including the number of changed keys. Extra writes,
missing changes and mismatched final values fail. This comparison is
separate from state proof and transition verification.

## Authenticated commitment hints

For a map using any commitment hint, stage the block first. The provider
uses the chain's verified parent and successor snapshots plus the retained
class proof. It borrows the exact staged job until the run returns.

```c
const char *why = snos_chain_stage(chain, input, workspace, session, workers, report);
if (why) return why;
const SnosPending *pending = snos_chain_pending(chain);
CvmError err = snos_dispatch_bind_pending(d, pending);
if (err) return cvm_error(err);
SnosProvider provider = snos_dispatch_provider(d);
return snos_chain_run(chain, &provider, out, report);
```

After successful consumption, commit using the pending block hash.
On failure, either discard the pending block or retry from the bind
step. Every prepare consumes its binding, including a rejected prepare.
Binding checks the block and parent identities, both state roots and
the unchanged class root. The class index is mandatory for nonempty
blocks. Keep the staged input, arenas and snapshots unchanged throughout.
Never manufacture a pending job from unverified caller data.

* `SNOS_STORAGE_ROOTS`, `SNOS_STATE_ROOTS` and `SNOS_CLASS_ROOTS` set
  the active tree and write its old and new roots. The storage variant
  requires the contract in both snapshots. `SNOS_READ_OPTIMIZED` enables
  the read/write split for the current storage tree.
* Pass the sorted, unique three-cell DictAccess rows to
  `SNOS_BUILD_DESCENT_MAP`. Use height 251, the selected roots, and
  at most `squash_limit` rows. Cairo handles the zero-update case
  directly. A split read list gets only the previous traversal. Writes
  and ordinary unsplit lists require both previous and new traversals.
* Each `SNOS_ENTER_NODE` starts one traversal. The typed decode, case
  and child hints operate on a range of the original, write-once VM
  rows. `SNOS_DESCEND` computes the longest common path across the
  update range and both trees. `SNOS_SPLIT_DESCEND` returns its length
  and word. Use `SNOS_EXIT_SCOPE` for all corresponding exits. The
  dispatcher checks the path, child order and both leaf values. A missing
  opening, unvisited child or unfinished traversal rejects the run.
* `SNOS_LOAD_EDGE` reserves three cells for length, path and bottom,
  and sets the hash result to the node minus the length in the field.
  `SNOS_LOAD_BOTTOM` and `SNOS_PREPARE_BINARY` supply both hash inputs.
  Only nodes reached from the chosen roots are eligible. Pedersen uses
  segment 3 and class Poseidon uses segment 9. Cairo supplies the other
  builtin fields. The VM checks the resulting instances.

In the map, pass a destination explicitly for every `[ap]` result
shown in the header. Allow one scope for each active traversal level.
The dispatcher reserves at most 252 frames, each holding a range and two
tree cursors. The sorted VM rows stay in place. No update tree is
materialized and no per-node allocation occurs in the hint provider.
The Cairo program still needs space for edge segments and builtins.
The reference layouts are in [Cairo 0.14.3a3 Patricia](https://github.com/starkware-libs/cairo-lang/blob/8262bd97a01e47e4ffe5dc4a1b51f84a496176a6/src/starkware/cairo/common/patricia.cairo)
and [the Poseidon variant](https://github.com/starkware-libs/cairo-lang/blob/8262bd97a01e47e4ffe5dc4a1b51f84a496176a6/src/starkware/cairo/common/patricia_with_sponge.cairo).

## Verification

`test_dispatch_block.c` uses the synthetic block at height 17 generated
by the smoke suite. It rejects a corrupt alias before dispatch, then
runs the real Blockifier empty-block path, checks both state entries
in VM memory and reconciles the buffered write. Another test program walks
both authenticated storage roots for key 7, splitting a 251-bit edge into
a 250-bit edge and a binary node. It exercises three Pedersen instances.
The read-only case walks the alias counter using only the previous tree.
Negative cases cover stale bindings, mismatched roots, incorrect paths
and skipped branches. Fixed test roots and synthetic output stay in the
test binary.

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

### Cairo 1 storage syscall responses

For a storage-only call, use `SNOS_SET_SYSCALL_PTR` with its checked
index and the start of the syscall segment. At each contract syscall
site pass the current pointer to `SNOS_STORAGE_SYSCALL`. The dispatcher
checks the [request layout](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/apollo_starknet_os_program/src/cairo/starkware/starknet/common/new_syscalls.cairo),
selector, zero address domain, key and gas. After the 10000 base charge,
the remaining debit is 14070 for reads and 49970 for writes. A successful
request consumes exactly one matching access, including the write value
when present. The VM receives the remaining gas, success flag 0 and, for
reads, the captured value. Out of gas preserves the supplied gas and
writes flag 1 and a one-felt error span in a new segment without consuming
an access. Close with `SNOS_CHECK_SYSCALL_END` using the returned pointer.
An incorrect pointer, unsupported selector or unfinished call fails.

These response hints run during contract execution. The OS subsequently
checks storage in [execute_storage_read and execute_storage_write](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/apollo_starknet_os_program/src/cairo/starkware/starknet/core/os/execution/syscall_impls.cairo).
Map the storage update hints there. Applying writes while producing a
response would lose the previous value needed by the OS. The unit tests
seed request cells directly and check response layouts, gas boundaries,
RC96 holes, reverts, aliases, cache reuse and final diff mismatches.
