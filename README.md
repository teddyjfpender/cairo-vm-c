<p align="center">
  <img src="docs/images/cobra.png" alt="A red cobra curved into the letter C around a sun" width="280">
</p>

<h1 align="center">cairo-vm-c</h1>

An independent Cairo VM in ANSI C, using the second edition of Kernighan
and Ritchie as the language baseline. The default build uses prototypes,
fixed-size types built from C89 primitives and strict conformance flags.
It targets LP64 hosts with 8-bit bytes and 64-bit unsigned long. Python
handles formats and test orchestration. The CPU, field operations, builtins,
typed hint execution, bounded host and relocation are implemented in C.

This is experimental. Keep Rust as the authoritative backend. The 10×
speedup target applies to equivalent work, with correctness checked first.
A CPU replay with supplied witnesses, a contract entry from calldata, and a
complete signed transaction are different measurements.

[Execution order, Lean proofs and Quint tests](formal/README.md) ·
[Using it from C or Rust](docs/host.md) ·
[Checking the CPU loop in Lean](docs/loop.md) ·
[CPU timings and gap to 10×](bench/perseverance/results/loop.md) ·
[Live mainnet checks](bench/perseverance/results/window.md) ·
[Ekubo and payments](bench/perseverance/results/blocks/README.md) ·
[All block samples](bench/perseverance/results/blocks/tables.md)

The [latest paired comparison](bench/perseverance/results/loop.md)
reached **2.93×** over the tuned Perseverance VM on 100 archived mainnet
blocks and **3.89×** on 32 signed two-hop Ekubo swaps. The corresponding
baseline ratios in the same experiment were 2.35× and 2.77×. The host
was busy and only the first full before/after batch is included.
The [instruction estimates](bench/perseverance/results/ic/README.md)
show 29.5% and 31.2% fewer CPU-loop instructions respectively.

Both VMs executed the original mainnet CASM and matched the 374 fee
vectors, 95 reverts and 100 final state roots under the shared test host.
Installation, syscall callbacks, final validation, resource measurement
after execution and trie updates sit outside those clocks.

For synthetic blocks with 512 cross-call Pedersen slots per engine, C
reached 4.27× on 128 payments and 7.99× on 128 rotating two-hop swaps.
The [signed workload](bench/contracts/signed_swaps.md) runs actual
OpenZeppelin account validation before each swap. An earlier 32-trader measurement
at `145f5e06` reached 3.62×.
The broader 10× goal remains open.

[Earlier stock Rust comparison](bench/results/blocks/README.md) ·
[Historical scaling tables](bench/results/blocks/tables.md) ·
[Earlier measurements](bench/results/README.md) · [Validation](bench/results/validation.md)

## Start here

Run from this directory on Linux with GNU
Make, GCC or Clang, and Python 3.11+. No Rust or Lean runtime is linked.

```sh
make -j4 all cli example
# 4 steps, output 0x2a
python3 -B tools/run.py bench/output.json --trace build/demo.trace --memory build/demo.memory
make check
make check-results
make sanitize
make all
```

[examples/basic.c](examples/basic.c) embeds the static library. The JSON
driver accepts hint-free CairoZero programs. It rejects source hints and
checks the final state before exporting little-endian trace and memory
records. For compiled Cairo 1 programs see the
[contract harness](bench/contracts/README.md).

## Where this comes from

This code was written in `cairo-vm-lean`, a Lean 4 model of the Cairo VM, in
its pull requests #232 and #240. Numbers such as #232 and commit hashes in the
documents refer to that repository, which is not public. Neither is Perseverance,
the Starknet node whose tuned Rust VM serves as a baseline: its results can be
read here, but not be repeated without access. The stock Rust baseline of
[bench/rust](bench/rust) is public.

`make check`, `check-bindings`, `check-heap` and `check-results` need only this
repository. The constants and vectors that they compare with come from the Lean
model and are kept in [tests/vectors](tests/vectors). The proofs in
[formal](formal/README.md) run from this repository too, except
`check-formal-store`. That target, `check-lean` and `check-rust` need a checkout
of cairo-vm-lean. Set `CAIRO_VM_LEAN` to its path.

## Standalone C89 command

The command reads one hint-free CairoZero compiler JSON document on
standard input. It links the static VM and the C standard library. The
default output is JSON with hexadecimal felts. Each binary switch writes
one raw stream on stdout, so check the exit code before using the file.

```sh
make cli
build/cairo-vm-c < bench/permissions.json
build/cairo-vm-c --reference --trace < bench/permissions.json > build/permissions.trace
build/cairo-vm-c --memory < bench/permissions.json > build/permissions.memory
build/cairo-vm-c --pie-memory < bench/output.json > build/memory.bin
build/cairo-vm-c --proof --layout small --steps 512 < bench/proof_output.json
```

The reader accepts ASCII JSON up to 16 MiB and one million program words.
It requires the compiler's exact hexadecimal prime, hexadecimal data, an
empty hint object and unescaped names for interpreted fields. It rejects
duplicate execution fields and limits nesting in ignored metadata. It uses
the base instruction profile. Default layouts are `all_cairo` for execution
and `plain` for proofs. Use `--steps` to change the 100,000-step default
within the 2,000,000-step and total cell limits. PIE mode writes the
uncompressed memory member only. Use the Python tools below for ZIP
packaging, AIR public input JSON and optional checks by Lean.

## Check a program against Lean

Build the pinned dependencies once and use this switch to make successful
execution under the Lean runner a condition of export. The command below
also saves a standalone, inspectable witness. Use `--check-lean` by itself
to omit the witness file.

```sh
export CAIRO_VM_LEAN=/path/to/cairo-vm-lean here="$PWD"
(cd "$CAIRO_VM_LEAN" && lake build CairoVM.Execution.Dispatch CairoVM.Trace.Types)
python3 -B tools/run.py bench/permissions.json --lean-witness build/permissions.jsonl \
    --trace build/permissions.trace --memory build/permissions.memory
python3 -B tools/run.py bench/proof_output.json --proof --layout small \
    --lean-witness build/small.jsonl --trace build/small.trace \
    --memory build/small.memory --air-public build/small.json
(cd "$CAIRO_VM_LEAN" && lake env lean --run "$here/tools/lean_runner.lean" \
    "$here/build/permissions.jsonl" --plain "$here/build/permissions.trace" \
    "$here/build/permissions.memory")
(cd "$CAIRO_VM_LEAN" && lake env lean --run "$here/tools/lean_runner.lean" \
    "$here/build/small.jsonl" --proof "$here/build/small.trace" \
    "$here/build/small.memory" "$here/build/small.json")
# Each standalone Lean command should print exactly true
```

The C adapter collects the real pre-step rows, terminal registers, memory
and return base before releasing the VM. Lean reconstructs the initial
state from the supplied program and layout and executes every instruction
using its registered builtin dispatcher. It checks the precise first
stop, final memory and every padding step. Using its own relocation layout,
Lean also compares each integer in the decoded records. In file mode it
encodes the expected binary records in Lean and compares every byte
including the final length. The Python driver always uses file mode
when Lean checking is enabled. To verify only a witness omit the entire
file group after the JSONL path. For proof runs, Lean recomputes the
operand offsets, used addresses, holes, segment allocations and the
complete page-zero public input object, including relocated values. The
[padding theorem](tools/lean_runner.lean) establishes the least adequate
power of two under that resource model. The runner accepts only the
base instruction profile here. The CLI fails before writing outputs if
the checker fails, is missing, or gives any response other than a single
`true`. The verifier checks the **decoded** execution for the program in
the witness. Compare that program to your intended input when exchanging
witnesses. File I/O, JSON parsing and the Lean runtime remain trusted.
Checking public inputs does not establish arbitrary AIR constraints or C
implementation correctness.

## Cairo PIE v1.1

```sh
python3 -B tools/pie.py bench/output.json --create build/demo.pie
python3 -B tools/pie.py build/demo.pie --fresh
```

The C codec preflights canonical unrelocated memory records before merging
them. The Python ZIP adapter supports a dense profile with no extra
segments, an ordered subset of output, Pedersen, range check and bitwise
builtins with complete instances, and no output pages or attributes.
It checks all five members against the resulting execution. Normal replay
uses supplied assignments and refuses to fill holes. `--fresh` additionally
starts from the initial runner stack, recomputes the program and compares
memory, metadata, resources and trace. Use it for hint-free inputs. The live
Rust test also runs the generated PIE in Rust secure mode. It compares
uncompressed memory bytes and parsed JSON, independent of ZIP packaging.

The second example exercises all four supported builtins. Rebuild its JSON
with cairo-lang 0.14.0.1 if desired.

```sh
python3 -m starkware.cairo.lang.compiler.cairo_compile bench/permissions.cairo --no_debug_info --output bench/permissions.json
python3 -B tools/pie.py bench/permissions.json --create build/permissions.pie
python3 -B tools/pie.py build/permissions.pie --fresh
```

## Padded proof traces

```sh
python3 -B tools/run.py bench/proof_output.json --proof --layout small \
    --trace build/proof.trace --memory build/proof.memory --air-public build/public.json
python3 -B tests/proof.py
python3 -B tests/proof.py --live
```

[The proof runner](include/proof.h) handles hint-free CairoZero programs
with the canonical end loop, either plain or small with at most output
declared. It executes to the first stop, validates the terminal state and
executes the mandatory end step. It then repeats the fixed registers up
to the first power of two that satisfies the range, memory and builtin
requirements. The trace budget includes padding. The public AIR adapter
uses the relocated memory and page zero. No prover is linked.

| Fixture | First stop | Rows | Reason |
| --- | ---: | ---: | --- |
| `proof` | 6 | 8 | Next power of two |
| `proof_exact` | 8 | 16 | The mandatory end step takes the count above eight |
| `proof_sparse` | 5 | 64 | 81 memory holes |
| `proof_offsets` | 7 | 32 | Biased instruction offsets span 302 units |
| `proof_output` | 8 | 512 | Minimum allocation in the small layout |

The standalone tests compare every padded row to explicit instruction
execution and check rejection under insufficient budgets. The live Rust
peer compares trace bytes, memory bytes and parsed AIR public inputs.
The Lean tests check the first stop and the entire padded execution
independently. These tests do not establish general AIR soundness.
To recompile any fixture with cairo-lang 0.14.0.1, set `name` to the
corresponding stem and run

```sh
python3 -m starkware.cairo.lang.compiler.cairo_compile "bench/$name.cairo" \
    --proof_mode --no_debug_info --output "bench/$name.json"
```

## Execution and ownership

1. Decode canonical field words with `felt_parse`. Call `cvm_program` once
   per immutable class. It owns a copy of the words and a plan for every
   possible PC. Share this object and its immutable `cvm_hints` index across
   workers. Release them after their last use.
2. Create one `cvm_new` per active frame with explicit capacities. Segment
   zero holds the program, segment one the execution stack. Reserve builtin,
   dictionary, circuit and host storage before entering the run. A mutable VM,
   cache or journal has a single owner. Borrowed objects must remain alive.
3. For CairoZero, use `cvm_prepare_runner` and `cvm_initialize`. For a custom
   host, bind builtins and load seeds, set registers and select
   `cvm_require_v4` for strict instruction classification. The default follows
   the Lean decoder. Explicitly enable the required BLAKE or QM31 extensions.
4. Run with a step limit. A successful finite prefix may simply have used
   its budget. Check the stop address and terminal contract. The optional
   trace records pre-step registers. The CPU stages writes and rejects an
   invalid instruction without committing its effects. Earlier hints and
   successful instructions remain visible. Discard the host journal on failure.
5. For the runner, call `cvm_finish` before relocation. To run a contract,
   use `cvm_worker_call` of `engine.h` instead: see [docs/host.md](docs/host.md).
   Consume outputs before `cvm_reset` or `cvm_free`. Reset reuses
   reservations and program bindings, and drops the per-run signature list.

The reference path decodes at every step. The fast path predecodes immutable
code, handles common memory equations and control flow directly, and falls
back to general deduction when a guard fails. A generated C module can
specialize a subset of PCs. `cvm_attach` checks every image word. Build and
link generated modules only with trusted tooling from the same revision.
Untraced contract execution groups mixed copies, pointer updates, field
arithmetic and consecutive writes through a stable indirect pointer.
Each group checks the sources and fresh destinations as it goes. A group
ends at a hint, stop PC, capacity or step limit, or the first unhandled
operand. The next iteration resumes at exactly that instruction. Traced
and assigned paths stay separate. [The diagnostic build](docs/loop.md)
records the interior register rows of the grouped path for comparison.

The immutable Pedersen table defaults to 11-bit signed windows (2.77 MiB).
Build with `-DCVM_PEDERSEN_BITS=8` to reduce the table to about 0.5 MiB.
Prepare it once and share it across workers. Each worker must keep its
own mutable cache. The public-input table and exact-result cache are
variable-time. Do not use them with secret inputs.

The default C89 build uses portable arithmetic. With `CVM_USE_INT128`
and an x86-64 GCC or Clang target that advertises BMI2 and ADX, the
private residue multiplier uses those instructions. Compile with
`-DCVM_NO_ASM` to force the wide C implementation on that same target.
As with `-march=native`, deploy only to machines supporting the chosen
instruction set. The native test checks 32,768 raw products and both
input aliases against C. [The arithmetic proofs](tools/lean_residue.lean)
cover carry identities and reduction bounds. The register constraints
and emitted machine instructions remain in the trusted implementation.

## Independent checks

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
| [`make check-formal`](formal/README.md) | Audit 50 theorems, check five Quint models and replay their paths on the C code |
| [`make verify-quint`, `make check-source`](formal/README.md) | Search the models with Apalache, and prove properties of the C files with VeriFast, CBMC and Z3 |
| [tools/lean_fast.lean](tools/lean_fast.lean) | Proves the stack address guard, no-carry addition prefix, bounded short product, high-column folds and final signed reduction in their mathematical models |
| [tests/lean_axioms.py](tests/lean_axioms.py) | Asks Lean for the dependencies of the listed historical and strict v4 theorems in their separate environments and fails on missing results or axioms beyond `propext`, `Classical.choice` and `Quot.sound` |
| `tests/lean.py` | Calls the repository's Lean dispatcher on the same initial states, compares registers, assigned cells and failure observations |
| `tests/lean_trace.py` | Verifies finite execution witnesses from C with [CTrace.checked_execution](tools/lean_trace.lean), including tampered claims |
| `tests/lean_builtins.py` | Checks output requests and final segment validation with the Lean builtin registry |
| `tests/lean_history.py` | Checks the full register sequence, exact first stop and terminal memory with [CRunner.accepted_history](tools/lean_runner.lean), plus 36 witness mutations and seven changes to the exported files |
| `tests/lean_runner.py` | Checks layout, fresh execution and relocated memory with [CRunner.accepted_execution](tools/lean_runner.lean) |
| `tests/rust.py` and `tests/exports.py --live` | Differential CPU observations and byte comparisons of relocated trace and memory |
| `bench/contracts/` | Archived calls and seeded compiled-contract workloads with explicit host and timing boundaries |
| [bench/contracts/gas.py](bench/contracts/gas.py) | One ERC20 transfer at every syscall and entry gas boundary on the Python, C and Rust hosts; all three must agree on the 'Out of gas' panic, steps, syscalls, gas left and writes |

The Lean theorems concern the decoded claims accepted by the checkers
and the arithmetic models of selected optimizations.
They do not prove refinement of arbitrary C source, machine code, FFI,
allocation, hint generation, external state or the caller's syscall policy.
The imported Lean model and the Rust v4 classifier have different domains.
Keep the selected version visible when reporting a result.

For the 100-block reconstruction and its additional input and register
checks, see [assigned execution](tools/lean_assigned.md). This path checks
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
Both success and panic can refund entry cost. The [embedding interface](docs/host.md)
takes a gross amount and answers a smaller budget with `Out of gas`.
This distinction concerns call entry, independently of transaction admission.

## Limits

* Fixed-capacity segments, host-width offsets and bounded scratch storage.
  Unsupported operations and exhausted buffers return errors. There is no
  general-purpose CairoZero Python hint interpreter. [All hints of contracts](docs/hints.md) run.
* Static layout initialization covers more cases than proof padding. The
  proof runner rejects unsupported layouts, additional builtin declarations
  and noncanonical end loops.
* The contract experiments exercise a restricted host. Blockifier's transaction
  rules, full resource accounting, arbitrary nested calls, SNOS generation,
  persistence and consensus remain outside this library.
* The optional `-DCVM_USE_INT128` build uses a compiler extension for widening
  products. Report its results separately. Changing flags refreshes objects.
  `make sanitize` runs the native C test binaries in a separate invocation.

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

## Reproducible benchmarks

See [the measurement guide](bench/MEASURING.md) for the single-CPU suite,
full and load-excluded timings, cache policies, native flags, optional
profiles and corpus checks. For the Lean checks, first run
`git submodule update --init --recursive` and `lake exe cache get` in the
checkout of cairo-vm-lean.

## Faster signature arithmetic

Bind the optional tables of [ec.h](include/ec.h) with `cvm_use_curve` to speed up
EC_OP, field square roots and ECDSA validation of public inputs. See the
[comparison with Perseverance](bench/perseverance/README.md).

## BLAKE2s

[blake.h](include/blake.h) hashes felts as Starknet does, without the VM: one
message, pairs such as a trie level, or many messages of any lengths. Build
with `-DCVM_USE_SIMD` and a vector target to run 4, 8 or 16 messages at once.
The BLAKE2s instruction uses the same compression. See [the
measurements](bench/perseverance/README.md#hashes).

## Byte hashes and SHA syscalls

[digest.h](include/digest.h) provides unkeyed BLAKE3-256, SHA3-256 and
variable-output SHAKE128 and SHAKE256 for host byte buffers. They add no
Cairo instructions or syscalls. Existing SHA-256 and SHA-512 syscalls take
a chaining state and one message block per invocation. For SHA-256, each
state and message word must fit in 32 bits.

See the [paired benchmarks and correctness checks](bench/crypto/README.md)
for build flags, test vectors and the limits of the measurements.
