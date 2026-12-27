# Fuzzing

A validator runs contracts from strangers in this VM. These programs look
for an input that makes it read or write outside its memory, overflow, leak,
hang, or give another answer than the stock Rust VM.

```sh
python3 fuzz/run.py                      # all targets, one minute each
python3 fuzz/run.py --seconds 600 diff   # one target for longer
python3 fuzz/run.py --input HEX diff     # one input again
python3 fuzz/run.py --kinds              # how often diff ran each kind of hint
```

You need Clang with libFuzzer (`apt install clang` on Ubuntu) and Rust for
`diff`. Apple's Clang has no libFuzzer. There the same command runs random
inputs without coverage or AddressSanitizer.

| Target     | Input                                           | What must hold for every input |
|------------|-------------------------------------------------|--------------------------------|
| `load`     | any words, hints, entries, limits, saved memory | It is refused with an error or it runs, alike in the checked and the fast loop. |
| `class`    | a generated class with hints, builtins, syscalls | The checked and the fast worker give one receipt, and a used worker equals a new one. |
| `legacy`   | a generated Cairo 0 class with old hints, builtins and syscalls | All four kinds of workers give one receipt and one memory, also when the steps run out, and a used worker equals a new one. |
| `host`     | rules, block, transaction and a small contract, with values missing, zero or extreme | A forgotten value is refused or named, never a verdict about the contract. The contract is shown what was given and pays the given prices. A short model says how each call ends. |
| `tree`     | classes that call, deploy and replace each other, tight limits, a host that fails or lies once, builtins that move the segments, four requests for one worker | A model with its own copies of the state gives the same receipt: gas, steps, results, call records, accesses, events, messages, the place of a stop, and the questions to the host. |
| `field`    | numbers near every limit                        | Field, 256-bit, curve, hash and circuit arithmetic equals a slow calculation or the reference function. |
| `dict`     | dictionary accesses                             | A read gives the last value, and a squash visits every access once, in order. |
| `relocate` | temporary segments and rules                    | Memory moves as the rules say or not at all. Saved memory loads unchanged. |
| `diff`     | a generated program                             | The Rust VM (`cairo-vm` 4.0.0) has the same registers after every step, the same memory and builtin results, and rejects at the same step. |

All targets run with AddressSanitizer and UndefinedBehaviorSanitizer, in the
portable build and with `--wide` in the `CVM_USE_INT128` build. `--memory`
looks for uninitialised reads instead. Programs stop after 400 steps, not
after some time, so a run is repeatable.

`--kinds` fails if the Rust VM and this one never ran some hint alike. The
answers of system calls and the points of RandomEcPoint come from the test on
both sides, so for these two only the arguments and the writes are compared.
`cargo test` in `peer` runs the classes of `tests/classes` on the Rust VM, also
with wrong hints, and evaluates the operands of `tests/casm.json` there.

## Why the programs are generated

Random words die at the first instruction. `program.c` reads the input as a
list of choices and runs each instruction in the VM as soon as it is chosen.
It knows all registers and cells at that point, so the next operand exists
and has the right width. A few choices are wrong on purpose. Without any
guidance, 2000 such programs run 130 steps each and reach 48% of the lines
of `src/`. 2000 programs of random words run no step and reach 8%. Much of
the rest is the code around contract calls, which `class` covers.

## When something fails

`run.py` prints the fault, the input and the command that repeats it. In CI
the input is also attached to the run. If only the comparison fails, the
fault may be in the other VM. Then the log has nothing but a SHA-256 of the
input, and the file stays in `build/fuzz/private` on your machine.

Differences by design are listed at the top of `peer/src/lib.rs`, each with
a reason and an exact rule. A new one belongs in that table, never in a
weaker comparison.

## Adding an input or an instruction

Add the input as a line of hex to `corpus/TARGET.txt`, with a comment. Every
run starts with these. Repair the fault in its own commit, with a test in
`tests/` that `make check` runs.

To teach the generator something new, add a case to `choose` in `program.c`.
Bytes past the end of an input are zero, so let zero mean the plain choice.
