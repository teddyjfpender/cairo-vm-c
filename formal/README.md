# What is proven, and what is not

Parts of this VM are fast because they skip work: a check that cannot fail, a
copy done in one go, a sort that is not needed. This folder holds the evidence
that those shortcuts are safe. It covers selected parts, not the whole VM.

Everything below marked public runs in
[CI](https://github.com/teddyjfpender/cairo-vm-c/actions/workflows/proofs.yml)
on every pull request that touches the code, on `main` and every night. You can
repeat it from a clean checkout.

## Run it

On Linux x86-64 with a C compiler, Python 3.10, `make`, `zstd` and `dpkg`:

```sh
make proof-tools          # fetches the pinned tools into build/tools, about 1 GB
make check-source-hints   # any command from the table
```

[toolchain.py](toolchain.py) holds each version and its SHA-256. `make proof-tools
TOOLS="cbmc lean"` fetches only some. Elsewhere, install the same versions and set
`LEAN`, `QUINT`, `CBMC`, `VERIFAST` or `Z3` to the program. A missing tool or another
version stops with a message that names it. `verify-quint` also needs Java, tested with 21.

## The map

"Any" means proven for every input of that kind. A number is a bound: beyond it
the check says nothing.

| Claim | Tool | Bounds | Public | Run, time in CI | Not proven |
| --- | --- | --- | --- | --- | --- |
| The rules behind the shortcuts hold: undoing nested calls, dictionary order, the division hint, the product columns, the bounds guards of the main loop. [Named theorems in PUBLIC](audit.py) | Lean | Any size | Yes | `make check-formal-lean`, 40 s with the next row | That the C code follows these rules. The match is made by reading |
| [Definitions](spec/README.md) of a Cairo step, the field, Pedersen, EC_OP and Blake2s, written from public documents. A block of steps, delayed reduction, windows, another EC_OP walk and shared inversion give the same results under stated conditions. So do the shortcuts of the class loop, [trace rows and the end of a proof run](spec/README.md#traces) included. [Named theorems in SPEC](audit.py) | Lean | Any size. The curve's addition is assumed to be associative | Yes | `make check-formal-lean` | That the C code follows them |
| The C library gives the results of these definitions, errors included, through all of its loops, with and without rows | Lean, compiled | Samples: 5,000 random programs, 2,500 made of groups of steps, 250 proof runs, about 830 EC_OP calls, most of them at or next to a refusal | Yes | `make check-spec`, 1 min | Samples are not proof. QM31, hints, builtins that fill cells |
| Seven [models](Models.md) keep their rules, and the C code gives the same result on recorded paths. Two of them are guardrails for speed-ups: joined steps, and remembered or postponed work | Quint | Tests, 1,000 random paths of 24 steps each | Yes | `make check-quint`, 80 s | Samples are not proof |
| No path in the models breaks the rules | Apalache | 3 to 8 steps in small worlds | Yes | `make verify-quint`, 4 min | Longer paths, the C code |
| [`cvm_repeat`](../src/repeat.c) copies exactly the right cells and stops | VeriFast, Lean | Any length | Yes | `make check-source-copy`, 14 s | The guards before it have bounds: 6 steps, 6 free cells, checked with CBMC |
| A failed call [restores storage and outputs](Calls.md), and entry and syscall gas is charged to the unit | VeriFast, CBMC | Any number of writes. With CBMC, 3 writes to 2 slots | Yes | `make check-source-calls`, 3 s | Storage lookup, parsing of syscalls, recursion, the gas used inside the child |
| What the caller [gives](source/given.c) reaches the contract unchanged: every price at its place, every cell of block, transaction and call. A missing price never ends in a verdict | CBMC | Any prices and fields. Lists of 0 to 2 entries. A failed read: any one instruction, 2 stack cells | Yes | `SOURCE_JOBS=3 make check-source-given`, 14 min | Longer lists, a hint that reads a missing price (tested) |
| A [remembered](source/cache.c) Pedersen, Poseidon or EC_OP result is that of the whole input, for any formula that finds its place | CBMC | Any number of calls and clears. Caches of 1 and 8 places, 1 and 4 for halves, all 64 for square roots. 2 segments with 2 rows | Yes | `SOURCE_JOBS=3 make check-source-cache`, 8 min | More places at once, Keccak, the tables for recurring bases (compared on samples) |
| [Nothing of a call](source/machine.c) is left in the worker for the next one, whichever class it was and however it ended | CBMC | Any state. Classes with 0 to 9 builtins, limits of 255 to 258 cells, programs of 1,024 and 4,096 words | Yes | `SOURCE_JOBS=3 make check-source-reuse`, 5 min | That no cell behind the used length is written (tested), storage and classes of the caller |
| Every word gets [its own hints](source/width.c), and a table that is too long is refused | CBMC | The limit: exact. The table: 0 to 5 hints, with the limit moved to 4 | Yes | `make check-source-reuse` | Longer tables (65,536 hints are tested) |
| Steps that [run together](source/grouped.c), such as a call and its return, are the same steps one at a time, and none runs over the stop or the budget | CBMC, Lean | One turn of the loop in 5 small programs, 4 stack cells with any content. The Lean rule: any size | Yes | `SOURCE_JOBS=3 make check-source-grouped`, 9 min | Other programs (sampled by `make check-spec`), hints in between |
| Dictionary [witnesses](Dict.md): the fast sort of small keys, and the bookkeeping of one entry and of the reads and writes of the first compilers | VeriFast, CBMC | Sort of byte keys: any length. The rest: 2 to 4 rows, 1 key in the tree. Keys that are remembered: any number of reads, writes and resets, 2 dictionaries with up to 3 keys | Yes | `SOURCE_JOBS=3 make check-source-dict`, 90 s | The general sort and the tree beyond that size, allocation |
| The division [hint](Hints.md) proposes the right numbers, and only an operand that was checked in advance takes the fast path | CBMC, Lean | Any one-word division, any number divided by 2^64, 2^123 or 2^128. One 13-word program | Yes | `make check-source-hints`, 40 s | Other divisors, other hints, the main loop around the hint |
| Reads, writes, moves of temporary memory and export do what the memory rules say, errors included | CBMC | Reads and writes: 1 cell per segment, any address and value. Moves: 4 + 4 cells with 11 choices each | Yes | `make check-source-memory`, 5 min | Larger memories, allocation |
| Multiplying one word by two words is exact, in both builds | CBMC, Z3, Lean | Any value | Yes | `make check-source-product`, 1 min | The full 4 by 4 limb product, the compiler's carry instructions |
| Moving temporary memory equals writing it in Lean's memory model, and a failed move changes nothing. 17 named theorems, and 12,288 cases compared with C | Lean | Any size for the theorems | **No** | `make check-formal-store`, 5 s | That the C loops follow the theorem at any size |

`make check-formal` runs the first row, the second and the models, `make check-source` the C source
checks one after another, `make check-assurance` all public rows and the ordinary
tests. One solver process of `check-source-given` used 4 GB in CI, the old three-call proof of
the permutations 1.7 GB, no other more than 1.1 GB. None may take more than 5 GB. Apalache runs beside it with a heap of 1.5 GB.

The last row needs `cairo-vm-lean`, a Lean model of the Cairo VM that is not public.
Set `CAIRO_VM_LEAN` to its checkout. The same goes for `make check-lean`, which
relates the arithmetic and the main loop to that model.
Without the model you cannot repeat these, so read them as a statement, not as evidence.

## What none of this covers

- **The whole VM.** There is no proof that the complete VM equals the Cairo
  specification. The other builtins, hash functions, elliptic curves, the main
  loop and most hints rest on the [tests](../docs/checks.md) and comparisons with the Rust VM.
- **The step between tools.** Lean, Quint and the C checkers do not read each
  other's files. Where a Lean theorem is used to justify C code, a person matched the two.
  Two links are mechanical: the 13-word division program is exported from Lean into the
  C checks, and the copy loop is parsed from the C file.
- **Compiler and hardware.** The checks read C for 64-bit Linux. They use the
  standard C path for carries (`CVM_PORTABLE_CARRY`), not the compiler intrinsics
  or the optional assembly. The compiler and the provers themselves are trusted.
- **Your callbacks.** Storage, classes, prices, fees and transaction rules belong to the caller.

## Can these checks fail?

A check that cannot go red proves nothing, so each tool was given a planted
mistake in CI. [All ten runs](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52016364907)
failed for the intended reason.

| Mistake | Caught by |
| --- | --- |
| One wrong offset in the division program | Lean, `image_exact` is false |
| A theorem that leans on an extra axiom | The axiom audit |
| A move that ignores a conflict, in the model | A Quint test, and Apalache with a counterexample |
| A failed call that keeps its events, in C | The replay of Quint paths |
| A running sum that adds 1 instead of the count | VeriFast |
| A hint offset one past the limit; a missing test for a zero divisor | CBMC |
| A dropped carry in the portable multiplication | Z3 |
| An archive with another checksum | `make proof-tools` |

`make check-spec-planted` plants 47 more, such as a block that runs over an exit, a
wrong row inside a group, wrong padding, a skipped reduction and an EC_OP walk with too few comparisons. It fails if one is
not refused by the theorem or the comparison that is meant for it.

Three controls run every time: the two newest Quint models must reject
[25 weakened engines](Models.md#before-you-make-it-faster), the CBMC hint checks must reach 51 marked
situations, so they cannot pass on an empty case, and VeriFast must reject
[nine broken versions](source/calls_mutants.py) of the call code.

## Read more

| Page | For |
| --- | --- |
| [spec/README.md](spec/README.md) | You want to make something faster, or to ask the definitions |
| [Models.md](Models.md) | What each Quint model asks, and its limits |
| [Memory.md](Memory.md) | Temporary memory, fast copies and export |
| [Dict.md](Dict.md), [Calls.md](Calls.md), [Hints.md](Hints.md) | Dictionaries, nested calls, the division hint. [docs/hints.md](../docs/hints.md) has all hints |
| [source/README.md](source/README.md) | Every C function that is checked, with its exact bounds |
| [Measurements.md](Measurements.md) | What the shortcuts gain in speed |

## Emitted ADX instructions

Run `make check-adx` on x86-64 Linux with GCC, GNU binutils, Python 3
and libz3 (on Ubuntu the runtime package is `libz3-4`). No AVX, BMI2
or ADX instructions are executed. The compiler emits four small SysV
witnesses with the production inline assembly, first with memory inputs
and again with register-or-memory inputs. Vectorization is disabled so
the wrappers themselves use only the supported scalar instructions.

[The checker](adx.py) reads the disassembly from the entry point through
the return. It tracks argument pointers, input and output bounds, register
spills in the red zone, preservation of the stack and callee-saved registers,
CF and OF. All input loads precede output writes. Unsupported instructions,
register uses and address forms fail the check.

For the product and square the goal is equality of all eight result limbs
with the schoolbook expansion. Each distinct limb product is a symbolic
integer between zero and `(2^64 - 1)^2`. The same symbol represents both
orders of the operands. Ignoring other correlations enlarges the domain,
so an unsatisfiable mismatch covers actual limb products. For the combined
kernels, let `T` be the full product, `R = 2^256` and `p` the Cairo prime.
The four cancellation digits consumed by MULX give `0 <= q < R`. The
checker requires `R * output = T + q * p` for `T < R * (R - p)`. The latter
condition rules out overflow of the full sum and must be met by callers.
The odd modulus makes the cancellation multiple unique. For each carry bit discarded by the machine, the checker
refutes the possibility of one using a relaxation to real arithmetic.
Only then is zero available to the next check, since the actual flag is
an integer bit. The remaining constraints must be satisfiable before
refuting a mismatched output. Three mutations must admit mismatches
with integer variables. These countermodels need not correspond to real
limb inputs because the product variables are independent.

This is a solver check of these compiled kernels, conditional on the
instruction model and disassembly. It does not prove the compiler, every
inlining context, the C callers' preconditions, side-channel properties
or other architectures. Keep the differential tests against the portable
implementation and independent integer arithmetic.

`make check-ifma` separately compiles [the production SIMD intrinsics](ifma.c).
[The lane checker](ifma.py) requires a straight-line sequence of lane-wise
instructions. The private witness arguments point to 64-byte aligned
arrays of five vector digits. Public callers need only ordinary felt
alignment. It models one arbitrary lane, tracks signed intervals through
each instruction and checks all output digit bounds. For each shift it
records a floor quotient and describes the remainder by exact subtraction.
It does the same for high and low halves of the IFMA products. Formal
collection of terms must leave zero in

```
(2^52)^5 * output - input_product - cancellation_digits * p
```

for every five-digit input with normalized base-2^52 digits. Half-product
substitutions must break this identity. This check covers the square and
product, including their reduction, in the compiled wrappers. The ordinary
91-round integer oracle additionally covers packing, state mixing, key
injection, conversion and all batch widths. `make check-kernels` runs both
instruction checkers. Neither requires the CPU to execute these instructions.
