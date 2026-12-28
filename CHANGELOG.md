# Changelog

What a caller sees. A program has to be compiled again for each version of the library.

## Unreleased: interface 3, crate 0.2.0

What changed since interface 2, which was never released. Compile again, and look at the first three points:

- **`CVM_ENDED` has the access log.** `accesses` and `access_count` are set after it, all `undone` and none `apply`:
  the Starknet OS needs the old value of each slot that was touched. In Rust it is `Failure::accesses`.
- **A step budget that a child used up** ends the transaction in its gas-metered caller too.
- **Version 0 with three bounds** and nothing else is accepted: Starknet's default view.
- **Cairo 0 classes** run, with `cvm_legacy_compile`. The host's loader names each hint, and an unknown one is
  refused. Their syscalls have counters of their own behind `CVM_SYS_COUNT`. The loader also gives the
  places of error messages, and `CvmCall.message` says that a text needs one.
- **`CVM_ABORT_INNER_FAILURE`** for blocks before Starknet 0.13.4, where nobody could catch a panic.
- **`cvm_worker_fault`** has the operands of a failed instruction or syscall. `examples/revert_text.c` writes more
  texts with it, and shortens long ones like Starknet.
- **Hashes for callers:** `cvm_engine_pedersen`, `cvm_poseidon` and `cvm_keccak_f`.
- **A write behind an array that the class was given** no longer stops the call. The class goes on, as in Starknet: the
  program, and the arrays of Cairo 0, are refused when it is done, with the steps of the whole run. Those of Cairo 1 may
  grow. [docs/host.md](docs/host.md#how-far-the-limits-reach) has the rule. It was `CVM_WHY_LIMIT` without a name before.
- **A trace costs less.** `cvm_run` and `cvm_run_hinted` run steps in groups also while they record registers.
  Every step still has its row. Only the first `*done` rows have a meaning: the next one may be overwritten.
- With `-DCVM_USE_MMAP` on Linux, big reservations of a worker come from `mmap`.

## Interface 2

The first interface that is meant to be built on. [engine.h](include/engine.h) says what stays.

- **One call runs everything.** `cvm_worker_call` runs an entry point and all contracts that it calls. It
  decodes all 25 syscalls, charges gas, counts steps, and undoes failed calls. Your program answers
  questions about its state through callbacks. This replaces interface 1, where the caller ran each
  frame itself.
- **Complete receipts:** result, gas, resources of each call, everything read and written, events,
  messages, and where and why a call failed. `examples/revert_text.c` writes Starknet's error text.
- **Limits have names.** A call that needs more than its worker has says which of the `CvmLimits` it was.
  `cvm_large_limits` are for calls that use all the gas of a transaction.
- **Your prices.** The library knows no protocol version. A table for 0.14.4 is in `examples`.
- **Nothing gets a silent default.** A price, block, transaction or field that you forgot is refused or
  named ([#7](https://github.com/teddyjfpender/cairo-vm-c/issues/7),
  [#8](https://github.com/teddyjfpender/cairo-vm-c/issues/8)).
- **Every hint of a deployed class runs.** Others are refused when the class loads
  ([#9](https://github.com/teddyjfpender/cairo-vm-c/issues/9)).
- **A safe Rust crate**, with a `Host` trait, classes that threads share, owned receipts and errors
  that say what to do. It compiles the C files itself. `cairo_vm_c::raw` is still the C interface.
- **`make install`** with a file for pkg-config.
- **Faster hashes and curves:** Pedersen, EC_OP, ECDSA, BLAKE2s, Keccak and SHA-2 do less work, and a worker
  gets ready for the next call faster. With `-DCVM_USE_SIMD` and AVX2, BLAKE2s instructions run several at a time.
- **Hashes of bytes** for the program around the VM: BLAKE3, SHA3-256 and SHAKE in [digest.h](include/digest.h).
- **Proof runs without padding** for STWO, `cvm_proof_unpadded` and `cvm_proof_public` in
  [proof.h](include/proof.h): all builtins of its two layouts, BLAKE2s and QM31, and outputs that
  nobody read are filled. For CairoZero programs without hints. `cvm_proof_run` is unchanged.
- Works on Linux and macOS, with GCC and Clang.
- Fuzzing, proofs and a benchmark that anybody can repeat run in CI.
