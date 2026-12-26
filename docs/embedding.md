# Embedding a bounded Cairo contract call

[ABI 1](../include/engine.h) runs one entry point against a caller-supplied
storage snapshot. It is a shadow execution interface. Continue to use the
authoritative node for class authentication, admission, validation, nested
calls, fee calculation, state commitments and block acceptance. The
[100-block driver](../bench/contracts/window.py) has a separate shared host.
It does not measure a node linked to this ABI.

## Run the examples

From `cairo-vm-c` on LP64, run the following commands.

```sh
make example
make check-bindings
make check-heap
```

[The C example](../examples/echo.c) and [Rust example](../bindings/rust/examples/echo.rs)
return a calldata span. The [Rust binding](../bindings/rust/README.md)
checks layouts and enforces borrowing and destruction order. ABI 1 uses
64-bit unsigned long and size_t, 32-bit int and enums, and native pointers.
Pass four canonical 64-bit felt limbs, least significant first. These
structures are in-process views. Never serialize padding, pointers or the
unused arm of a tagged value.

## Lifetime and execution

1. Check `cvm_abi_version()`. Pass the header version to
   `cvm_engine_create`. Optional `CVM_ENGINE_TABLES` precomputes read-only
   arithmetic tables. Use only public inputs with variable-time arithmetic
   and caches.
2. Compile original CASM words, typed hints in nondecreasing PC order and
   unique (kind, selector) entries with `cvm_class_compile`. The loader
   copies them and appends the return instruction. Supply authentic class
   and hint metadata. Compilation neither verifies a class hash nor proves
   all future PCs, expressions or syscalls usable. No host code is loaded
   from the class.
3. Call `cvm_worker_create` for a specific class, kind, selector, profile
   and fixed limits. Share the immutable engine and class between threads.
   Give each active call exclusive ownership of its worker. Destroy workers
   before their class and classes before the engine. Creation errors clear
   the output handle. Destruction accepts NULL.
4. For each `cvm_execute_call`, supply a **gross** gas budget, per-call step
   cap, caller, contract, calldata, strictly increasing storage keys and
   any required RandomEcPoint pairs in execution order. The VM borrows the
   request arrays during execution. Every call starts with clean mutable
   state. The caller owns any state carried forward.
5. Check the error code first. On a VM error, only the executed prefix
   length is meaningful in the receipt. With `CVM_OK`, check `panicked`
   even if the result span is empty. Panic gives panic words and no effects.
   Success yields ordered provisional writes and events. Check and apply
   them only after the entire surrounding transaction succeeds. Repeated
   writes retain execution order. Nothing commits automatically.
6. Read the result with `cvm_result_word`. Use `cvm_witness_export` for
   segment memory, final registers, outcome and optional pre-step rows.
   The callback runs synchronously, and its status propagates. Do not
   reenter, mutate or destroy the worker from the callback. Copy metadata
   before returning. Receipt data, memory and trace borrows expire at the
   next execute (including invalid requests), reset or destruction. A VM
   failure after execution starts can export a diagnostic prefix.
   Provisional cells may survive a revert in this view. They are neither
   committed effects nor a proof of execution.
7. Use `cvm_worker_reset` at reuse boundaries to clear memoization and
   invalidate the witness. This is not secure erasure.

For n entry builtins reserve at least n + 7 segments, plus one if using the
segment arena, at least n + 6 stack slots, and at least seven cells per
ordinary segment. Allow additional capacity for actual execution, syscall
responses, execution info, hints and arena metadata. Calldata has its own
limit. Nonzero pair-cache capacity must be a power of two. Set dictionary
and circuit limits for classes that need them. `CVM_WORKER_CHECKED`
selects the reference path and `CVM_WORKER_TRACE` reserves up to the step
cap in register rows. Exhaustion is an error. No automatic spill, host
fallback or growth occurs in the tested call loop.

## Gas and host coverage

The entry precharge is 10,000. A gross budget below this fails before
execution. The initial CASM counter is gross minus 10,000. A branch can
refund unused entry cost, even on success. Both valid and panicking exits
must return at most gross. Thus the STRK case with a raw counter of 1
and 3,211 left consumes 6,790 out of 10,001. The route sweep controls the
raw counter with `route_gas_exact`, including zero. This example does not
establish admission under the transaction's resource bounds.

| Profile | GetExecutionInfo | StorageRead | StorageWrite | EmitEvent | Storage policy |
| --- | ---: | ---: | ---: | ---: | --- |
| CVM_PROFILE_LEAF | 1,240 | 14,070 | 49,970 | 0 | Explicit coverage required, domain zero |
| CVM_PROFILE_TEST_222 | 1,000 | 5,000 | 5,000 | 1,000 | Absent keys read zero |

The table gives handler debits in addition to compiled CASM costs. The leaf
profile provides the caller, contract and selector, with empty block and
transaction segments. Its out-of-gas word is `Out of gas`. The 2.22 test
profile supplies the test runner's zero context and seven builtin prices,
returns `Syscall out of gas`, and models unsupported address domains and
an empty library registry (61,000 debit). Unsupported behavior fails
closed. Neither profile runs arbitrary child contracts. ECDSA entry
binding is unsupported. Random point witnesses must come from a trusted
source. Do not silently retry a failed frame with a different profile.

## Reproduce the metered comparison

Use a separate cairo-vm-lean checkout at
`476aef720e958770ad52decc80134d40c7382894` and hairy-cairo at
`be1ee508b777f8d622f45f3b682ad0b803511ff1`. Use the original
`cairo-lang-starknet` 2.22.0 test_data and Scarb 2.22.0. Set the variables
to local absolute paths.

```sh
make check-metered LEAN238="$LEAN238" HC="$HC" CLASSES="$CLASSES" SCARB="$SCARB"
```

The harness checks the linked reader digest before loading it. That reader
checks source manifests. The VM uses original CASM and separately recorded
outcomes. The full run covers 17 classes, 116 entries, the allowance
reference and its mutation. Each C engine matched 279 calls, 18,491 steps
and 257 panics, rejected all one-step-short runs and matched on retry.
Lean's separate External checker verified the same calls and 33 price
reads. This is finite differential evidence. It does not discharge
universal C refinement or contract correctness.
