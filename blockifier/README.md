# Blockifier in C

This is a sequential Starknet 0.14.4 execution engine built on
[cairo-vm-c](../README.md). Its reference is
[Blockifier 0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier).
The C library performs transaction execution, including Cairo account
validation and the token call that pays the sequencer. Rust is an optional
consumer and an independent comparison target. Keep the existing node
executor authoritative while checking candidate equivalence.

## Build and check

Use an LP64 Linux or macOS host with GCC or Clang, GNU Make, Python 3.11+
and OpenSSL 3 development headers. Run in this folder.

```sh
make -j4 all            # build/libblockifier.a and build/libblockifier.so
make check              # all tests, the signed run and the check below
make mutations          # plant mistakes and see that the tests find them
make sanitize           # with GCC on Linux
make compare            # against the published Rust Blockifier, needs cargo
cargo test --manifest-path rust/Cargo.toml
```

The folder depends on cairo-vm-c only as any other program does. `make`
installs it from `CVM` (by default the folder above) into `build/cvm` and
compiles against those headers. `check_public.py` refuses everything that
[engine.h](../include/engine.h) does not list as stable: other headers,
other names, and other symbols in the objects. Link C consumers against
`build/libblockifier.a build/cvm/lib/libcvm.a -lcrypto` in that order and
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
memory: fifty nested calls took 28 MB. Calls that use most of the gas of a
transaction can need more and give `BF_LIMIT`. For those create a second
executor on the same state with `limits.vm = cvm_large_limits`, run the
transaction again and destroy it after. It reserves about 5 GB of address
space per depth and can keep some gigabytes. The executor does not do this
by itself, because only the caller knows how much memory a block may take.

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
   Use the active node's class costs. The built-in estimator implements
   the public release. The tuned fork uses different class hash step costs.
3. Supply the N−10 block hash at heights 10 and above. The candidate
   writes the history contract, runs V3 accounts in order, charges fees,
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
| `bf_execute` with `BF_CANDIDATE` | Fee-paying V3 Invoke, Declare and DeployAccount, strict nonce, validation and fee checks. The lower level API needs a bouncer in `BfLimits` for block admission. |
| `BF_PREFLIGHT` | Validates an Invoke without running its payload. Simulates Declare and DeployAccount through fee transfer. Rolls back all writes and reserves no capacity. |
| `BF_QUERY` | Runs a noncommitting transaction, including query-bit inputs. Balance, fee and nonce checks still apply. |
| `BF_REPLAY` | Also permits supported older envelopes and L1 handlers under the selected 0.14.4 rules. |
| `bf_view` | External call with zero caller, at most 100M Sierra gas and 1M Cairo steps, discarding all changes. A view that reads its transaction info is `BF_UNSUPPORTED`. |

A successful paid revert commits the nonce and fees while rolling back
the execution subtree. A failed validation commits nothing. A local read
fault, unsupported feature, VM error or exhausted worker limit aborts the
candidate. Never interpret one of those as a bad signature or a paid
revert. The state cache retains reads across rollback. Run simulations on
a separate overlay when collecting a block's exact initial read set.

## Embedding in Perseverance

The [Rust binding](rust/src/lib.rs) exposes a scoped `Parent` trait and returns
owned receipts, calls, events, messages, resource counters, initial reads
and state changes. It is [a crate of its own](rust/Cargo.toml) on top of
the Rust binding of cairo-vm-c. The optional
[Starknet adapter](rust/starknet.rs) consumes typed `BlockInfo` and
`executable_transaction::AccountTransaction` values. It rejects unknown
versions, checks the chain encoding, converts field elements without
assuming an upstream memory layout, and checks every supplied hash against
the computed one before handing results to the caller. The
[CASM loader](rust/src/casm.rs) takes the hints from cairo-vm-c and adds the
costs of the class hash. The adapter is a module to include in a consumer
with its own pinned `starknet_api` and `starknet-types-core`.

Use [the typed integration test](oracle/bridge.rs) as the consumer
example. Connect the reader to the same pinned parent used by the node,
preserve its verified declaration checks and pass the deployment's
capacity and class metadata. Compare results before applying any effects.
The candidate adapter takes already admitted account envelopes. It
cannot replace the node's stateless gateway or authenticated class store.

## What is covered

| Component | Implementation and evidence |
| --- | --- |
| Transaction identities | [Hash inputs and archive rules](tx.md), including deployment address derivation and fixed mainnet examples |
| State | [Nested journals, storage, class declarations, aliases and OS reads](state.md) with a randomized model and rollback tests |
| Execution | [Transaction phases](execute.c), [calls through cairo-vm-c](call.c), [curve arithmetic](crypto.md), [trees of calls](test_calls.c) and [planted mistakes](mutations.py) |
| Charging | [Fee checks and gas estimates](fee.md), Sierra gas and CairoSteps counters, DA, reverted work and a Cairo fee transfer |
| Capacity | [Eight admission dimensions, class hashing and migrations](bouncer.md) with standalone and marginal checks |
| Real contracts | [Offline signed deployment and payments](signed/README.md), signature and nonce rejection, failed multicall rollback and an ERC20 view |
| Comparisons | [Published Blockifier, in CI](oracle/README.md#the-published-crates), [Rust oracle](oracle/README.md), [full candidate comparison](oracle/full/README.md) and [measurements](oracle/results.md) |

## What interface 2 of cairo-vm-c lacks

The executor says `BF_UNSUPPORTED` in these cases, where Blockifier has an
answer:

* **A rule ends an execution after a contract wrote storage**, for example
  a multicall whose first transfer succeeds and whose second call goes to
  an address without a class, or one that then deploys a contract whose
  constructor fails. The receipt has no accesses after
  `CVM_ENDED`. The status, gas and fee are known, but the first write to a
  slot also reads it, and the Starknet OS needs that old value. So
  `BF_CANDIDATE` and `BF_REPLAY` refuse, while `BF_QUERY` answers. The
  smallest addition is `accesses` after `CVM_ENDED`, none of them to apply.
* **A view that calls GetExecutionInfo.** Blockifier's default transaction
  has version 0 and resource bounds, and the library refuses bounds below
  version 3. The smallest addition is to allow them.

Also, the hash permutations of the library are no promise, so
[permute.c](permute.c) has small ones for transaction hashes. The safe
Rust types do not give out their pointers, so [class.rs](rust/src/class.rs)
owns raw ones. The library has text for a failure, but `BfReceipt` has no
room for the revert text of Blockifier.

## Remaining replacement criteria

* cairo-vm-c executes Cairo 1 typed hints. Deprecated Cairo 0
  contract execution, unrestricted legacy hints, old protocol schedules,
  Deploy and Declare v0/v1 execution and proof-fact transactions are
  outside the current implementation. Nested CASM segment trees and
  unrecognized hints fail loading. The VM and receipt arenas have finite
  configured limits. A local limit can stop an otherwise valid candidate.
* Blockifier's concurrency scheduler, complete error and revert traces,
  every failure and resource boundary, and all call-tree equivalences are
  outstanding. The tests cover a finite set of programs and inputs.
* A production switch requires a node-side backend selection path,
  verified parent and class adapters, comparison on representative
  mainnet and contract workloads including failures, and checks of the
  resulting commitments and OS handoff. This repository does not change
  Perseverance's active executor. No proof establishes universal
  equivalence between this implementation and Rust.
