# How it is checked

Nobody should trust a new VM because its author tested it. So most checks here ask somebody else: the
Rust VM, Starknet's own implementation, the Lean model, a prover, or the source of the compilers.
CI runs all but those that need the private model.

| Question | Asked by | How |
| --- | --- | --- |
| Does a contract, and any tree of calls, get the receipt and the error text of Starknet? | `make check` compares with stored answers, `make check-starknet` asks the public `blockifier` crate again, also about 2,000 random trees and calls of the largest size | [tests/starknet](../tests/starknet/README.md) |
| Is each limit where the reference has it? | `make check`, `tests/edges.py` | [Every hint, builtin, kind of instruction and temporary segment](../tests/edges/README.md) at the limits of its operands, with answers recorded from `cairo-vm` 4.0.0. A rule without them fails |
| The same for syscalls, gas, steps, depth and events? | `make check`, `tests/writes.py`, `tests/play.py` | [Requests at each limit](../tests/starknet/README.md#syscalls-at-their-limits), and calls with the least gas and the fewest steps, with one less, as Starknet's `blockifier` answers |
| What if a class writes behind an array that it was given? | The same two, `tests/writes.py` | [Hand-made classes](../tests/starknet/README.md#writes-behind-an-array) with what Starknet says about each call, and 2,000 drawn ones |
| Does any program run otherwise than on the Rust VM? | `python3 fuzz/run.py diff` | [Random programs](../fuzz/README.md), compared after every step |
| Does a prover get the same run as from Rust? | `make check-proof-rust` | [Every row, cell, segment size and public cell](programs.md#proof-runs-without-padding) of programs with all STWO builtins, BLAKE2s and QM31 against `cairo-vm` 4.0.0. Differences are planted, and each has to be noticed |
| Can a stranger's contract crash it? | The other fuzz targets, `make sanitize` | AddressSanitizer and UndefinedBehaviorSanitizer |
| Do classes of every compiler load and run? | `make check`, `tests/compilers.py` | Classes of eight compilers, and the names of all hints in the source of 19 versions |
| Do Cairo 0 classes run, and are unknown hints refused? | `make check`, `tests/legacy.c`, `tests/legacy.py` | [Starknet's own test classes](../tests/legacy/README.md), all 18 old syscalls, Python integers for the wide divisions. Those answers are written down by hand. The Rust VM is asked by `tests/edges.py` |
| Is a forgotten value ever judged? | `tests/given.c`, `make check-source-given` | Each field set to zero. [Proven](../formal/README.md#the-map) for all prices |
| Is a remembered hash that of another input? | `make check-source-cache`, `make check-spec` | [Proven](../formal/source/README.md#what-is-remembered) for any number of calls and small caches, compared with inputs that look alike |
| Would a test notice a mistake? | `make check-faults` | Faults planted in the code that takes what a caller gives, that hands a machine to the next call, that runs steps together, and that makes a run for a prover: some test must fail for each. One about a rule must be noticed by answers of the Rust VM or of Starknet, not only by a test that we wrote |
| Does every test and tool still compile? | `make check`, `tests/compiles.py` | All C files of `tests`, `tools` and `formal`, also those that `make check` does not run, the syntax of all Python and JSON files, and the imports of the others |
| Is the vector build the same VM? | The job `vector` in CI, `tests/steps.c` | `make check` with AVX2, ADX and SHA instructions. BLAKE2s steps and copies that run together against single ones, for every stop |
| Do steps run together also while registers are recorded? | `make check`, `tests/groups.py` | A counter behind each place in a copy of the sources that takes several steps at once. The rows themselves are compared by `tests/steps.c` and `tests/aot.c` |
| Is anything of one call left for the next? | `make check`, `tests/engine.c`, `make check-source-reuse` | Four classes with six ends each, errors and panics among them, in every order of two in one worker. [Proven](../formal/source/README.md#one-worker-for-many-classes) for any state, with the limits given there |
| Do hints stay at their words when there are more than 65,535? | `make check`, `tests/steps.c`, `make check-source-reuse` | Drawn programs with 65,536 more hints against single steps. [Proven](../formal/source/README.md#the-table-of-hints) for small tables |
| Do shortcuts keep the rules? | The [proofs](../formal/README.md) | Lean, Quint, VeriFast, CBMC, with their limits |
| Does Rust see what C means? | `make check-bindings` | The C compiler compares each offset and number. The answers of Starknet have to come out of the safe interface too |
| May threads share a class, and do handles free what they should? | The job `rust` in CI | ThreadSanitizer and AddressSanitizer in the C code, called from Rust |
| Does the README work? | `make check-readme` | CI pastes its commands into an empty folder |
| Is a speed-up acceptable? | `make judge` | [Lean definitions](../formal/spec/README.md), models, tests, budgets and a score, [in one command](../research/README.md) |
| Does the transaction executor in C say what Blockifier says? | `make -C blockifier check`, `make -C blockifier compare` | [blockifier](../blockifier/README.md#what-is-covered). Its state, the limits of a block and the hash cache are also compared with simple models, and `make -C blockifier mutations` breaks each. `make -C blockifier race` runs its threads under ThreadSanitizer. Its workflow runs when that folder or the interface changes |
| Did it get slower? | `make check-speed` | Counts instructions, and allows 0.1% more |

**What nothing here shows:** that the whole VM equals the Cairo specification, and that a real block
comes out the same through `cvm_worker_call`. The comparisons with Starknet use contracts that were
written for them, the rules of 0.14.4 (some also those of 0.13.3), and a host that answers correctly.

## Checks with other implementations

These relate the code to the Lean model, which is not public, and to `cairo-vm` 4.0.0.

```sh
# Use the repository toolchain, dependencies and submodules
make check-lean
# With the pinned archives described in bench/contracts/README.md
make check-lean CONTRACTS=build/mainnet
# Compare against the locked Rust cairo-vm 4.0.0 in release mode
make check-rust
python3 -B bench/compare.py --engine ref fast aot --steps 500004 --samples 11 --json build/cpu.json
```

| Test | What it checks |
| --- | --- |
| `make check` | Integer and affine models, generated constants, negative inputs, prefixes, fast fallback, builtins, hints, ABI, exports and rollback |
| [`make check-kernels`](../formal/README.md) | Disassemble x86-64 ADX/BMI2 and IFMA wrappers, verify their arithmetic and reject five planted instruction changes. Requires GCC, GNU objdump and libz3 |
| [`make check-formal`](../formal/README.md) | Audit the [named Lean theorems](../formal/audit.py), check seven Quint models and replay their paths on the C code |
| [`make verify-quint`, `make check-source`](../formal/README.md) | Search the models with Apalache, and prove properties of the C files with VeriFast, CBMC and Z3 |
| [tools/lean_fast.lean](../tools/lean_fast.lean) | Proves the stack address guard, no-carry addition prefix, bounded short product, high-column folds and final signed reduction in their mathematical models |
| [tests/lean_axioms.py](../tests/lean_axioms.py) | Asks Lean for the dependencies of the listed historical and strict v4 theorems in their separate environments and fails on missing results or axioms beyond `propext`, `Classical.choice` and `Quot.sound` |
| `tests/lean.py` | Calls the repository's Lean dispatcher on the same initial states, compares registers, assigned cells and failure observations |
| `tests/lean_trace.py` | Verifies finite execution witnesses from C with [CTrace.checked_execution](../tools/lean_trace.lean), including tampered claims |
| `tests/lean_builtins.py` | Checks output requests and final segment validation with the Lean builtin registry |
| `tests/lean_history.py` | Checks the full register sequence, exact first stop and terminal memory with [CRunner.accepted_history](../tools/lean_runner.lean), plus 36 witness mutations and seven changes to the exported files |
| `tests/lean_runner.py` | Checks layout, fresh execution and relocated memory with [CRunner.accepted_execution](../tools/lean_runner.lean) |
| `tests/rust.py` and `tests/exports.py --live` | Differential CPU observations and byte comparisons of relocated trace and memory |
| `tests/proof.py --live` | The same for proof runs, with public cells. Without padding also rows, cells and segment sizes before relocation |
| `bench/contracts/` | Archived calls and seeded compiled-contract workloads with explicit host and timing boundaries |
| [bench/contracts/gas.py](../bench/contracts/gas.py) | One ERC20 transfer at every syscall and entry gas boundary on the Python, C and Rust hosts; all three must agree on the 'Out of gas' panic, steps, syscalls, gas left and writes |

The Lean theorems concern the decoded claims accepted by the checkers
and the arithmetic models of selected optimizations.
They do not prove refinement of arbitrary C source, machine code, FFI,
allocation, hint generation, external state or the caller's syscall policy.
The imported Lean model and the Rust v4 classifier have different domains.
Keep the selected version visible when reporting a result.

For the 100-block reconstruction and its additional input and register
checks, see [assigned execution](../tools/lean_assigned.md). This path checks
the loaded CPU witnesses separately from syscall generation and gas policy.

In `tests/rust.py` the regular interpreter and fast engine check execution
from the original initial state. Two further runs use Rust's terminal memory
as a fixed witness and require identical register prefixes, memory and
rejection points. On the negative BLAKE write-conflict and unreduced QM31
fixtures, frozen memory rejects an absent cell before reaching the later
Rust diagnostic. Both frozen engines must agree. The original deduction
runs still require the specific Rust error classes.

## Out of gas

A syscall whose request carries less gas than its price gets Blockifier's
failure response: the gas unchanged, a failure flag and the word
`Out of gas` in a new segment. The contract then panics, the C host rolls
the transaction back and `route_failure` returns the panic words. This
ports the boundary from Lean #237 and #238 (found by Hairy-Cairo #106).

```sh
python3 -B bench/contracts/gas.py --openzeppelin build/erc20.casm.json --live "$LIVE"
python3 -B bench/contracts/gas.py --mainnet build/mainnet --live "$LIVE"
```

The sweep includes zero and compares remaining gas even on failure. The
OpenZeppelin token gives 20 starting counters (19 failures) and mainnet
STRK gives 22 (21 failures). Both stock and tuned Rust agree with Python
and C. Bisection catches an extra STRK failure after the last syscall.
A raw starting counter of 1 and 3,211 left is valid because the caller
already paid the 10,000 entry budget. The caller spent 6,790 of 10,001.
Both success and panic can refund entry cost. The [embedding interface](host.md)
takes a gross amount and answers a smaller budget with `Out of gas`.
This distinction concerns call entry, independently of transaction admission.

## Measuring heap calls

On Linux with GNU ld, `make check-heap` wraps malloc, calloc, realloc and
free references from the linked C objects. The test checks both setup and
teardown as positive controls, then checks zero calls during the CPU loop
and resets. Use the artifacts and arguments from the contract harness
to check active frame reuse in a separate instrumented build.

```sh
make all build/heap-routes.so
CVM_COUNT_HEAP=1 python3 -B bench/contracts/trades.py "$EKUBO" "$ERC20" --routes 8 --component-cache 512 --c-only
```

Each instrumented host runs a warmup batch, then two more batches with
no linked heap operations allowed. This scope excludes class preparation,
first use of a call stack, dynamic library internals and Python. Run
timings separately, without instrumentation.
