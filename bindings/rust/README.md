# Rust embedding for Cairo VM C

This crate wraps [ABI 1](../../include/engine.h). It links the local
`build/libcvm.a` and has no third-party Rust dependencies. Build the
archive from the same checkout with a native LP64 compiler. From
`cairo-vm-c/`, run

```sh
make build/libcvm.a
cargo test --offline --manifest-path bindings/rust/Cargo.toml
cargo run --offline --manifest-path bindings/rust/Cargo.toml --example echo
```

The [example](examples/echo.rs) returns the calldata. The
[integration tests](tests/embedding.rs) show a typed syscall hint, a
storage write followed by a read and event, a panic and a retry after
step exhaustion. The layout test uses `cc` or the executable in `CC`
to compare Rust layouts with the C headers.

## Ownership and results

- The engine and class are immutable. They can be shared by reference
  among scoped threads. Create an independent worker in each thread.
  Dropping a handle frees its C resources. Rust enforces the ownership order.
- Pass the original CASM words and sorted typed hints to `Engine::compile`.
  Both are copied. Input felts are four low-to-high 64-bit limbs.
  `Limits` fields are element counts. Set `cache_pairs` only for public
  data, and call `reset` at a block boundary to invalidate cached results.
- `Worker::execute` takes a gross gas amount and borrows request slices for
  the call. The C engine enforces the selected profile and resource limits.
  `Err` carries a C status code and completed prefix length. On `Ok`, check
  `Outcome` before consuming the result. A panic has a payload and no
  journal. Successful writes and events still require a host commit decision.
- Receipts, trace rows and memory views borrow the worker. Copy any data
  needed after its next mutation. `receipt.witness()` gives access while
  reading a receipt. `worker.witness()` can also inspect a failed execution
  prefix. Some input failures occur before any witness exists. Memory can
  include provisional cells from a failed call.

The wrapper assumes the linked C implementation obeys its ABI. The Rust
types guard handle lifetimes and slice lengths. They do not verify contract
logic, native code or transaction admission. Execution profiles and syscall
coverage are described in the [embedding guide](../../docs/embedding.md).
