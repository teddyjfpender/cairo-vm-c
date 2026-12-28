<p align="center">
  <img src="docs/images/cobra.png" alt="A red cobra curved into the letter C around a sun" width="280">
</p>

<h1 align="center">cairo-vm-c</h1>

A Cairo virtual machine in plain C that runs Starknet contract calls: syscalls, nested calls, gas, events
and errors as on Starknet. You embed it in a C or Rust program and answer its questions about your state.

**Experimental and not audited.** Keep the Rust VM as the judge.

The optional [Blood VM and Blockifier](blood/README.md) can run beside
the existing engines in a [Rust host](blood/rust/README.md). See the
[comparison with C and Perseverance](blood/SCALING.md) for supported
workloads, memory use and remaining performance gaps.

![Times as fast as the Rust VM, for five contract calls](docs/images/speed.svg)

One contract on a shared GitHub machine, and hashes are slower in the portable build:
[all numbers](docs/speed.md), or repeat them with `make bench`.

## Quick start

You need 64-bit Linux or macOS, Git, a C compiler, and Make or Rust 1.82 or later.

```sh
git clone https://github.com/teddyjfpender/cairo-vm-c
```

### Rust

```sh
cargo new hello
cd hello
cargo add cairo-vm-c --git https://github.com/teddyjfpender/cairo-vm-c
```

Put this into `src/main.rs`. The contract is [this Cairo file](tests/starknet/src/hello.cairo), compiled.

```rust
use cairo_vm_c::*;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let engine = Engine::new()?; // one per program
    let casm = std::fs::read("../cairo-vm-c/examples/hello.casm.json")?;
    let class = Class::from_casm(&engine, casm)?; // one per contract class
    let code = Code { class, metering: Metering::Gas, shown: Shown::AS_IT_IS };
    let call = Call {
        rules: &STARKNET_0_14_4, code: &code, class_hash: Felt::ZERO,
        mode: Mode::Execute, kind: Kind::External,
        contract: Felt::from(0x100), caller: Felt::ZERO,
        selector: Felt::selector("add"), args: &[Felt::from(40), Felt::from(2)],
        gas: 100_000, steps: None, block: None, tx: None, seed: None, count_holes: false,
    };
    let receipt = Worker::new(&engine)?.call(&mut (), &call)?; // one worker per thread
    println!("{receipt}");
    Ok(())
}
```

`cargo run` prints `returned [0x2a]`, the gas, the steps and the builtins. Here `()` is a host without
answers. [token.rs](bindings/rust/examples/token.rs) has one with storage and transfers a token. Go on with
[the guide to the crate](bindings/rust/README.md).

### C

In the folder where you cloned it:

```sh
make -C cairo-vm-c -j4 install PREFIX="$HOME/.local"
export PKG_CONFIG_PATH="$HOME/.local/lib/pkgconfig"
```

Put this into `hello.c`. The contract returns its arguments.

```c
#include <engine.h>
#include <starknet_0_14_4.h>
#include <stdio.h>

int main(void)
{
    static const Felt code[] = {
        {{0x480a7ffa7fff8000}}, {{0x480a7ffb7fff8000}}, {{0x480680017fff8000}}, {{0}},
        {{0x480a7ffc7fff8000}}, {{0x480a7ffd7fff8000}}, {{0x208b7fff7fff7ffe}}};
    CvmEntry entry = {.kind = CVM_EXTERNAL, .selector = {{1}}};
    Felt arg = {{42}};
    CvmRequest call = {.rules = &starknet_0_14_4, .code.metering = CVM_BY_GAS, .mode = CVM_EXECUTE,
        .kind = CVM_EXTERNAL, .contract = {{1}}, .selector = {{1}}, .args = &arg, .count = 1, .gas = 20000};
    CvmEngine *engine;                                                 /* one per program */
    CvmClass *class;                                                   /* one per contract class */
    CvmWorker *worker;                                                 /* one per thread */
    CvmReceipt receipt;
    if (cvm_engine_create(CVM_ABI_VERSION, 0, &engine) ||
        cvm_class_compile(engine, code, 7, NULL, 0, &entry, 1, &class, NULL) ||
        cvm_worker_create(engine, NULL, &worker)) return 1;
    call.code.image = class;
    if (cvm_worker_call(worker, &call, &receipt) != CVM_RETURNED) return 1;
    printf("returned %lu, used %lu gas\n", receipt.result[0].limb[0], receipt.gas_used);
    return 0;
}
```

```sh
cc hello.c $(pkg-config --cflags --libs cairo-vm-c) -o hello-c
./hello-c
```

For your own contract, let Scarb write its class (`casm = true`) and turn that into a file for C:

```sh
make -C cairo-vm-c -j4
python3 cairo-vm-c/tools/casm_text.py cairo-vm-c/examples/account.casm.json > account.class
```

[read_class.c](examples/read_class.c) loads it. [transaction.c](examples/transaction.c) does that, validates, executes and pays a fee. Go on with
[the C interface](docs/host.md).

## What works

| Yes | Not yet |
| --- | --- |
| Contracts of every Cairo 1 compiler, with all their hints, and [Cairo 0 contracts](tests/legacy/README.md) with known hints | Cairo 0 contracts with other hints: they do not load |
| All 25 syscalls, nested calls, undo of failed calls | secp256k1 and secp256r1: your host does the arithmetic |
| Gas, steps, builtins, events, messages, accesses | Fees, state and signatures of blocks: [your part](docs/executor.md) |
| Protocol prices and limits including 0.14.4 | Automatic selection of historical schedules |
| Calls of up to 80,000 steps, and with [larger limits](docs/host.md#how-far-the-limits-reach) all gas | Arrays of more than 65,536 felts |
| Starknet's text of a revert | The text of some failed Cairo instructions |
| Linux and macOS, GCC and Clang, C++ hosts | Windows, 32 bits, a package on crates.io |

**[blockifier/](blockifier/README.md)** is a transaction executor in C on top of this library, for Starknet 0.14.4 and a release
candidate of 0.14.5, chosen by the version of the block:
account validation, execution, fees, the limits of a block, and the changes and reads of its state, also on several
threads. It is compared with the public Rust Blockifier on signed transactions and random trees of calls, and it
repeated 200 mainnet blocks, with an earlier revision 346. **It is not a replacement for a node's Blockifier yet**: no node runs it, most of the
chain's history was not tried, and some answers still need another executor. [What is missing](blockifier/README.md#scope-of-replacement).

When the library cannot be sure what Starknet does, it says so and gives no verdict. Run that call on
another VM. [docs/node.md](docs/node.md) explains this for a node with Blockifier.

## How it is checked

- **Tests** compare trees of calls with [Starknet's own implementation](tests/starknet/README.md): the whole
  receipt, the changes and the error texts. The contracts were written for these tests. [All checks](docs/checks.md).
- **[Fuzzing](fuzz/README.md)** compares random programs with the Rust VM after every step.
- **[Proofs](formal/README.md)** cover the undo of failed calls, gas charges, prices and some fast paths. They do
  **not** cover the whole VM.

## EC and hash performance

[Paired measurements](bench/crypto/round3/README.md) cover public EC operations, SHA
worker calls and BLAKE2s programs. [digest.h](include/digest.h) also exposes
unkeyed BLAKE3-256, SHA3-256, SHAKE128 and SHAKE256 to C callers.
SHA3 and SHAKE can process independent equal-length messages in batches.
These byte APIs add no Cairo instructions or syscalls.

## More

[Documentation](docs/README.md) · [Changes](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) ·
[Make it faster](research/README.md) · [Cairo VM, signed Blockifier and benchmarks in Blood](blood/README.md) ·
[Report a security problem](SECURITY.md) · [Apache License 2.0](LICENSE)
