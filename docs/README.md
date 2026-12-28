# Documentation

**Use it**

| Page | For |
| --- | --- |
| [The Rust crate](../bindings/rust/README.md) | Run a contract call from Rust |
| [host.md](host.md) | The C interface: callbacks, statuses, syscalls, receipts, and what zero means |
| [executor.md](executor.md) | From one call to a whole transaction with a fee, and the text of a revert |
| [node.md](node.md) | A node that has Blockifier: what goes where, and what must run on the Rust VM |
| [blockifier](../blockifier/README.md) | A transaction executor in C on top of this library: what it covers, and what it does not |
| [programs.md](programs.md) | CairoZero programs, traces, Cairo PIEs, proof mode, and the parts of the VM |
| [proof-mode.md](proof-mode.md) | What a prover needs from a run, what this library has of it, and what comes next |

**Trust it**

| Page | For |
| --- | --- |
| [checks.md](checks.md) | Every test and what it shows |
| [What is proven, and what is not](../formal/README.md) | Lean, Quint, VeriFast and CBMC |
| [Fuzzing](../fuzz/README.md) | Random programs, and the comparison with the Rust VM |
| [tests/starknet](../tests/starknet/README.md) | Compared with Starknet's own implementation |
| [speed.md](speed.md) | Every measurement, and how to repeat it |

**Change it**

| Page | For |
| --- | --- |
| [CONTRIBUTING.md](../CONTRIBUTING.md) | How to report a fault or send a change |
| [maintaining.md](maintaining.md) | Where things are, how to add a syscall, a hint, a price or a proof, how to release |
| [research](../research/README.md) | How to make the VM faster, and the judge that decides |
| [hints.md](hints.md) | All about hints |
| [loop.md](loop.md) | The main loop, and what Lean says about it |
| [CHANGELOG.md](../CHANGELOG.md) | What a caller has to change |

## Where this comes from

This code was written in `cairo-vm-lean`, a Lean 4 model of the Cairo VM, in
its pull requests #232 and #240. Numbers such as #232 and commit hashes in the
documents refer to that repository, which is not public. Neither is Perseverance,
the Starknet node whose tuned Rust VM serves as a baseline: its results can be
read here, but not be repeated without access. The stock Rust baseline of
[bench/rust](../bench/rust) is public.

`make check`, `check-bindings`, `check-heap` and `check-results` need only this
repository. The constants and vectors that they compare with come from the Lean
model and are kept in [tests/vectors](../tests/vectors). The proofs in
[formal](../formal/README.md) run from this repository too, except
`check-formal-store`. That target, `check-lean` and `check-rust` need a checkout
of cairo-vm-lean. Set `CAIRO_VM_LEAN` to its path.
