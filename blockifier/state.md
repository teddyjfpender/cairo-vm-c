# Transactional state

The reference is [Blockifier 0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier/src)
under `state/cached_state.rs`, `state/stateful_compression.rs` and
`blockifier/block.rs`. This API implements a sequential overlay over one
immutable pre-block snapshot. The embedding node owns durable persistence,
trie updates and the registry of executable class images.

## Block lifecycle

1. Create a fresh `BfState` with a snapshot reader. A missing leaf returns
   success and zero. I/O failure or an incomplete witness returns failure.
   A null reader means the entire initial state is zero except explicit seeds.
   For replay with a partial snapshot, install a reader that fails on unknown
   keys. Seeded but unused leaves stay out of the read set.
2. Call `bf_state_preprocess` with the hash of block N−10, or NULL when
   N < 10. This puts the historical hash under the correct height at system
   address 1. Repeating that update has no additional effect.
3. Open a savepoint for each transaction and further savepoints for nested
   calls. The executor handles these during normal execution. Read a
   transaction diff at its open depth before commit. A parent diff includes
   live child changes. Rolling back a parent undoes even committed children.
4. At block close, `bf_bouncer_finalize` allocates aliases at system address
   2 and applies queued class migrations. Without the bouncer,
   `bf_state_allocate_aliases` handles aliases alone. The host must handle
   migrations in that case. Alias allocation walks changed contracts in
   ascending order, then their ordered slots before each contract address.
   Values below 128 stay literal. Slots under addresses 0 through 15 also
   stay literal. Storage and contract addresses share one alias map.
5. Consume `bf_state_diff(state, 0, ...)` for the canonical state changes.
   Use `bf_state_compressed_diff` for the aliased key representation. Both
   stream the old and new values and include the declaration flags used by
   the class registry. Omit those flags when constructing the four-map
   commitment state diff. The stream is unsorted. Apply the target format's
   ordering when serializing. Stage visitor output until the call succeeds.

## Storage and accounting

The state index uses power-of-two open addressing with full key comparisons
and a maximum load of 75%. The dense cell array retains pre-block and current
values. A first write always reads the prior value, even for write-only
execution. A backend error cannot introduce a default value into the cache.
The index is local to one execution strand. The caller should enforce block
and transaction limits since the state grows with the working set.

Each savepoint has one undo record per distinct modified leaf. Entries and
predecessor links are indices so resizing the cache preserves them. On
commit, the child promotes only records absent from its parent. On rollback,
it restores the saved values and predecessor links. Neither path allocates.
Diff iteration takes time proportional to the journal range at the requested
depth. The first old value and last live value determine each net change.
Two successive changes from zero to one and back to zero cancel in the
block diff. The [bouncer](bouncer.md) separately remembers admitted keys.

Counts include each modified contract once, even across the nonce, storage
and class hash maps. Allocations count only zero-to-nonzero storage changes.
For fee accounting pass the low balance key derived by `bf_balance_key`,
or NULL for L1 handlers. The fee token is excluded from the contract count.
The expected payer slot adds one storage change only if absent. This synthetic
change does not create an allocation. Sequencer balance writes enter the
post-transfer state diff through actual execution.

`bf_state_reads` includes initial values from rolled-back calls.
`bf_state_os_reads` also loads class hashes and nonces for touched contracts
and compiled hashes for queried declarations and for each class that a call, a
deployment or a replacement looked up. It omits declaration flags. If a read fails, no
part of the stream is given out, and the next attempt continues with the reads that
are missing.
These cache-wide read sets can include rejected attempts and simulations.
Use a fresh snapshot for exact candidate replay. Visitors and readers are
synchronous, borrow their arguments and cannot mutate or reenter the state.

## Tests

`test_state.c` compares 100,000 deterministic operations against a separate
full-copy model with 40 nested savepoints, all five maps and high-limb keys.
It checks canceled changes, reader failures, fee accounting and OS read
completion. The alias test uses the reference `test_iterate_aliases` ordering
and exercises rewind of the complete alias allocation.

`test_publish.c` runs 1,500 random blocks of overlapping overlays. A model of plain
arrays, with a full copy per savepoint and nothing of the table or the journal, gives
each value, pre-block value, touch, diff and count, and the decision about each stale
overlay with its tag. A second state runs the same transactions in order for the order
of the streams. The names of leaves differ in single limbs, tables grow during a
publication, the host fails between the reads for the OS, and the parent rolls back in
reverse. The run fails if one of these did not happen often enough.
