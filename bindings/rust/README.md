# The Cairo VM in C, from Rust

Run a Starknet contract call from Rust. The crate compiles the C files itself: you need a C compiler,
no Make and nothing installed. It has one optional dependency, `serde_json`, to read compiled classes.

```sh
cargo add cairo-vm-c --git https://github.com/teddyjfpender/cairo-vm-c
```

## A call

This contract adds two numbers and asks for nothing, so its host is `()`:

```rust
use cairo_vm_c::*;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    // Tables that everything shares. One per program.
    let engine = Engine::new()?;
    // Compile a class once and keep it. The file comes from Scarb, with `casm = true`.
    let casm = std::fs::read("../../examples/hello.casm.json")?;
    let code = Code {
        class: Class::from_casm(&engine, casm)?,
        metering: Metering::Gas, // for Sierra 1.7 and later
        shown: Shown::AS_IT_IS,
    };
    // The memory for a call. One per thread, for any number of calls.
    let mut worker = Worker::new(&engine)?;

    let call = Call {
        rules: &STARKNET_0_14_4, // prices and limits
        code: &code,
        class_hash: Felt::ZERO,
        mode: Mode::Execute,
        kind: Kind::External,
        contract: Felt::from(0x100),
        selector: Felt::selector("add"),
        caller: Felt::ZERO,
        args: &[Felt::from(40), Felt::from(2)],
        gas: 100_000,
        steps: None, // for classes metered by steps
        block: None, // for contracts that ask about it
        tx: None,
        seed: None,
        count_holes: false,
    };
    let receipt = worker.call(&mut (), &call)?;
    assert_eq!(receipt.returned()?.result, [Felt::from(42)]);
    println!("{receipt}");
    Ok(())
}
```

## A host

Most contracts ask for storage, and some for other contracts, blocks or curve points. Answer what your
contracts need. The other methods refuse by themselves:

```rust
use cairo_vm_c::*;
use std::collections::HashMap;

struct Memory(HashMap<(Felt, Felt), Felt>);

impl Host for Memory {
    fn storage(&mut self, contract: Felt, key: Felt) -> Result<Felt, Stop> {
        Ok(self.0.get(&(contract, key)).copied().unwrap_or(Felt::ZERO))
    }
}
```

Use `?` for the errors of your database. They come back whole, as the source of `Error::Host`.
[token.rs](https://github.com/teddyjfpender/cairo-vm-c/blob/main/bindings/rust/examples/token.rs) transfers a token
on such a host and makes the changes. Run it in a clone with `cargo run --example token`.

## What comes back

| Value | Meaning | What you do |
| --- | --- | --- |
| `Ok`, `Outcome::Returned` | Success | Make `output.changes()` in your state |
| `Ok`, `Outcome::Panicked` | The contract failed | Change nothing, charge `gas_used` |
| `Ok`, `Outcome::Ended` | A protocol rule ended the transaction | The same, and charge `failure.steps` |
| `Error::Unsupported` | **No verdict** | Give what `failure.field` names, [raise a limit](#large-calls), or ask another VM |
| `Error::Host` | Your host failed. The source is your own error | Repair it, or try again |
| `Error::BadCall` | A field of the call or the rules is wrong | Repair the code that makes it |

Never charge anybody after an `Err`. Your state is never written to, so nothing has to be undone.
`receipt.returned()?` is the short way if only success is of use.

Nothing gets a silent default. A `Call` and the `Rules` have no `Default`, so the compiler finds a field
that you forgot. What you leave out on purpose is `None`, and a method that your host does not have
refuses. If a contract needs one of them, the error names it.

## Threads

`Engine` and `Class` are handles, like an `Arc`. Clone them, share them, keep classes in one map for all
threads. A class keeps its engine alive, so the order of dropping does not matter. A `Worker` can
move to another thread, but only one thread at a time can use it.

A panic in your host does not cross the C code. It is caught, the call stops, and `Worker::call` raises
it again. The worker can be used after that.

## Large calls

A worker has room for calls of usual size: about 80,000 steps in one contract. Starknet allows more. Such
a call ends with `Reason::Limit`, and `failure.field` says which of the `Limits` it was. Run it once more
on a worker with `Worker::with_limits(&engine, &Limits::large())`, and drop that worker: it can take
gigabytes. [How far both reach](https://github.com/teddyjfpender/cairo-vm-c/blob/main/docs/host.md#how-far-the-limits-reach).

## Good to know

- `Engine::new` takes some milliseconds, for tables that make curve arithmetic fast.
- The C code is always optimised, also in your dev profile, and uses 128-bit integers. To let it use all
  of your CPU, set `CFLAGS="-march=native"`, or `CFLAGS="-mcpu=native"` on ARM. `RUSTFLAGS` does not
  reach C code.
- `default-features = false` leaves out `serde_json` and `Class::from_casm`. `Class::new` takes the parts.
- The C code is in the program once, so two versions of this crate cannot be in one program.
- Rust 1.82 or later, on 64-bit Linux and macOS.

[The C interface](https://github.com/teddyjfpender/cairo-vm-c/blob/main/docs/host.md) has the same names and
explains each syscall, status and number of a receipt.
[A whole transaction](https://github.com/teddyjfpender/cairo-vm-c/blob/main/docs/executor.md) shows the calls that one
consists of. [In a node](https://github.com/teddyjfpender/cairo-vm-c/blob/main/docs/node.md) maps Blockifier to this
crate.

## The raw interface

`cairo_vm_c::raw` is
[include/engine.h](https://github.com/teddyjfpender/cairo-vm-c/blob/main/include/engine.h), name for name, for what
the safe interface does not have, such as the memory of a finished call. A test lets the C compiler
compare every size, offset and number. All of it is unsafe to call: what a receipt points to
belongs to the worker until its next call, and no panic may leave a callback.
