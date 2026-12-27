# In a node that has Blockifier

Starknet nodes such as Perseverance execute transactions with Blockifier, which runs contract calls
on the Rust VM. This page is for replacing only that last step: Blockifier keeps the transaction, the
state and the fee, and a contract call runs here. The names on the left are those of the public crate
[`blockifier`](https://crates.io/crates/blockifier) 0.21.0-rc.1.

If you have no Blockifier, or want to replace more of it, read [executor.md](executor.md) instead.

**No node does this in production.** Every result on this page has to be compared with the Rust VM
before anybody relies on it: [see below](#before-you-trust-it).

## Where it fits

At the outermost call only: `CallEntryPoint::execute` with an empty `tracked_resource_stack`. The
library runs everything below that call itself. A class or an address that it cannot run may appear
in the middle, so the choice between the VMs is made for the whole call: run it here, and if there is
no verdict, throw the answer away and run the same call on the Rust VM. Nothing has to be undone for
that, because the library never writes to your state.

Before the call, do what `execute` does first: look up the class of `storage_address`, and give the
error of an address without one yourself.

## What goes in

| Blockifier | Here, in Rust and in C |
| --- | --- |
| `VersionedConstants` | One constant `Rules` for each protocol version. Its fields are explained in `engine.h`. `STARKNET_0_14_4` is one |
| `os_constants.gas_costs.syscalls`, the *full* price with what the caller has prepaid | `rules.syscalls` and `rules.syscall_prepaid`. A syscall that the version does not have is `Price::Absent`, never 0 |
| `infinite_gas_for_vm_mode()`, `max_recursion_depth`, event limits | `rules.steps_call_gas`, `rules.max_depth`, `rules.max_event_*` |
| `RunnableCompiledClass::V1` | A `Class`, compiled once from the same CASM and kept in a map beside it. All threads share it |
| `min_sierra_version_for_sierra_gas` and the class's Sierra version | `code.metering`: `Metering::Gas` from that version on, otherwise `Steps`. Everything below a call by steps is by steps. The library sees to that |
| `v1_bound_accounts_cairo1`, `v1_bound_accounts_max_tip`, `data_gas_accounts` | `code.shown`. Compare the tip before you set it |
| `CallEntryPoint`: selector, calldata, `storage_address`, `caller_address`, `initial_gas` | `selector`, `args`, `contract`, `caller`, `gas` |
| `vm_run_resources`, the steps that are left | `steps`. If none are left, there is no call to make |
| `ExecutionMode` | `mode` |
| `BlockInfo`, not rounded | `block`. While validating, the library rounds what a contract sees |
| `TransactionInfo` with `only_query` | `tx` with `simulation` |

The questions of a running contract go to your `Host`:

| `StateReader` and others | `Host` |
| --- | --- |
| `get_storage_at` | `storage` |
| `get_class_hash_at` | `class_hash` |
| `get_compiled_class` | `class_code`. `UndeclaredClassHash` is `None`. For a Cairo 0 class answer `Stop::Cannot`, see below |
| `get_storage_at` of the block hash contract | `block_hash` |
| `calculate_contract_address` | `deploy_address`, or `Deploy::address()` |
| The hash of the version 0 invoke inside MetaTxV0 | `meta_tx` |
| `secp256k1` and `secp256r1` arithmetic | `secp`, with the curve library that you already have |

`?` turns a `StateError` into `Stop::Failed`. It comes back whole as the source of `Error::Host`, and
the transaction was not judged.

## What comes out

`Ok(receipt)` is a verdict. A `CallInfo` can be filled from it:

| `CallInfo` | Receipt |
| --- | --- |
| The tree in `inner_calls` | `calls` is a list in order of start. `parent` gives the tree |
| `call`, `tracked_resource` | The record of the call |
| `execution.retdata`, `failed`, `gas_consumed` | `result`, `status`, `gas_used` |
| `execution.events`, `l2_to_l1_messages` | `events` and `messages`, each with the number of its `call`. The place in the list is the `order`. Each phase of a transaction starts at 0 |
| `storage_access_tracker` | `accesses` of that call, failed ones too |
| `resources` | For a call by steps: `own` of it and of all calls below, plus the steps of the Starknet OS for its syscalls (`get_additional_os_syscall_resources`), which the library does not know. For a call by gas: the sum of the calls below that ran by steps |
| `builtin_counters` | `own.builtins` and `own.blakes`, plus the builtins of the OS for its syscalls. Without zeros, and without the segment arena |
| `syscalls_usage` | `own.syscalls`: `count` is `call_count`, `items` is `linear_factor`. Keccak is different: `items`, the rounds, is `call_count`, and `linear_factor` is 0 |

Constants before 0.13.2 have `segment_arena_cells`: multiply the segment arena by 3 there.

After the call, bring the shared state of the transaction up to date:

1. **State.** Make `output.changes()` in order, with `set_storage_at` and `set_class_hash_at`. A failed
   call has none.
2. **Steps.** Subtract `by_steps.steps` from `vm_run_resources`, or `failure.steps` of an ended call.
3. **Gas.** Subtract `gas_used` from `remaining_gas`. For the fee of an ended call, `failure.gas_left`
   is what `sierra_gas_revert_tracker` saw last.
4. **Counters.** Set `n_emitted_events` and `n_sent_messages_to_l1` of this phase to the number of events
   and messages.

The three outcomes are Blockifier's: `Returned` is a `CallInfo`, `Panicked` one with `failed`, and
`Ended` an `EntryPointExecutionError`. Its text goes through a hash into the block.
`worker.revert_text(strip_vm_frames)` writes it, with the constant `strip_vm_frames_in_sierra_gas`.
Ask before the next call of the same worker.

## What must run on the Rust VM

| When | How you notice |
| --- | --- |
| A Cairo 0 class, with the safe interface. `Class` cannot hold one, and `Call` has no `CVM_ABORT_INNER_FAILURE`. To run them here, use `raw` for all of it: `cvm_legacy_compile` with a [loader](../tests/legacy/README.md), the worker, the request, the callbacks and `cvm_worker_fault` | Answer `Stop::Cannot` |
| A class whose hints the host cannot translate | Refuse the call or answer `Stop::Cannot` |
| A class that did not load: a hint that no contract should have, more builtins than there are | `ClassError` when you compile it. Keep that result, so that you do not try again |
| `Error::Unsupported`: a [limit](host.md#how-far-the-limits-reach) of this library, a price that the rules lack, a program that does not return like compiled code | The error. `failure.reason` says why |
| A revert whose text cannot be written | `revert_text` is `None` although the call failed |
| Blocks before 0.13.4, whose constants say `enable_reverts: false` | You know the version. There, a failed inner call ended the transaction. Here a contract can always catch it |
| An invoke of version 0 with the class `FAULTY_CLASS_HASH`, which Blockifier refuses | Check it before the call and in `class_code` |
| Tracing that needs every step | The library has no trace of contract calls |

`Error::Host` and `Error::BadCall` are not in this table. The first is your state, the second a fault in
the code that makes the call. The Rust VM would only hide them.

## Threads

One `Engine` for the program, one `Class` for each class hash in a map that all threads share, one
`Worker` for each thread that executes. All of them can be moved into the thread pool that
Blockifier's concurrent executor has. An optimistic executor records what each call read: do it in
the `Host`, which is asked for exactly those values.

The memory of a worker grows with the largest call that it ran and is kept. `Limits` bounds it. **The
defaults do not reach the largest calls that Starknet allows**: one call can take about 80,000 steps.
When `failure.reason` is `Limit`, run the call once more on a worker with `Limits::large()`, and drop
that worker, or go to the Rust VM. [How far both reach](host.md#how-far-the-limits-reach).

## Before you trust it

1. Run every call on both VMs, and commit what the Rust VM says.
2. Compare the whole `CallInfo`, the state diff and the revert text. A right result with one gas too
   much is a wrong block.
3. Log each difference with the class, the input and the versions, and [tell us](../CONTRIBUTING.md). If it
   could be used against a network, [tell us in private](../SECURITY.md).
4. Count how often there is no verdict, by `failure.reason`. That is work done twice.
5. Only then let the C result count, and still sample some calls on both.

## What is open

- **No real block** has run through `cvm_worker_call`. An earlier host replayed [100 archived mainnet
  blocks](speed.md) with the same VM core and matched the fees and the state roots.
- **The bridge to Blockifier is not written.** This page is its plan. The table of `CallInfo` is tested:
  [tests/starknet](../tests/starknet/README.md) fills every row but `resources` with the OS from receipts, and
  compares it with what `blockifier` says about trees of calls.
- **Not audited.** [What is proven](../formal/README.md) covers parts.
- **A failed Cairo instruction** has no revert text, and needs the second VM.
- **Curve syscalls** go out to the host. The library has no secp256k1 or secp256r1 of its own.
