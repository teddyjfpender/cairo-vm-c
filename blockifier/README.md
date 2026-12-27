# Blockifier in C

This is a sequential Starknet 0.14.4 execution engine built on
[cairo-vm-c](../README.md). Its reference is
[Blockifier 0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier).
The C library performs transaction execution, including Cairo account
validation and the token call that pays the sequencer. Rust is an optional
consumer and an independent comparison target. Keep the existing node
executor authoritative while checking candidate equivalence.

## Build and check

Use an LP64 Linux host with GCC or Clang, GNU Make, Python 3.11+, and
OpenSSL 3 development headers with the low-level SHA compression functions
enabled. Run from the repository root.

```sh
make -j4 all blockifier
make check-blockifier check-signed
make check-candidate
make sanitize-blockifier
```

`make check-candidate` uses Cargo offline. The other commands above need
no Rust installation. Sanitizing changes the build flags. Rebuild both
libraries with matching flags before embedding. Link C consumers against
`build/libblockifier.a build/libcvm.a -lcrypto` in that order and use
`-Iinclude -Iblockifier`. The shared build is `build/libblockifier.so`.

## Executing a fixed candidate

The entry point is [bf_run_candidate](candidate.h). It owns a fresh
overlay, worker pool and bouncer for the duration of one synchronous call.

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
| `bf_view` | External call with zero caller, default transaction context, at most 100M Sierra gas and 1M Cairo steps, discarding all changes. |

A successful paid revert commits the nonce and fees while rolling back
the execution subtree. A failed validation commits nothing. A local read
fault, unsupported feature, VM error or exhausted worker limit aborts the
candidate. Never interpret one of those as a bad signature or a paid
revert. The state cache retains reads across rollback. Run simulations on
a separate overlay when collecting a block's exact initial read set.

## Embedding in Perseverance

The [Rust binding](rust.rs) exposes a scoped `Parent` trait and returns
owned receipts, calls, events, messages, resource counters, initial reads
and state changes. Enable the `blockifier` feature of
[the path dependency](../bindings/rust/Cargo.toml). The optional
[Starknet adapter](starknet.rs) consumes typed `BlockInfo` and
`executable_transaction::AccountTransaction` values. It rejects unknown
versions, checks the chain encoding, converts field elements without
assuming an upstream memory layout, and checks every supplied hash against
the computed one before handing results to the caller. The
[CASM loader](casm.rs) translates structured hints in Rust. It never
evaluates textual hints. Both modules can be included in a consumer with
its own pinned `starknet_api`, `starknet-types-core` and `serde_json`.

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
| Execution | [Transaction phases](execute.c), [worker dispatch](call.c), [nested calls and stateful syscalls](syscalls.c), [crypto syscalls](crypto.md) |
| Charging | [Fee checks and gas estimates](fee.md), Sierra gas and CairoSteps counters, DA, reverted work and a Cairo fee transfer |
| Capacity | [Eight admission dimensions, class hashing and migrations](bouncer.md) with standalone and marginal checks |
| Real contracts | [Offline signed deployment and payments](signed/README.md), signature and nonce rejection, failed multicall rollback and an ERC20 view |
| Comparisons | [Rust oracle](oracle/README.md), [full candidate comparison](oracle/full/README.md) and [measurements](oracle/results.md) |

## Remaining replacement criteria

* The transaction host executes Cairo 1 typed hints. Deprecated Cairo 0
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
