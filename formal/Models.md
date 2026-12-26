# The Quint models

A model is a small program that says what should happen, written without
looking at the C code. `make check-quint` runs its tests, walks 1,000 random
paths of up to 24 steps through each model (seed 222, `FORMAL_SAMPLES` changes
the number), and replays recorded paths on the C code. `make verify-quint` asks
Apalache for any path that breaks the invariant, up to the listed number of steps.

| Model | Question | Tests | Apalache steps | Compared with C |
| --- | --- | ---: | ---: | --- |
| [Memory](Memory.qnt) | Does moving temporary memory accept and store exactly what write-once memory allows? | 3 | 3 | [128 recorded paths](memory.py), every cell after every step |
| [Rules](Rules.qnt) | Does flattening a chain of relocation rules give the same address as following it? | 4 | 3 | [3,000 random rule graphs](chains.py) against a direct walk in Python |
| [Dict](Dict.qnt) | Can a wrong witness for a Cairo 1 dictionary pass the squash checks? | 18 | 8 | [1,092 short key lists and 29 boundary cases](dict.c), against an independent sort. All 41,370 histories of up to four accesses, against a plain array |
| [Calls](Calls.qnt) | What survives a failed nested call, and what gas is left? | 13 | 4 | [The tests and up to 64 random paths](calls.py), at least 32 of them complete, compiled to Cairo instructions and run twice, with four deliberate errors |
| [Hints](Hints.qnt) | Can a wrong quotient or remainder pass the checks of `u64_safe_divmod`? | 4 | 5 | [61,440 proposals on each engine](hints.c) and four weakened programs, run by `make check-formal-lean` |

The layer matters. In Cairo, assigning a different value to an occupied cell is
an error. Updating a dictionary appends a record in fresh memory. Reverting a
Starknet call restores the host's storage and visible outputs, and never erases
instructions from an execution trace.

**Limits.** The random paths are samples. Apalache covers every choice, but only
in these small worlds and to that depth: longer stories, such as a caught failure
two calls deep, are single tests. Five steps are enough for the whole hint model.
That a model describes the right rules is a matter of reading it.
