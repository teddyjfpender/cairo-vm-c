# Embedding Blood in a Rust or C host

This optional package compiles Blood 0.0.25 into a native static library.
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

## Trusted block replay

Place one executor on each serial worker. Give it an authenticated
[chain image](../stack/modern/chain.py) prepared from the same parent
as the authoritative runner. The parent belongs to the host. Each call
replays its input from scratch, retaining the output allocation between
calls. This API does not update a database or authenticate a state root.

```rust
#[cfg(feature = "blood")]
fn shadow(
    engine: &mut cairo_vm_blood::Executor,
    image: &[u8],
) -> Result<Vec<Vec<cairo_vm_blood::Receipt>>, cairo_vm_blood::Error> {
    engine.execute(image)
}
```

Use `Executor::default()` for fast execution and
`Executor::new(Mode::Reference)` for the checked interpreter. Each inner
vector holds one block's receipts in transaction order. Compare the hash,
status, charged resources, fee, events, writes, deployments and alias edits
before accepting a result. A paid revert is a receipt. A rejected batch
returns an error with no usable partial result. Keep the authoritative
runner active for unsupported transactions, faults or mismatches.

The [supported profile](../WINDOW.md#operating-envelope) covers bounded
SN_MAIN 0.14.4 Invoke V3 batches. The authentication, admission and
persistence layers of a live node remain outside this package. There is no
automatic switch in Perseverance. The adapter accepts trusted inputs only.

Use `execute_jsonl` to borrow the result without decoding JSON, or
`replay_into` with your own byte slice. `Error::Capacity(n)` gives the
required size and leaves that slice untouched. The executor can grow and
retry once, up to 128 MiB. The binding requests fresh entropy for each run.
After a runtime trap discard all outputs.

From the repository root, with an authenticated external JSON input, run

```sh
make -C blood all check-bindings
python3 -B blood/stack/modern/chain.py --json input.json build/chain.words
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
* `cairo_blood_cpu_v1` takes code and stack lengths in u64 limbs, four
  little-endian limbs per cell. Stack pointers use
  `[segment, offset, 0, UINT64_MAX]` and holes use
  `[0, 0, 0, UINT64_MAX - 1]`. The seven state words are PC segment, PC
  offset, AP, FP, step budget, seed count and zero. On return value 1 the
  last three are completed steps, used cells and the guest fault (0 on
  success). Trace capacity is in bytes. Zero disables tracing, otherwise
  supply at least 24 bytes per requested step.
