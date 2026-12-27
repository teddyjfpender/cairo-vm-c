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
| [Loop](Loop.qnt) | Can a caller tell steps that were joined from single steps? | 20 | 4 | [The tests, 400 random paths and the paths of 24 wrong engines](loop.py), everything after each exit, in five ways to run a program |
| [Reuse](Reuse.qnt) | Does a result, receipt or error depend on what was remembered, thrown out or put off? | 18 | 4 | [The tests, 400 random paths and the paths of 26 wrong engines](reuse.py), after each request, with three workers that remember different things |

The layer matters. In Cairo, assigning a different value to an occupied cell is
an error. Updating a dictionary appends a record in fresh memory. Reverting a
Starknet call restores the host's storage and visible outputs, and never erases
instructions from an execution trace.

**Limits.** The random paths are samples. Apalache covers every choice, but only
in these small worlds and to that depth: longer stories, such as a caught failure
two calls deep, are single tests. Five steps are enough for the whole hint model.
That a model describes the right rules is a matter of reading it.

## Before you make it faster

Loop and Reuse are for changes that the C code may get, such as those in
[issue 13](https://github.com/teddyjfpender/cairo-vm-c/issues/13). Each holds the plain
definition and an engine that is free to choose. The engine must look the same from outside.

- **Loop:** at any point the engine takes a single step, adds a step to an open block, writes the
  block back, asks a hint or leaves. Programs, step limits and stop addresses are arbitrary. At an
  exit, registers, memory, error, step count, trace and what each hint saw must be those of single steps.
- **Reuse:** the engine may look a hash or curve result up, prepare a part, overwrite either at any
  time, or put work off and finish it together, across nested calls, panics, refusals and requests.
  Answers, counts, writes and the place of an error must be those of an engine that computes
  everything at once, and nothing may wait when no call is open.

A model that accepts everything is no guardrail. So each also has weakened engines with one tempting
mistake: 12 in [Loop](Loop.qnt), such as a step limit that is tested only where a block begins, and
13 in [Reuse](Reuse.qnt), such as waiting work that points into a cache. Each breaks the rule in a
test and is found again by random paths, in every run. On all these paths C has to give the
answer of the definition, and the replay has to tell the wrong answer from it. A random path may stop
where work is only left behind, before an answer is wrong; the test of that mistake goes on until one
is. The replays also caught 13 mistakes that were planted in the C sources once, by hand.

If your shortcut can go wrong in a new way, add that way as another weakened engine first.

**Their limits.** Loop has programs of 5 instructions, calls of up to 5 steps, one builtin, no `call`
or `ret`, and numbers only as names: arithmetic belongs to Lean. Reuse has 3 nested calls, 2 remembered
entries and 3 waiting jobs, no job that needs the result of another, and no gas. Today's C library puts
nothing off, so the replay checks only what the outside sees, which also holds for one that does.
Within 4 steps Apalache finds 23 of the 25 mistakes. A repeated hint and a pointer into
the cache take 5.
