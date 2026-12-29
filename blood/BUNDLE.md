# Cairo VM and Blockifier in Blood

This local alpha source archive contains an independent Blood VM, a bounded
Starknet executor and an optional Rust host library. The crate manifest
gives the version. `SOURCE` identifies the exact combined repository commit.

Use the strict v4 base CPU with trusted programs. For modern block execution
the supported profile is consecutive, nonempty SN_MAIN 0.14.4 blocks with
Invoke V3 transactions. Supply authenticated classes, parent openings,
history and headers. Unsupported execution can reject a whole batch. The
host owns admission, isolation, memory limits, commitment checks and
persistence. Full protocol coverage and production qualification remain open.

## Build

Use Blood 0.0.25 and a native 64-bit target. Only the Rust adapter needs
Cargo and its locked dependencies. Run these commands from the extracted
directory.

```sh
mkdir -p build
(cd blood && blood check && blood lint && blood test --timeout 90)
(cd blood && blood build --release --opt 3 -o ../build/blood-vm)
(cd blood && blood build --release --opt 3 --emit staticlib --rt-prefix cairo_blood_rt \
    --emit-header ../build/cairo_blood.h -o ../build/libcairo_blood.a)
cargo test --locked --release --manifest-path blood/rust/Cargo.toml
```

See the [host guide](blood/rust/README.md) for the in-process CPU,
transaction execution and state diff APIs. Its Make targets and archive
verification commands refer to the combined development repository.
No external state data or execution peer is included. The synthetic
[JSON example](blood/rust/tests/fixtures/batch.json) illustrates the wire
format only. It contains placeholder classes and signatures.

For an authenticated portable batch, run the host adapter directly.

```sh
cargo run --locked --release --manifest-path blood/rust/Cargo.toml \
    --example blocks -- input.json 4
```

The output is one JSON array per block containing its height and net
changes. For ordered receipts and changes together use
`Executor::execute_document`. Never persist a partial response.
