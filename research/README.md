# Make the VM faster

The goal is [issue 13](https://github.com/teddyjfpender/cairo-vm-c/issues/13): halve the work of
the VM on real Starknet blocks, with the same result for every input and nothing else worse. This
page is for people and for agents. `make judge` decides, not an argument.

## Start

You need Linux on x86-64, GCC, Clang 18 or later, Python 3.12, Java 21, Rust, Valgrind and binutils.

```sh
git clone https://github.com/teddyjfpender/cairo-vm-c && cd cairo-vm-c
make proof-tools            # pinned Lean, Quint and C checkers, about 1 GB
make mix                    # where the instructions go, part by part
```

`make mix` runs calls whose cost is spread like in 100 mainnet blocks. Its table shows how far
each part is from them, and which call to look at. Choose a part that is large.

## One round

1. **Read** [the log](log), so that you do not repeat an attempt.
2. **Predict.** Add your own file there: the idea, the part it moves, and by how much.
3. **Change `src/`** and nothing else. New C files are built without further work.
4. **Look** with `make check-c check-spec` and `make mix`. That takes about two minutes.
5. **Judge** with `make judge`. It takes about 40 minutes on four cores and stops at the first failure.
   `ONLY=oracle` runs one step, `SEED=...` repeats the inputs, and each refusal prints both.
6. **Write** the result and the reason into your log entry.

## What the judge does

| Stage | Steps | Refuses |
| --- | --- | --- |
| 1 | `files` | Any change outside `src/`, one new log entry and new proofs in `research/proofs/` |
| 2 | `lean` `quint` `apalache` `source` | A broken theorem, model, replay or C proof |
| 3 | `oracle` | An answer that differs from the [Lean definitions](../formal/spec/README.md), on new inputs near the borders |
| 4 | `tests` `sanitize` `fuzz` | A failed test, undefined behaviour, a difference from cairo-vm 4.0.0 |
| 5 | `budgets` | More memory, tables, code or outside help than [the limits](budgets.json), or a dearer worst case |
| 6 | `score` | No gain on the mix, or any kind of call that needs over 2% more instructions |

**The score** is the number of instructions of the mix in the tuned build, where the code at the
start is 100. The goal is 50. The parts stand beside it.

**Better than noise** means: over 0.5% fewer instructions for the mix, in the tuned or in the
portable build, with each of three sets of new inputs, and more than the three differ among
themselves. Counts do not depend on other work on the machine. Time does, so it cannot win, only
stop: a change is refused when its whole 95% interval is slower by over 2% and by more than the
base differs from itself.

The judge takes itself, the definitions, tests, budgets and build flags from the commit you
started from. It compares the old and the new library in the same run, on the same new inputs.

## Before you write C

- Joining steps: prove one lemma, `loop_sound` gives the rest. See the
  [table of ideas](../formal/spec/README.md). Put your proof in `research/proofs/Name.lean`,
  the judge checks it for gaps.
- Remembering results or putting work off: read
  [what can go wrong](../formal/Models.md#before-you-make-it-faster).
- Functions that tests call keep their names and arguments. Changing one, a test, a budget or
  the judge needs its own pull request first, without a speed-up.

## Submit

One idea for each pull request, with the label `autoresearch`. CI runs the same judge in about 25
minutes. A failed attempt is worth a pull request too: send only its log entry.

What a machine cannot see, a person reads for: code that knows the benchmark, or a cost that was
moved to a place nobody counts.
