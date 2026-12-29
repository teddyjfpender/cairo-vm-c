# Embedding Blood in a Rust or C host

Version `0.2.0-alpha.2` compiles Blood 0.0.25 into a native static library.
The exported names and runtime prefix are separate from the C engine.
Use a native 64-bit build with the compiler on PATH or set `BLOOD` to
its absolute path. Cargo builds the library only when the dependency is
enabled. An example host manifest follows.

```toml
[features]
blood = ["dep:cairo-vm-blood"]

[dependencies]
cairo-vm-blood = { path = "../cairo-vm-c/blood/rust", optional = true }
```

## Execute a batch

The Rust API accepts the [portable projection](../stack/modern/chain.py)
of authenticated SN_MAIN 0.14.4 data. Prepare the class registry once.
The host supplies an initial parent and consecutive blocks for each call.
It owns authentication, admission, time and memory limits, commitment
verification and persistence.

```rust
use cairo_vm_blood::{batch::Registry, ExecutedBlock, Executor};
use serde_json::Value;

fn execute(
    engine: &mut Executor,
    classes: &Registry,
    parent: &Value,
    blocks: &[Value],
) -> Result<Vec<ExecutedBlock>, cairo_vm_blood::Error> {
    engine.execute_blocks(classes, parent, blocks)
}
```

Build `classes` with `Registry::prepare(&document["classes"])?` and
`engine` with `Executor::with_workers(4)?`. For a single authenticated
portable document, `engine.execute_document(&bytes)?` combines parsing,
encoding, execution and state diff assembly. Use `batch::parse(&bytes)?`
when preparing a reusable registry. Both paths reject duplicate fields,
floating point numbers and trailing documents before execution. The
Rust encoder reuses the class prefix. Blood decodes the registry once
per batch and carries state across its blocks. Neither path launches a
subprocess. Use prevalidated JSON values with unique object keys.
A `serde_json::Value` cannot detect duplicates a parser has already
discarded.

`Executor::default()` runs serially. Fast mode accepts one through eight
workers. `Executor::new(Mode::Reference)` runs the serial interpreter.
Keep one mutable executor per concurrent caller. Each `ExecutedBlock`
contains its height, ordered receipts (including paid reverts) and a
`StateDiff`. The latter includes the final nonce per sender, new deployments,
and net storage changes keyed by (contract, slot). Delayed block hashes
and alias writes are included. Repeated writes collapse to the final value
and a slot restored to its opening value disappears from the diff.
Use `engine.execute(&image)` for ordered receipt vectors alone.

The [blocks example](examples/blocks.rs) emits one set of changes per
height. Run `make -C blood check-host ORACLE=/absolute/path/to/oracle`
from the combined repository to check the two encoders, compare the
in-process receipts with the CLI at four worker counts, exercise two
concurrent host callers and compare every
change with the pinned archive. Run `verify-mainnet` for the independent
state commitment check.

Outbound messages include sender, recipient and payload. The final receipt carries the
block's alias edits. Commit only after checking the complete result.

An unsupported transaction, invalid opening or runtime fault returns an
error for the entire batch. Blood does not delegate execution to another
engine. The [supported profile](../WINDOW.md#operating-envelope) is
incomplete. This package does not yet provide a general mainnet
Blockifier or install a backend selector in Perseverance.

Use `execute_jsonl` to borrow the result without decoding JSON, or
`replay_into` with your own byte slice. `Error::Capacity(n)` gives the
required size and leaves that slice untouched. The executor can grow and
retry once, up to 128 MiB. The binding requests fresh entropy for each run.
After a runtime trap discard all outputs.

From the repository root, with an authenticated external JSON input, run

```sh
make -C blood all check-bindings
cargo run --release --locked --manifest-path blood/rust/Cargo.toml \
    --example encode -- input.json >build/chain.words
build/blood-vm chain build/chain.words fast >build/expected.jsonl
cargo run --release --locked --manifest-path blood/rust/Cargo.toml \
    --example replay -- build/chain.words build/expected.jsonl
```

Omitting the expected output writes the new JSONL to stdout. The example
with expected output also checks a short buffer and both execution modes.

## Strict v4 CPU

The [CPU API](src/cpu.rs) takes a program, caller-owned stack, register
frame, step budget and optional trace buffer. It supports program and
execution segments. It has no hints, builtins or state backend.

```rust
use cairo_vm_blood::{cpu::{number, Call, Registers, EMPTY}, Mode};

let call = Call {
    mode: Mode::Fast,
    start: Registers { pc: (0, 0), ap: 2, fp: 2 },
    steps: 1,
    seed_len: 2,
};
let mut stack = [number(2), number(3), EMPTY];
let mut trace = [0; 24];
let out = call.run(&[number(0x48307ffe7fff8000)], &mut stack, Some(&mut trace))?;
assert_eq!(out.fault, None);
assert_eq!(stack[2], number(5));
```

A successful host call can contain a guest fault. Inspect `out.fault` and
use only `stack[..out.used]` and the first `24 * out.done` trace bytes.
A host validation error leaves the buffers untouched. The program length,
stack capacity and step budget are each bounded at 16 million.

## C entry points

Run `make -C blood lib` for `build/libcairo_blood.a` and
`build/cairo_blood.h`. Follow the generated header's borrowing contract.
Call `cairo_blood_rt_thread_enter()` and require zero. After a call, inspect
`cairo_blood_rt_last_trap_code()` on that thread, then call
`cairo_blood_rt_thread_leave()`. A trap or zero result invalidates all
outputs. Negative results denote minus the [Blood fault number](../decode.blood).

* `cairo_blood_chain_v1` takes UTF-8 image bytes, 32 fresh random bytes per
  block, mode (0 reference, 1 fast) and an exclusive output byte slice. It
  returns the required JSONL byte count, writing only if the slice fits.
* `cairo_blood_chain_v2` adds a u32 worker count immediately after mode.
  Use one for reference execution. Version 1 remains serial.
* `cairo_blood_cpu_v1` takes code and stack lengths in u64 limbs, four
  little-endian limbs per cell. Stack pointers use
  `[segment, offset, 0, UINT64_MAX]` and holes use
  `[0, 0, 0, UINT64_MAX - 1]`. The seven state words are PC segment, PC
  offset, AP, FP, step budget, seed count and zero. On return value 1 the
  last three are completed steps, used cells and the guest fault (0 on
  success). Trace capacity is in bytes. Zero disables tracing, otherwise
  supply at least 24 bytes per requested step.
