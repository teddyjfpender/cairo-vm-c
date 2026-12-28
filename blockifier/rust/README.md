# The Rust side

| File | What |
| --- | --- |
| [src](src/lib.rs) | The crate `blockifier-c`: a binding of the C executor with owned results. It needs no Rust Blockifier |
| [starknet.rs](starknet.rs) | A module to include: takes transactions and block data of `starknet_api` |
| [node.rs](node.rs) | A module to include: takes a `StateReader` and a `BlockContext` of Blockifier, and returns the candidate with a `BlockExecutionSummary` |
| [capture.rs](capture.rs) | A module to include: stores what a block read, for a later proof |
| [examples/window.rs](examples/window.rs) | The program behind [the replay of real blocks](../oracle/window.md) |

The three modules are compiled and tested by `make compare`, against the published crates.
How a node wires them into its own block production is not in this repository.
node.rs needs the crate `sha2` as well. It takes the SHA-256 of the constants of the
linked Blockifier and refuses those that are not of [the pinned files](../fee.md#starknet-0145).

`Block.version` is a `Version`, and `Version::new` gives one only for versions with
rules. Its error says which version has none. In starknet.rs that is
`Error::UnsupportedVersion`.

`Parent::large`, and `Registry::allow_large` in node.rs, set how much address space a
second worker may take for a transaction that needs more than the
[usual limits](../README.md#what-cairo-vm-c-does-and-what-is-here). Without it such a
block ends with `Failure::Limit`, which is no verdict.

## Another checkout of the VM

By default Cargo uses the VM and the Rust binding in this tree. To compare another
checkout, use its headers, its text formatter and its Rust binding together. From the
root of this repository:

```sh
vm=$(cd ../cairo-vm-c && pwd)
CAIRO_VM_C="$vm" cargo test --locked --manifest-path blockifier/rust/Cargo.toml \
  --config "paths=[\"$vm/bindings/rust\"]"
CAIRO_VM_C="$vm" python3 -B blockifier/oracle/build.py --public
```

The build refuses every interface but version 3, in the header and in the binding.

## Cairo 0 classes

Supply the complete decoded Cairo 0 program, including its attributes. They say
where the class has error messages of its own. If a failure or its caller stands
at such a place, the VM cannot know the words, and the text of the revert is absent.
Use the result of another executor for such a receipt.

## Native receipt comparison

[Output::check_native](node.rs) checks the ordered C receipts against the
producer's native transaction information before either capture path can
stage them. It reports the first mismatching transaction index. It checks
hashes, fees, gas, DA, revert reasons and charged computation. It also
compares the fee inputs before transfer, including calldata, signature
and code lengths, proof presence, event sizes, message counters,
allocations and state update counts. It then walks the surviving call
trees in phase order. Each call binds to its parent,
callee, caller, selector, entry point type, metering mode, consumed gas,
status and returned words. Ordered events and messages bind to the call
that emitted them, even when two calls share a storage address.

Blockifier's record leaves out the calls of a reverted execution. Their C calls remain local
diagnostics. The comparison still checks the revert, fee transfer, charged
reverted computation and all surviving effects. The native producer
remains authoritative for extra per-call data such as its storage tracker.
This check belongs to capture staging and is excluded from candidate timing.
