# Every rule at its limits, as the Rust VM answers

A hint for signed division once refused a quotient that the Rust VM accepts. No test noticed: the test,
the planted fault and the text about it had all been written by the same hand, and all said the same
wrong thing. So the limits are not written down here. They are asked.

| File | What it is |
| --- | --- |
| [cases.py](cases.py) | 27,290 questions: each hint, builtin, kind of instruction and temporary segment with values next to its limits, with pointers, missing cells and equal operands. It never says what is right |
| [reference](reference/src/main.rs) | A program that asks `cairo-vm` 4.0.0. The hints of Cairo 1 are those of [fuzz/peer](../../fuzz/README.md) |
| [answers.txt](answers.txt) | What it said, with the versions and a digest of the questions |
| [rules.txt](rules.txt) | Each place where this library decides by a comparison, and who says what is right there |
| [../edges.py](../edges.py) | The check, a part of `make check`, without Rust and in about two seconds |
| [../edges.c](../edges.c) | Asks this library, in its three loops |

The check fails if

- the library gives another verdict or writes another cell than the reference;
- it has no answer where the reference has one, except as often as `NO_ANSWER` in [edges.py](../edges.py)
  says. Those operands are none that a compiler writes, and such a call goes to
  [another VM](../../docs/host.md);
- a hint, a builtin or a syscall has no row in rules.txt, or a new file of `src/` is not named there;
- a rule has no question, or was only ever accepted or only ever refused, or one of its operands was
  never 0, 1, 2, p-1, a pointer, nothing, or next to 2^64, 2^128 and p/2. `NOT_ASKED` lists the few
  exceptions with a reason.

The syscalls and the limits of a transaction have the same in [tests/starknet](../starknet/README.md),
where Starknet's own implementation answers.

## When versions differ

`split_int` with a remainder equal to its bound, `assert_250_bit` and the square root of Cairo 0 with 2^250:
`cairo-vm` 3.2.0 accepts these and 4.0.0 refuses them. The same goes for forms of instructions that no
compiler writes, such as one that does nothing but `ap++`. Starknet's `blockifier` 0.21.0-rc.1 has the first,
as [writes.txt](../starknet/writes.txt) shows. The library gives no verdict there, and `UNSETTLED` holds
it to that.

## Asking again

After a change of cases.py, for a new hint or for a new version of the reference:

```sh
make record-edges       # needs Cargo
git diff tests/edges/answers.txt
```

`python3 tests/edges.py --show 'SPLIT_INT'` prints questions with their answers.
