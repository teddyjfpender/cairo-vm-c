# Contributing

**Something is wrong?** Open an [issue](https://github.com/teddyjfpender/cairo-vm-c/issues) with the
commit, the compiler, the class or the smallest contract that shows it, the arguments, and what you
expected. The best report is a call that gives another result, gas or text than Starknet's own
implementation. If it could harm a network, follow [SECURITY.md](SECURITY.md) instead.

**A change?** For more than a small repair, open an issue first.

- One pull request does one thing and says why.
- A repair comes with a test that fails without it.
- `make -j4 all example && make check && make check-bindings` passes. You need a C compiler, Make,
  Python 3.11 and Rust. CI runs the long checks.
- C is C89 without a warning. Rust is formatted, with a reason at every `unsafe`.
- Use plain words, in comments, errors and documents.

[docs/maintaining.md](docs/maintaining.md) shows where things are and how to add a syscall, a hint, a price or
a proof. Your contribution is under the [Apache License 2.0](LICENSE).
