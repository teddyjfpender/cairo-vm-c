# Maintaining

## Where things are

| Folder | What |
| --- | --- |
| [include](../include) | `engine.h` is the interface that callers build on. The other headers are parts of the VM |
| [src](../src) | The library. `cpu.c` has the main loop, `hints.c` the hints, `builtin.c` the builtins, `syscall.c`, `call.c` and `state.c` the contract calls, `rules.c` the checks of what a caller gives |
| [bindings/rust](../bindings/rust) | The crate. `raw.rs` mirrors the header. Everything else is built on that |
| [examples](../examples) | Programs to copy from. CI runs all of them |
| [blockifier](../blockifier) | A transaction executor on top of the library, with its own Makefile and workflow. It may use only what `engine.h` calls stable |
| [tests](../tests), [fuzz](../fuzz), [formal](../formal) | [How it is checked](checks.md) |
| [bench](../bench) | [The speed](speed.md) |

The library is ANSI C as in the second edition of Kernighan and Ritchie: prototypes, fixed-size types
built from C89 primitives, strict flags and no warning. It is for 64-bit machines with 8-bit bytes and
a 64-bit `unsigned long`. Python is only for file formats and tests.

Rules that no test can fully check:

- Nothing from outside may reach an `abort`, `exit` or `assert`. Check each length, index and pointer.
- No allocation while a call runs, once its memory has grown. `make check-heap` looks for it.
- If you do not know what Starknet does, answer `CVM_UNSUPPORTED`. Never guess a verdict.
- An engine and its classes are never written to after they are made. Threads rely on it.
- What a caller forgot is refused or named. It never gets a default.

## Before you push

```sh
make -j4 all example && make check && make check-bindings
```

CI does the same with GCC and Clang on Linux and on macOS, in the build with 128-bit integers, and under
sanitizers. It also runs [the proofs](../formal/README.md), [the fuzzer](../fuzz/README.md) and the count of
instructions, and compares with Starknet's own implementation. A red check has a cause: do not run it
again until it passes.

## Add a syscall

1. **The rule.** Read how Starknet does it: the request, the answer, the price, what a contract can
   catch and what ends the transaction. Write it into the table in [host.md](host.md#syscalls).
2. **The header.** Add `CVM_SYS_...` at the end of the enum in [engine.h](../include/engine.h), before
   `CVM_SYS_COUNT`, and raise the minor version. Numbers of callers never change.
3. **The library.** In [syscall.c](../src/syscall.c), add a row to `table` with the layout of the request,
   then a `case` in `act`. The compiler says so if one is missing. If it needs an answer from the host,
   that is a new callback at the end of `CvmCallbacks`, with its check in the same file.
4. **The prices.** Add it to [starknet_0_14_4.h](../examples/starknet_0_14_4.h) and to `syscalls!` and the
   table in [rules.rs](../bindings/rust/src/rules.rs), and the number to
   [raw.rs](../bindings/rust/src/raw.rs). A version without it says `CVM_NO_PRICE`.
5. **The tests.** [tests/syscalls.c](../tests/syscalls.c) for the answer, each failure and the price;
   a line in `play.cairo` of [tests/starknet](../tests/starknet/README.md) for the comparison with Starknet;
   `fuzz/host.c` and `fuzz/tree.c` for odd input.

## Add a hint

[hints.md](hints.md#add-a-hint): one row, one handler, one test.

## Add a protocol version

Copy [starknet_0_14_4.h](../examples/starknet_0_14_4.h) and change the numbers. The library knows no version, so
nothing else changes, unless the version has a new syscall, builtin or rule.
`make update-starknet` asks the `blockifier` crate again after you raise its version in
[reference/Cargo.toml](../tests/starknet/reference/Cargo.toml).

## Add a proof

1. **Say what is claimed** and for which inputs, in one row of [the map](../formal/README.md#the-map). Say
   what is *not* proven in the same row.
2. **Choose the tool.** Lean for a rule that holds at any size, VeriFast for a loop in C at any length,
   CBMC for all inputs up to a bound, Quint for the order of events. [formal](../formal/README.md#read-more)
   lists an example of each.
3. **Give it a target** `check-source-...` or `check-formal-...` in the Makefile, and a row in the matrix
   of [proofs.yml](../.github/workflows/proofs.yml). It should need less than 4 GB.
4. **Break the code once** and see that the proof fails for the right reason. Write the planted mistake
   into [the list](../formal/README.md#can-these-checks-fail).

## Make it faster

`make check-speed` counts instructions, which do not depend on the machine's mood. Time it only with
[the benchmark](../bench/MEASURING.md). A shortcut needs a reason why the skipped check cannot fail, in a
comment, a test or a proof. After a gain, `make check-speed UPDATE=1` stores the new counts.

## Release

1. Write into [CHANGELOG.md](../CHANGELOG.md) what a caller has to change.
2. The version of the interface is `CVM_ABI_VERSION` in `engine.h`, as `major << 16 | minor`. The header
   says what a minor version may add. The version of the crate, which `make install` also uses, is in
   [Cargo.toml](../bindings/rust/Cargo.toml).
3. All checks of the commit are green, and the owner tags it.

The crate is not on crates.io: it compiles the C files of this repository, which are not below its folder.
