# What the C source checks establish

The details behind the [map of the proofs](../README.md), for the checks that read
the C files. `make check-source` runs all of them on Linux x86-64. Each table names
its own target. None of them needs the private Lean model.

| Tool tested | Installation | Use |
| --- | --- | --- |
| [VeriFast 26.10](https://github.com/verifast/verifast/releases/tag/26.10) | Linux x86-64 archive | Check separation contracts and link definitions |
| [CBMC 6.11.0](https://github.com/diffblue/cbmc/releases/tag/cbmc-6.11.0) | Ubuntu 24.04 x86-64 release | Compile and check the production functions under symbolic input |
| Z3 5.5.0 | `z3_solver-5.5.0.0` wheel | Solve portable multiplication queries emitted by CBMC |
| Lean 4.23.0-rc2 | [Repository pin](../../lean-toolchain) | Generate the typed hint image and prove arithmetic and execution properties |

`make proof-tools` fetches these versions. The solver runs of
`check-source-memory` and `check-source-given` come one after another.
`SOURCE_JOBS=3` runs three at a time, as CI does. That goes for the targets below that
have many cases, too. The checks of `cache.py`, `dict.py`, `reuse.py`, `grouped.py` and
`verify_c.py` print the memory that each solver took. On Linux none of them may take more than 5 GB,
so that three fit into the 16 GB of a hosted runner. `SOURCE_GB` sets another limit,
`SOURCE_SECONDS` one for the time of a solver.

## How to read a result

[The heap driver](verify_heap.py) requires named functions in the production
files, a nonempty proof and successful linking. [The CBMC driver](verify_c.py)
requires successful safety and unwinding checks and the expected assertion
IDs. The [hint driver](hint.py) additionally asks for witness traces reaching
53 cover points. [Fast dispatch helpers](fast_hint.py) add 16 reachable
cover points, including both PC 6 backends and partial range prefixes. The [portable driver](portable.py) requires all four named
result assertions and checks the whole SMT violation formula for each of
nine partitions. A failed tool invocation is a failure of the gate.

These are separate proof systems. VeriFast checks C contracts under ownership
and input preconditions. CBMC checks concrete C translation units within the
listed bounds. Lean checks mathematical statements. The mapping between the
Lean definitions, Quint state and C contracts is reviewed manually.
The C checks use `CVM_PORTABLE_CARRY` where needed to select standard C
instead of compiler intrinsics. The ABI, compiler and solver implementations
are part of the trusted base.

## Memory

The rows from `cvm_copy_limit` to `cvm_repeat` belong to `make check-source-copy`,
the others to `make check-source-memory`. The Lean theorems are checked by
`make check-formal-store`, which needs the private model.

| Source entry | Quantification and observation |
| --- | --- |
| [cvm_write, cvm_check, cvm_read](store.c) | One immutable word, one suffix slot, one stack, builtin and temporary slot each. Negative, program, stack, builtin and invalid segments are separate partitions. Symbolic LP64 offsets, tags, full payloads, assigned-only mode and builtin selector. Every result checks the error priority, observed cell, other cells, image and extents. |
| [flatten and resolve](rules.c) | Two temporary segments, two candidate mutable destinations, all signed segments and unsigned offsets, capacities and lengths. Compare with direct substitution, including cycles, missing paths, builtin and metadata targets, overflow, aliasing and stored pointers. |
| [Permanent pointer pass](interval.c) | One slot in each of four segments including the program suffix. Check preflight errors, exact interval, absence of early mutations and post-commit pointers including arbitrary new installations into holes. |
| [cvm_temp_finish](transfer.c) | Four permanent and four temporary cells in the [Quint domain](../Memory.qnt). All eleven choices per slot, all nine base pairs, direct paths and both chain directions where offsets permit. Check exact result, post-transfer reads, used lengths and restoration after conflicts. |
| [cvm_copy_limit](copy.c) | Every LP64 PC, halt, span and budget for width one or two with a nonoverflowing validated span and PC different from halt. The result is safe, maximal and nonempty when work is possible. |
| [Signed immediate addition](adjustment.c) | Check the plan tag and fresh destination assignment for every canonical immediate, canonical felt input and LP64 pointer offset. Compare the result to independent 257-bit modular addition. Pointer misses must leave the cell empty. Includes the portable full-field fallback. |
| [cvm_append](append.c) | Enter through the real append guard for a supported copy with two old stack slots, arbitrary FP and signed FP displacement, an immediate or AP[-1] feedback. Check zero through six free slots, budgets of one through six after clipping, the assigned-only and missing-source exits, every destination and exact register publication. |
| [cvm_repeat](../../src/repeat.c) | Arbitrary length with writable, disjoint, fresh space and a readable source. The [opaque cell](opaque/cvm.h) permits whole-cell assignment only. The proof establishes termination, exact output and preservation of the source. Entry guards and concrete union layout require separate justification. |
| [cvm_ranges, cvm_relocate_cell, cvm_relocate_regs and cvm_relocate_memory](export.c) | Three segments, two image words, two suffix slots, two stack slots, holes, arbitrary LP64 widths and pointers, all four felt limbs. Check key bounds separately from pointer bounds, every output rank, callback count and first error including a failing sink. |

[Memory.lean](../Memory.lean) uses the real write-once Store. `walk_exact`
requires a terminating raw walk and the local equations for a flattened
table. The finite witness matters because a zero-offset cycle can satisfy
the equations alone. `walk_row` transports both addresses and stored
pointers. `compatible_iff` and `graph` characterize admission and observable
contents. These statements do not prove the C allocation, path compression
or undo implementation correct for arbitrary heap sizes.

[Move.lean](../Move.lean) models the mutation phase on raw cell and extent
maps. `simulate` keeps the first error (the Lean conflict carries the
address and the C result only its error code) and handles a failed pointer
resolution anywhere in the input stream. `atomic_failure` proves reverse
undo restores every initial cell and every used length. `relocate_all`
links the success and conflict outcomes to `Store.writeMany` after
translating keys and values, including equal aliases and fresh writes
into existing holes. These results allow arbitrary row counts. The
preconditions include preflight of permanent pointers, a valid table,
representable destinations and correct initial extents. The row stream
omits holes. Relating the actual C loops, allocations and capacities to
these maps for arbitrary sizes is still open.

In the separate strict v4 environment, the
[registered feedback theorem](../../tools/lean_repeat.lean) proves
successful execution for arbitrary AP[-1] copy prefixes. See the
[dispatcher checks](../../docs/loop.md) for the preconditions and the
distinction between static plan counts and executed instructions.

## Parsed C copy to the strict CPU

`make check-source-copy` uses the configured C compiler to syntax-check and
preprocess [repeat.c](../../src/repeat.c) with the actual C89 headers,
`CPPFLAGS`, `CFLAGS`, warning flags and `-fPIC`. When running the strict
driver directly, export the same flags as for the intended build. It
defaults to the Makefile's C89 profile with `-O3`.
[The driver](../../tests/lean_axioms.py) tokenizes the complete function
from its signature to EOF, rejects unsupported characters and stages the
tokens beside [the restricted parser and semantics](../../tools/lean_repeat_source.lean).
Lean checks the input with kernel reduction. `CFill.source_fill` proves
termination and the exact output for arbitrary lengths and initial object
contents in bounds. It includes the load before the loop and unchanged
cells outside the destination. As separate negative controls, changing
the index to zero, reading the destination, or setting the limit to zero
each failed `CFill.parsed`.

The [strict audit](../../docs/loop.md) adds
[`CRepeat.source_registered`](../../tools/lean_repeat_refinement.lean).
Given an initial stack decoding and the append guards, this composes the
parsed kernel execution with the registered Cairo steps. Every final
read must agree, including gaps and cells outside the destination.
The register rows and final registers are those required of the caller.
There is no assumption that the C loop returns the right answer.

This is a small whole-object subset of C, with an LP64 count, a single
allocated stack, live readable source and writable destinations.
The preprocessor, tokenizer, object semantics and initial correspondence
are trusted. It does not formalize ABI layout, indeterminate padding,
the C compiler, the full append and dispatch callers or pointer allocation.
It is specific to the AP[-1] case of this optimization. A bounded C check
covers the surrounding append guards. The full strict audit is separate
from the standalone source target and needs the private model.

## What the caller gives

`make check-source-given` compiles [given.c](given.c) with the production files
and proves five things. [The driver](given.py) then plants faults in a copy of the
files, and each proof must reject its own.

| Proof | Quantification and observation |
| --- | --- |
| `prices` | Any rules and any syscall table. If `cvm_rules_fault` accepts them, nothing in them is zero, and each of the seven cells that `cvm_prices_write` leaves holds the price of that name, zero for `CVM_FREE` or nothing for `CVM_NO_PRICE`. |
| `verdict` | Any one instruction, any registers, two stack cells of any content, any prices, and any error of the CPU loop. If an operand, the program counter or a Blake pointer is at a price that is not there, `execute` stops with `CVM_UNSUPPORTED` and `CVM_WHY_PRICE`, never with `CVM_ENDED`. Both outcomes are reached. |
| `forms` | Any transaction with lists of up to 2 entries, bounds up to 3, and any `CvmCode.shown`. Accepted transactions with bounds have version 3 or the version 0 default view. The flags can change only the version and number of bounds of a version 3 transaction. The checks reach both cases and transactions without bounds. |
| `shown` | Any block, call and transaction with lists of up to 2 entries, plus the default view with three bounds and otherwise empty lists. `cvm_info_write` fills exactly the cells that `cvm_info_size` planned, in memory of exactly that size, and each pointer pair leads to its own list. |
| `sizes` | Lists of any length. The planned size is right or refused, never wrapped. |

The verdict harness supplies one arbitrary CASM instruction with an empty
hint interval. Its loop bounds are checked by unwinding assertions.
The worker decides the status and missing-price reason before formatting
the innermost instruction diagnostic. The proof covers that decision.
Native receipt tests cover the diagnostic contents. The two verdict
mutations must still fail, including the one that drops operand checks.

## What is remembered

`make check-source-cache` proves with [cache.c](cache.c) that a remembered result is only
given for the whole input it was computed from. The hash functions are uninterpreted: the
prover knows nothing but that equal inputs have equal results. In place of the product that
spreads the bits for a slot it gets any number, another one each time. So the proofs hold for
any formula that finds a slot, also for one where somebody can make two inputs collide.

| Proof | Quantification and observation |
| --- | --- |
| `pairs` | `cvm_hash_pair`: any three pairs one after the other, in a cache with one or two places, with and without the store of halves, cleared in between or not. Each answer is the hash of its own pair, and a pair outside the field is refused. |
| `states` | `cvm_cached_poseidon`, the permutations that a worker keeps: any three states one after the other, with one or two places, cleared in between or not. A place that was never written holds anything. Each answer is the permutation of its own state, and a state outside the field is refused. |
| `rows` | `cvm_deduce`: two segments of Pedersen, Poseidon or EC_OP with two rows each, of any content. Each answer is that of its own row. |

These three follow a few calls from an empty cache. The next ones need no such number. They
begin with a cache that holds anything, as long as one rule is kept: a place with a current tag
holds the result of the input that stands there, and no tag is ahead of the cache. One call then
gives the right answer and keeps the rule. An empty cache keeps it too, so it holds after any
number of calls. The bound is the number of places.

Instead of any function the prover gets one input, chosen freely, with any answer. A wrong
answer for some input is a wrong answer for that one.

| Proof | One operation in any cache that keeps the rule |
| --- | --- |
| `kept_states` | A permutation, with 1 and 8 places: the whole set of eight ways, the cursor at each of them |
| `kept_pairs` | A pair hash, with 1 and 8 places, wherever the search begins and however many places are taken from there on, all of them included |
| `kept_halves` | One half of a pair hash, with 1 and 4 places for each side, in the same cases |
| `kept_joined` | A pair hash that is made of its halves, with 1 place for the pair and 1 for each half |
| `kept_roots` | A square root, or that there is none, with all 64 places of `CvmCache` |
| `kept_rows` | A row of a Pedersen, Poseidon or EC_OP segment, asked after any other rows of any builtin |
| `emptied` | A clear, at any generation, also at the one where the counter begins again: no place is current |

[The driver](cache.py) plants 19 faults that have to be rejected. Not covered: more places than
these at once, Keccak, the left half that `src/curve.c` keeps, and the tables of recurring bases in
`src/ec.c`. `make check-spec` and stage 3 of the judge try those with inputs that look alike.

## One worker for many classes

`make check-source-reuse` proves with [machine.c](machine.c) that nothing of one call is left
for the next one, whatever the call was and however it ended. Each proof begins in any state.

| Proof | Quantification and observation |
| --- | --- |
| `laid` | `bind` after any class with 0 to 9 builtins or in a new machine, for a class with 0 to 9 builtins, Cairo 0 or Cairo 1. Each segment has the place, length and used length of a machine that was made for this class, inside what was reserved. Limits of 255 to 258 cells, which is where a segment gets its two spare cells, and classes of 1,024 and 4,096 words. |
| `wiped` | The memory of a machine after a call: any cells, counts, narrowed segments, names of builtins, registers and remembered rows. All of it is as in a new machine. It starts from one rule: a cell behind the used length was never written. |
| `unmarked` | The marks of the touched cells are gone, and the holes were counted right. |

The rule that `wiped` starts from is tested and not proven: `tests/steps.c` compares every cell of
the segments, also those behind the used length. `tests/engine.c` runs four classes with six
ends each, returns, panics, errors and the step limit among them, in every order of two in one worker,
and compares each receipt with that of a new worker.

## The table of hints

The table that says which hints belong to a word has four bytes for each word, so a table with more
than 4,294,967,295 hints is refused. [width.c](width.c), in the same target:

| Proof | Quantification and observation |
| --- | --- |
| `exact` | Every number up to the limit fits into its entry. |
| `room` | The allocation of `cvm_plan_hints` for 0 to 5 hints and up to three words, with the limit moved to 4. Five are refused. Else each part of the table is as long as it has to be, and the parts do not overlap. |
| `intervals` | How `cvm_plan_hints` fills these parts, for any table of 0 to 4 hints. Each part is an array of its own here. Every word gets its own hints, and a call is only joined with a return that has none. |

`tests/steps.c` puts 65,536 hints, more than two bytes can count, behind drawn programs, and compares them
with single steps. [The driver](reuse.py) plants 15 faults for these six proofs.

## Steps that run together

`make check-source-grouped` takes the first turn of the class loop, without rows, with rows and with
marks (the returns only in the last two ways), and compares it with as many single steps in [grouped.c](grouped.c). It has five small
programs: a call and the return behind it, an adjustment and the jump that tests it, the same behind
an append, an append and a jump that raises AP, and returns that find returns.

- *Any:* what the stack holds, how much of it is used, FP, the budget and where the caller stops.
- *Fixed:* the program, its first word and AP. The call has two values for AP, one without room
  for its second cell. The stack has four cells. The last three programs also fix FP and the
  used length. The jump that raises AP tests a fixed number, and the returns have a budget of at most 2.
- *Compared:* error, steps, registers, cells, used length, rows and marked cells. No step begins at the stop
  or behind the budget.

That a later turn does the same as the first is read off the loop and not proven. That chains of
any length, in any program, are single steps is a theorem about the definitions,
[chain_rows](../spec/Class.lean), and no statement about the C code. Hints, products, quotients
and BLAKE2s do not occur here, which is checked. [The driver](grouped.py) plants eight faults:
guards for the stop, the budget and the frame that are missing, and marks that are forgotten.

## Dictionaries, calls and hints

- [Dictionary checks](../Dict.md) cover the unbounded byte histogram and
  scatter kernel. The general sort, entry and cursor checks have finite
  heaps. The model of an accepted Cairo history enforces linear ownership.
  Executing a tracker hint alone does not establish that property.
- [Call checks](../Calls.md) cover journal restoration and gas arithmetic,
  plus two storage buckets and three writes under all 16 alias and exit
  combinations. Storage lookup, syscall packet parsing,
  returned bytes and arbitrary recursion remain outside the kernel proof.
- [Hint checks](../Hints.md) cover a particular 13-word Cairo image,
  the constrained witness, the optimized proposal, PC 6 multiplication
  and the [specialized guards](fast_hint.c) at PCs 0 through 7. Entry to
  those helpers is by a harness. [admit.c](admit.c) proves what these
  checks assume about an operand of the fast path. The [comparison
  harness](compare_branch.c) compares a fused predicate and jump against
  running the two helpers in sequence on a symbolic four-cell stack.
  The [post-append check](append_branch.c) compares the jump through
  a fresh predicate with ordinary branch admission on a five-cell stack.
  The outer dispatch is native-tested.
  Generic fallback and arbitrary Cairo hints are outside the theorem.

For mutation testing the gate automatically rejects nine broken versions
of the call kernel. Separate one-off controls also rejected wrong export
keys, ignored base errors, a dropped high limb, a swallowed sink failure,
a wrong portable word product and removal of C assertions using `-DNDEBUG`.
The proof summaries are scoped to these interfaces. There is no complete
source-to-Lean theorem for the entire mutable VM, scheduler, all builtins
and hints, host and AIR.
