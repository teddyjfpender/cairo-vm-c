# A contract as Starknet runs it

[src/lib.cairo](src/lib.cairo) returns everything that GetExecutionInfo shows: 3 cells about the block, 19 about the transaction, 5 about the call. It
also has one entry point for each of the seven builtins whose price compiled code looks up, and some that fail. `given.casm.json` is that contract, compiled
by Scarb 2.19.0. [src/account.cairo](src/account.cairo) is the contract of [examples/transaction.c](../../examples/transaction.c) and
[token.rs](../../bindings/rust/examples/token.rs), and [src/hello.cairo](src/hello.cairo) that of the quick start. They are stored in
[examples](../../examples), as `.casm.json` and, for C, which has no JSON reader here, as `.class`.

[reference](reference/src/main.rs) runs it on `blockifier` 0.21.0-rc.1 from crates.io, which is Starknet's own implementation on the Rust VM, and
writes `expected.txt`:

- three tables of rules: those of Starknet 0.14.4, one with another prime for every price, and those of 0.13.3, where most builtins cost nothing. That
  version metered nothing by gas and had no result for a failed call. The reference changes these two settings so that prices and failures show;
- 88 calls under the first two and 48 under the third: transactions of version 0 to 3, real and simulated, with filled and with empty lists;
  `__validate__` and `__execute__`; the account classes that Starknet shows something else; an L1 handler; a nested call and a library call; MetaTxV0, also
  with calls of its own to such classes; each builtin;
- for each call the result, the gas, and for a class that is metered by steps the steps, memory holes and builtins;
- 28 calls that fail, with the text that Starknet writes into the receipt of such a transaction: metered by steps and by gas, under the rules of 0.14.2,
  whose texts say where a call metered by gas stood, and of 0.14.4, whose texts do not;
- the rules of all 15 versions that `blockifier` has, from 0.13.0 to 0.14.5.

`python3 -B tests/starknet.py`, a part of `make check`, repeats all of them on every loop of the C VM. It also compares the first table with
[examples/starknet_0_14_4.h](../../examples/starknet_0_14_4.h), and leaves out the block, the transaction and each price. Under the rules of
every version it reads each builtin price once. The texts have to come out of [examples/revert_text.c](../../examples/revert_text.c), letter by letter.

## Trees of calls

[src/play.cairo](src/play.cairo) does what its arguments say: read, write, emit, call another contract with a list of its own, deploy, replace its
class, hash, multiply curve points, fail. So one contract makes any tree of calls with all 25 syscalls. [play.rs](reference/src/play.rs) runs such lists
on `blockifier` and writes **all that it knows about each call** into `play.txt`: result, gas, steps, holes, builtins, syscall counts, events, messages,
storage values and keys, classes and block hashes that it read; then the state diff, the gas and steps that a failed transaction pays for, and its text.
58 lists are chosen, for each syscall and each way to fail, by gas and by steps, and 24 of them again with as little gas or steps as possible, and with one less. 60 are random.

`python3 -B tests/play.py`, also a part of `make check`, wants the same from [play.c](../play.c) on every loop. play.c fills in the fields of `CallInfo` and
`StateMaps` from the receipt as [docs/node.md](../../docs/node.md) says, so it tests that page too. The host answers curve questions with the points that
`blockifier` found, and compares the questions.

## Writes behind an array

[writes.py](writes.py) assembles classes that no compiler makes, of Cairo 1 and of Cairo 0. They write behind their calldata, their program,
the result of a call and the segment of the return address: next to the end, with a gap, further than there is room for, twice, with another failure or a call after it.
They read it back, run it as code and send it in a syscall. `writes.txt` has what Starknet says about each, by gas and by steps, also with
too few steps, then about 100 drawn mixtures, and about the five entry points of the public
[security contract](../legacy/fixtures/security.json) that do such a thing. `python3 -B tests/writes.py`, a part of `make check`, wants the same
status, result, gas, steps, holes and reason on every loop, from one worker for all. A few cases have no verdict here. The list is in
[tests/writes.py](../writes.py), and [docs/host.md](../../docs/host.md#how-far-the-limits-reach) has the reasons.

## Syscalls at their limits

[packets.py](packets.py) adds an entry point for each kind of request to these two classes. It takes the cells of the request from
its calldata, so a call can put any value into each: keys at 2^251, a receiver at 2^160, halves at 2^128, words at 2^64, the block ten behind
this one and its neighbours, a flag of 2, 51 keys, spans that are empty, reversed, one cell too long or half a number, and gas that is one less than the
price. `deep` calls itself 49, 50 and 51 times, `many` emits 2,999, 3,000 and 3,001 events. Nothing there says what is right: `writes.txt` has what
Starknet answers. `play.txt` has 12 of its lists with the least gas and the fewest steps that do, and with one less.

Compiled code cannot hand over a felt that is no word to SHA-2, or more gas than it has, so there are no cases for these.

The cases `told_*` compare the whole text of a revert: next to code that has an error message, and after a call, a delegate call and a library
call that failed. A third class has a constructor of another name, which nobody can deploy.

## Large and random calls

`make check-starknet` also runs 2,000 other random trees, as many drawn writes, or `TREES=` with `SEED=` of your own, and ten large calls: eight use up all the gas or steps
that Starknet gives to a transaction, two fill long arrays and dictionaries. These need `cvm_large_limits` and 4 GB of memory.

## Making the files again

`make check-starknet` compiles the contracts and runs the reference again, and fails if a byte of the stored files changes. CI does so. After a change of
a contract, `make update-starknet` writes them. Both need Scarb 2.19.0 (`SCARB=` its path), Cargo and the network.
