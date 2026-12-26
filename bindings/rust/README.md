# The Cairo VM in C, from Rust

`cairo_vm_c::raw` is [include/engine.h](../../include/engine.h), name for name. [docs/host.md](../../docs/host.md) explains the interface: the
life of a call, callbacks, statuses and receipts. The crate has no dependencies and links `build/libcvm.a` of this checkout.

```sh
make build/libcvm.a
cargo run --manifest-path bindings/rust/Cargo.toml --example echo
```

[examples/echo.rs](examples/echo.rs) compiles a contract and calls it. [tests/raw.rs](tests/raw.rs) adds a storage callback, and lets the C compiler
check the size, every field offset and every constant of the Rust side against the headers. `make check-bindings` runs both.

Everything in `raw` is unsafe to call. Keep to these rules:

- Start every struct from `Default`: zero is the default or "none".
- What a receipt points to belongs to the worker. Copy what you need before its next call.
- No panic may leave a callback. Catch it, return `CVM_HOST_FAIL`, and raise it again after `cvm_worker_call`.
- An engine and its classes may be shared by threads. A worker is for one thread at a time.
