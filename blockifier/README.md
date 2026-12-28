# Blockifier in C

This is an execution engine for Starknet 0.14.4, and for [0.14.5 as it was at a
release candidate](fee.md#starknet-0145), built on
[cairo-vm-c](../README.md). Its reference is
[Blockifier 0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier).
The C library performs transaction execution, including Cairo account
validation and the token call that pays the sequencer. Rust is an optional
consumer and an independent comparison target.

**It does not replace the Blockifier of a node yet.** No node runs it. Use it
beside the executor that you have, compare every block, and keep the other
one's result. [Scope of replacement](#scope-of-replacement) says what is missing.

[Failure handling](failure.md) defines how to
distinguish a paid revert from a rejected transaction or an unavailable
answer. [Parallel execution](parallel.md) describes ordering, conflict
recovery and the scope of the verification. [The measurements](oracle/speed.md)
compare earlier revisions with two Rust executors.

## Build and check

Use an LP64 Linux or macOS host with GCC or Clang, GNU Make, Python 3.11+
and OpenSSL 3 development headers. Run in this folder.

```sh
make -j4 all            # build/libblockifier.a and build/libblockifier.so
make check              # all tests, the signed run and the check below
make mutations          # plant mistakes and see that the tests find them
make sanitize           # with GCC on Linux
make race               # ThreadSanitizer, with Clang on Linux
make proofs             # with Lean and CBMC: first `make -C .. proof-tools TOOLS="lean cbmc"`
make results            # recompute the stored measurements, runs nothing anew
make compare            # against the published Rust Blockifier, needs cargo
cargo test --manifest-path rust/Cargo.toml
```

All of it uses the VM of this tree, interface 3, and refuses another interface.
To run against another checkout use an absolute path. The [Rust comparison](rust/README.md#another-checkout-of-the-vm)
also needs the matching binding.

```sh
export CAIRO_VM_C=/path/to/cairo-vm-c-main
make CVM="$CAIRO_VM_C" check
```

The formatter is built from the VM checkout's examples/revert_text.c, and
the test of Cairo 0 is its tests/legacy.c.
The rest of the executor uses the installed VM API. `make`
installs it from `CVM` (by default the folder above) into `build/cvm` and
compiles against those headers. `check_public.py` refuses everything that
[engine.h](../include/engine.h) does not list as stable: other headers,
other names, and other symbols in the objects. Link C consumers against
`build/libblockifier.a build/cvm/lib/libcvm.a -pthread -lcrypto` in that order and
use `-Ibuild/cvm/include/cairo-vm-c -I.`. Rebuild both libraries with
matching flags before embedding.

## What cairo-vm-c does, and what is here

The library runs one contract call and everything below it. It decodes and
charges syscalls, keeps the call stack, undoes failed inner calls, and
returns a receipt with the accesses to apply. It never changes a state.
[call.c](call.c) is the only file that calls it. That file answers its
questions from the block state, applies its receipt and says what each
status means for a transaction:

| cairo-vm-c | Here |
| --- | --- |
| `CVM_RETURNED` | The call counts. Its accesses go to the state |
| `CVM_PANICKED` | `BF_REVERTED`: a paid revert in execution, else a rejection |
| `CVM_ENDED` | The same, for a rule of the protocol that no contract can catch, such as a call to an address without a class |
| `CVM_UNSUPPORTED`, a limit | `BF_LIMIT`, or `BF_LOCAL` without memory |
| `CVM_UNSUPPORTED`, a hint or the return frame | `BF_VM_ERROR` |
| `CVM_UNSUPPORTED`, all else | `BF_UNSUPPORTED` |
| `CVM_HOST_FAILED` | `BF_LOCAL` |

Only the first three say something about the transaction. The others abort
the attempt, and no receipt of it may be used. A depth of calls below the
protocol's fifty in `BfLimits` is this node's bound and gives `BF_LIMIT`.

Transaction hashes, the state and its journal, phases, fees, block
capacity, class migrations, candidates and curve arithmetic are this
folder's own.

**Limits and memory.** `bf_limits` serves calls of usual size. A machine
reserves address space for each depth and only touched cells become real
memory: fifty nested calls took 28 MB. A valid transaction can need more than these
limits, also a cheap one. The candidate calls and sessions reach them after
([test_mixed.c](test_mixed.c) checks each number and the next one):

| In one transaction of the test contract | Runs with the usual limits | L2 gas of that |
| --- | ---: | ---: |
| events | 248 | 13 million |
| calls below the first | 248 | 39 million |
| reads of different slots | 1,170 | 60 million |

An executor of `bf_create` with `bf_limits` has fewer arrays and ends sooner. One execution may use 1,110 million, so this is no rare case.

`BfHost.large` says what to do then. With 0, the default, the block ends with `BF_LIMIT`.
Otherwise it is the number of bytes of address space that a second worker may take. That
one is made for this transaction, with the largest limits, runs it again from the same
state and is destroyed. There is at most one at a time, also with many workers. It takes
5 to 11 GB of address space for each depth of calls. The three tests above, two or three
calls deep, needed 10 to 33 GB. Of that 0.5 to 1.3 GB became real memory at the peak, and
one event more than the usual limits took 5 ms and not 2 (on a laptop that was in use).
2^38 bytes were enough for all tests. On a machine that does not overcommit memory it may
not get them, and then the answer is still `BF_LIMIT`.

**The second worker has limits too**, for example 6,400 arrays or arrays of 65,536 cells,
and 4,000 calls in one transaction exceed them. So `BF_LIMIT` stays possible for a valid
block, and whoever has only this executor stops there. Keep another one ready. The
incremental `bf_execute` does not repeat anything by itself: make a second executor on
the same state with `limits.vm = cvm_large_limits`.

## The version of a block

`BfBlock.version` is the exact `starknet_version` of the header, and all prices,
limits and rules follow from it. There is no default and no nearest version.
`bf_create` and the candidate calls take 0.14.4 and 0.14.5. `bf_create_replay` takes
the 15 versions of [fee.md](fee.md). An empty, unknown or malformed name, or one with
an ending more, gets no executor, and a candidate returns `BF_UNSUPPORTED` before it
asks the host for anything. `bf_version_fault` says why in a line that names the
version, for example `blockifier-c has no rules for new blocks of Starknet 0.14.6`.
In Rust `Version::new` gives the same line. One session can run blocks of both
versions in any order.

## Executing a fixed candidate

The entry point is [bf_run_candidate](candidate.h). It owns a fresh
overlay, worker and bouncer for the duration of one synchronous call.

1. Pin an immutable parent snapshot and class registry. Return a successful
   zero for a genuinely absent leaf and fail the read on an unavailable
   witness or database error. Supply the chain ID, timestamp, fee tokens,
   sequencer, prices, DA policy and capacity limits for the proposed block.
2. Load authenticated class images with the same engine. The resolver
   supplies Sierra metering mode, class sizes and hash resource estimates.
   Bind a declaration to verified Sierra and CASM before execution.
   Select the active node's [class pricing](bouncer.md) when loading
   each image. Use `BF_PUBLIC_OS` for the public release and
   `BF_CHAINED_OS` for the tested tuned fork.
3. Supply the N−10 block hash at heights 10 and above. The candidate
   writes the history contract, executes V3 accounts and paid v0 L1 handlers
   in proposal order, charges fees,
   checks each transaction against block capacity and closes the block.
4. Copy the tentative receipt spans in the callback. Finalization adds
   aliases and class migrations, then emits OS reads and both state diffs.
   Discard **every** staged result unless the entire call returns
   `BF_INCLUDED`. Never publish a prefix of a rejected candidate.
   The node remains responsible for ordering its encoded commitment,
   computing roots, publishing accepted classes and persisting state.

For incremental construction see [blockifier.h](blockifier.h). Each
executor and state belongs to one thread. Immutable images and engine
tables may be shared. Receipt pointers expire on the next attempt or at
destruction. The caller must keep the engine, images, parent, state and
callbacks live. Avoid reentry and mutation in callbacks.

| Operation | Effect |
| --- | --- |
| `bf_execute` with `BF_CANDIDATE` | Fee-paying V3 Invoke, Declare and DeployAccount, strict nonce, validation and fee checks. Paid v0 L1 messages must be authenticated and ordered by the host. The lower level API needs a bouncer in `BfLimits` for block admission. |
| `BF_PREFLIGHT` | Validates an Invoke without running its payload. Simulates Declare and DeployAccount through fee transfer. Rolls back all writes and reserves no capacity. |
| `BF_QUERY` | Runs a noncommitting transaction, including query-bit inputs. Balance, fee and nonce checks still apply. |
| `BF_REPLAY` | Permits supported older envelopes under the rules of the block's version. |
| `bf_create_replay` and `bf_replay` | Take also the older versions, and require a matching archive hash before transaction execution. |
| `bf_view` | External call with zero caller, at most 100M Sierra gas and 1M Cairo steps, discarding all changes. GetExecutionInfo uses the default view transaction. |

A successful paid revert commits the nonce and fees while rolling back
the execution subtree. A failed validation commits nothing. A local read
fault, unsupported feature, VM error or exhausted worker limit aborts the
candidate. Never interpret one of those as a bad signature or a paid
revert. [Some envelopes](failure.md#envelopes-without-a-verdict) that Blockifier executes
are `BF_UNSUPPORTED` here. The state cache retains reads across rollback. Run simulations on
a separate overlay when collecting a block's exact initial read set.

## Historical replay

For an authenticated block, put the exact version string of its header into
`BfBlock.version` and use `bf_create_replay`. This constructor
rejects unknown versions and a modern bouncer. Only `bf_replay` executes on
that handle. Supply each archive hash in block order and validate the output
against the block commitments before publishing state. There is no global
version switch, automatic height inference or implicit fallback.

The [15 pinned schedules](fee.md#historical-schedule-differential) cover
0.13.0 through 0.14.5, including 0.13.1.1 and 0.13.2.1. Replay selects
the execution budgets, syscall and builtin prices, transaction and DA
overhead, gas and fee checks, event limits, validation rounding, account
compatibility lists, Cairo 0 redeclaration rule, metering and nested
failure behaviour. For 0.13.1 only, inner events remain in receipts but
do not contribute to the archival data charge. Before 0.13.4, inner
panics stop the parent even when it would have caught them.

Before 0.13.4, validation and execution contribute separate state diffs
to the fee. A validation write undone in execution still counts once.
The final state always reflects the net change.

For 0.14.1 and later, supply an authenticated `compiled_hash_v2` on
Declare V3. Replay checks it against the envelope and the class record.
Flag classes requiring migration with `migrate`. Replay stops with
`BF_UNSUPPORTED` on such a class when migration is active. This API
executes transactions only. The host must handle block preprocessing,
aliases, class migrations, block limits and state commitments separately.

For all-resource Invoke V3 on the replay-only handle, use proof facts only
from a block the host has already authenticated, including its proofs.
Replay checks the complete transaction hash, the virtual OS markers and
allowlists, the block hash at storage address 1 and its ten-block lag, and
the chain and STRK config hash. Protocol 0.14.2 admits PROOF0 and uses
config V3. Protocol 0.14.3 admits PROOF1 and switches to config V4.
Protocols 0.14.4 and 0.14.5 admit PROOF1 and PROOF2 with different
program allowlists. Schedules before 0.14.2 reject
nonempty proof facts. These are Blockifier prechecks. The C executor
does not verify proofs, and ordinary handles reject proof facts.

The [signed comparison](oracle/README.md#signed-execution) runs a fixed
synthetic sequence with each set of rules. It checks the transitions between
schedules, without claiming that modern test classes or all-resource V3
envelopes were deployed or accepted on the earlier networks. It does not
measure mainnet coverage. The modern candidate, block admission, migration
and node interfaces take only 0.14.4 and 0.14.5.

## Embedding in a Rust node

The [Rust binding](rust/src/lib.rs) exposes a scoped `Parent` trait and returns
owned receipts, calls, events, messages, resource counters, initial reads
and state changes. It is [a crate of its own](rust/Cargo.toml) on top of
the Rust binding of cairo-vm-c. The optional
[Starknet adapter](rust/starknet.rs) consumes typed `BlockInfo` and
either a slice of `executable_transaction::AccountTransaction` or a mixed
slice of `executable_transaction::Transaction`. It refuses other
versions by name, checks the chain encoding, converts field elements without
assuming an upstream memory layout, and checks every supplied hash against
the computed one before handing results to the caller. The
[CASM loader](rust/src/casm.rs) takes the hints from cairo-vm-c and adds the
costs of the class hash. The adapter is a module to include in a consumer
with its own pinned `starknet_api` and `starknet-types-core`.

[node.rs](rust/node.rs) takes a pinned Blockifier StateReader, BlockContext,
history and authenticated classes. It returns the candidate and a typed
BlockExecutionSummary including both class gas breakdowns. The caller
supplies a mutable Session bound to the same engine. The adapter also refuses a linked
Blockifier whose constants are not those of the pinned files, because 0.14.5 has other
numbers from one commit to the next. The [paired replay
driver](oracle/window_rust.rs) shows how to wire these together. Connect the reader to the same pinned parent used by the node,
preserve its verified declaration checks and pass the deployment's
capacity and class metadata. Compare results before applying any effects.
The candidate adapter takes already admitted account envelopes and L1
messages. The host remains responsible for L1 provenance, message ordering
and replay protection, the gateway and the authenticated class store.
The node adapter uses the linked Rust Blockifier and its matching
`cairo-vm` to cross-check the V2 digest and class price once per image.
The standalone binding and C executor have no such Rust dependency.
[More on the Rust side](rust/README.md).

## What is covered

| Component | Implementation and evidence |
| --- | --- |
| Transaction identities | [Hash inputs and archive rules](tx.md), including deployment address derivation and fixed mainnet examples |
| State | [Nested journals, storage, class declarations, aliases and OS reads](state.md) with a randomized model and rollback tests. [Publication](test_publish.c) of overlays against plain arrays and against a serial run |
| Parallel execution | [Random blocks](test_mixed.c) whose transactions depend on each other, against the serial run, and ThreadSanitizer (`make race`) |
| Execution | [Transaction phases](execute.c), [calls through cairo-vm-c](call.c), [curve arithmetic](crypto.md), [trees of calls](test_calls.c) and [planted mistakes](mutations.py) |
| Charging | [Fee checks and gas estimates](fee.md), Sierra gas and CairoSteps counters, DA, reverted work and a Cairo fee transfer |
| Capacity | [Eight admission dimensions, class hashing and migrations](bouncer.md) with standalone and marginal checks, and [a reference that counts every set again](test_admission.c) |
| Real contracts | [Offline signed deployment and payments](signed/README.md), signature and nonce rejection, failed multicall rollback and an ERC20 view |
| Comparisons | [Published Blockifier, in CI](oracle/README.md#the-published-crates), [Rust oracle](oracle/README.md), [full candidate comparison](oracle/full/README.md), [measurements](oracle/speed.md) and [the final pair](oracle/final-pair.md) |

**Real blocks.** CI does not replay them. [Two windows](oracle/window.md#windows-from-public-data) can be
fetched from a public node and replayed by anybody; the other rows need an archive that is not public.
This is what was run by hand on 27 and 28 December 2026:

| Blocks | Executor and VM | Equal to the chain |
| --- | --- | --- |
| 0–99, Cairo 0, 1,588 transactions | this folder on VM `5b2aa72` | Receipts, calls, messages, state changes, all state roots and block hashes |
| 20,061,000–20,061,099, 374 transactions, 1 and 4 workers | this folder on VM `5b2aa72` | Receipts with the texts of 95 reverts, state changes, commitments and block hashes. The state roots were taken from the archive, not computed |
| 20,061,000–20,061,199 (624 transactions) and 20,209,221–20,209,320 (300), 1 and 4 workers | [the final pair](oracle/final-pair.md): this folder on the VM at `fbaf824` and `c9d07a8` | Receipts with the texts of 139 reverts, state changes, commitments, block hashes and all state roots, computed; also against the public Rust Blockifier |
| [0–145](legacy/README.md#mainnet-continuation-through-block-145) and [20,061,000–20,061,199](oracle/window.md#one-parent-for-200-blocks) | an earlier revision, `7b42d2b`, on VM `5b2aa72` | The same, with all state roots, also against the Rust executors |

Nothing between these two ranges was replayed, so no real block of the many protocol versions between them.

## Scope of replacement

* [The Cairo 0 loaders](legacy/README.md) recognize a finite set of exact
  hint bodies and typed references. The historical driver covers specific
  envelopes and the genesis profile. Intervening pre-0.13.0 blocks,
  live proof verification, nested CASM segmentation and unsupported hint
  dialects require other paths. Local arena limits can stop a valid block.
* The [failure API](failure.md) returns ordered diagnostics separately from
  the original receipt ABI. Some instruction and malformed-frame errors
  lack canonical text. Missing diagnostics invalidate the node candidate.
* The typed adapter is for standard candidates of 0.14.4 and 0.14.5. No block of
  0.14.5 exists yet, and its numbers can still change. Its
  mainnet comparison covers V3 Invokes with V2 compiled classes.
  The lower-level C executor also accepts replay inputs and migration
  metadata. The typed adapter checks V1 migrations on a separate modified parent.
  Mixed L1 handler batches are tested with synthetic messages. Arbitrary
  protocol overrides remain outside the typed path. Its receipts do not construct
  the node's full TransactionExecutionInfo for every consumer.
* The [Lean result](Serial.lean) covers ordered scheduling, read witnesses and
  per-cell undo under explicit assumptions. [CBMC](formal/README.md) checks
  selected C table layouts and savepoint operations.
  Neither establishes universal equivalence of the two executors.
* Before a node relies on it, that node needs a way to choose its executor,
  a fallback for every answer that is no verdict, tests of its storage and of
  the Starknet OS with these results, and a measurement in its own settings.
