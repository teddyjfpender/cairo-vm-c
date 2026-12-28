# Hints

A compiled Cairo class has *hints*: small jobs, such as a division or a dictionary lookup, that the VM does before an instruction. The
instructions then check the answer. This library runs every hint that the compilers from Cairo 1.0.0-alpha.6 on put into a deployed class. It
refuses all others when the class is loaded, with name, position and reason, so no call meets one.

[include/hint.def](../include/hint.def) is the only list. It has one row for each hint of every published compiler, also for the refused ones.

## Refused hints

`cvm_class_compile` fills a `CvmClassError`. For a hint it has the name in Cairo, the index in the list, the `pc` and a sentence that says what
to do. The Python loader ([tools/casm.py](../tools/casm.py)) and the Rust reader ([casm.rs](../bindings/rust/src/casm.rs)) take the same names
and reasons from the library.

| Reason | Hints |
| --- | --- |
| Only a test runner has it | `Cheatcode`, `SetBlockNumber`, `PopLog` and the like |
| Only a program that is no contract has it | `AddRelocationRule`, `Blake2sCompress` and the like |
| Before 1.0.0-alpha.6. The Rust VM has no hint of these forms either | `EnterDictSquashScope`, `DictFeltToRead` and the like |
| This library does not know it | A newer compiler: update the library, or add the hint |
| An operand that no compiler writes, such as a number where a pointer belongs | Any |

## Add a hint

The nightly job `compilers` turns red when a new Cairo release has a hint without a row here.

1. **One row** in [include/hint.def](../include/hint.def): the next number, a kind, the name in Cairo, and the inputs and outputs in the order in
   which the handler wants them. Choose FELT, CELL or POINTER for each input. The library then checks that type for you, before the
   handler runs. If no contract can have the hint, use `CVM_REFUSE` with the reason instead, add the name to `REFUSED` in
   [tests/kinds.py](../tests/kinds.py), and you are done.
2. **One handler**: a `case` in `cvm_hint_run` in [src/hints.c](../src/hints.c). Without it the file does not compile, because the `switch` has
   no `default`. The inputs are in `x` (any value) and `in` (felts). Put the results in `out`: the end of the function writes all or none.
3. **One test** in [tests/kinds.py](../tests/kinds.py): a line in `HINTS`, written from the definition in Cairo, and a `check` with the results
   computed in Python. Wrong types and missing or taken cells are derived from that line, on every loop. A kind without a check is an error.

4. **Its limits from the Rust VM**: `make check` now says that [rules.txt](../tests/edges/rules.txt) has no row for the hint. Add one, then
   `make record-edges`, which needs Cargo, asks the Rust VM about the operands that follow from the row in `hint.def`. A hint that keeps
   something from one call to the next needs questions of its own in [cases.py](../tests/edges/cases.py). For Cairo 0 all this is the
   same with a row in `OLD`. If a limit in your handler is one too low or too high, this finds it.

Then run `make check`. Two comparisons with the Rust VM remind you of the rest:

- `python3 fuzz/run.py --kinds` prints how often each hint ran on both VMs and fails at zero. Teach `fuzz/program.c` to use the new hint and
  `fuzz/peer/src/lib.rs` to pass it on.
- `python3 tests/compilers.py hints` compares names and arguments with the source of 19 compiler versions. Add the version that brought
  the hint, with its SHA-256.

A new *form of an operand*, beside `Deref`, `BinOp` and the others, is not a row. `tests/compilers.py` names it, too. Teach it to `CvmExpr`,
to both loaders and to `fuzz/peer/src/lib.rs`, and add an example to [tests/casm.json](../tests/casm.json). Both loaders, all loops and the Rust
VM are compared with that file.

Numbers are compiled into callers. Never change or reuse one.
