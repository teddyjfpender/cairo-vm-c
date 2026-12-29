# Cairo 0 programs, traces and the parts of the VM

This page is about everything below [contract calls](host.md): running a CairoZero
program without hints, exporting its trace and memory, Cairo PIEs, padded proof
traces, and using the VM's own functions. A contract needs none of it. Run the
commands from the root of the repository, with Python 3.11 or later.

```sh
make -j4 all cli example
# 4 steps, output 0x2a
python3 -B tools/run.py bench/output.json --trace build/demo.trace --memory build/demo.memory
```

[examples/basic.c](../examples/basic.c) embeds the static library. The JSON
driver accepts hint-free CairoZero programs. It rejects source hints and
checks the final state before exporting little-endian trace and memory
records. For compiled Cairo 1 programs outside of a contract call see the
[contract harness](../bench/contracts/README.md).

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
build/cairo-vm-c --proof --no-padding --public < bench/proof_stwo.json
```

The reader accepts ASCII JSON up to 16 MiB and one million program words.
It requires the compiler's exact hexadecimal prime, hexadecimal data, an
empty hint object and unescaped names for interpreted fields. It rejects
duplicate execution fields and limits nesting in ignored metadata. It uses
the base instruction profile, except with `--no-padding`. Default layouts are
`all_cairo` for execution, `plain` for proofs and `all_cairo_stwo` for proofs
without padding. Use `--steps` to change the 100,000-step default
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
[padding theorem](../tools/lean_runner.lean) establishes the least adequate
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

[The proof runner](../include/proof.h) handles hint-free CairoZero programs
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

## Proof runs without padding

```sh
python3 -B tools/run.py bench/proof_stwo.json --proof --no-padding \
    --trace build/stwo.trace --memory build/stwo.memory --air-public build/stwo.json
build/cairo-vm-c --proof --no-padding --public < bench/proof_stwo.json > build/public.json
make example      # examples/unpadded.c, from a program to rows and public cells
```

This is the path of STWO: one row for each instruction, taken before it runs, and
the end step as the last row. [proof.h](../include/proof.h) has the rules for
`cvm_proof_unpadded` and `cvm_proof_public`: who owns which memory, how large it
has to be, all errors, and repeated runs. [The example](../examples/unpadded.c)
needs nothing else. What a prover needs beyond this is in [proof-mode.md](proof-mode.md).

* **Programs** are CairoZero without hints, compiled with `--proof_mode`. The layout is
  `all_cairo_stwo`, the default, or `stwo_no_ecop`. BLAKE2s and QM31 instructions run.
* **Outputs that no instruction read** are computed and written at the end. Every
  instance is then complete.
* **Two sizes.** `cvm_size` is what a segment holds. `sizes` is what cairo-vm reserves:
  2^k instances of a used builtin, at least 16. The adapter of STWO reserves cells itself,
  so it wants the first. `cvm_ranges` with `sizes` gives the addresses in the files of
  cairo-vm.
* **A failed run** leaves no steps and no sizes, so no public cells and no addresses come of
  it. The commands write nothing if the run fails. `--memory` and `--public` write nothing
  either if a pointer in the memory has no final address. Check the exit code all the same.
* **`--steps`** also sets how many cells each builtin segment may have, filled outputs
  included. So give more than the number of rows if a program uses many builtins.
* **The public input** is that of cairo-vm without `rc_min` and `rc_max`, which count only
  for padding. A hole in the output is a public cell with the value `null`, as there.

`make check` compares every row with a plain CPU that gets the builtin cells as data, and
every builtin cell with the Python references. `make check-proof-rust` compares rows, cells,
segment sizes and public cells with cairo-vm, before and after relocation. CI runs both.

| Fixture | Rows | What it has |
| --- | ---: | --- |
| `proof_stwo` | 300 | All nine builtins, 30 outputs that nobody reads. Also with 4, 16 and 200 hashes instead of 17 |
| `proof_no_ecop` | 269 | All eight builtins of `stwo_no_ecop`, 57 outputs that nobody reads. It runs in both layouts |
| `proof_blake` | 47 | Both BLAKE2s instructions. The public digest is that of Python's hashlib |
| `proof_qm31` | 40 | Sum, product, difference and quotient, and a constant |
| `proof_elsewhere` | 11 | A program that writes an instruction and calls it, and a hole in the output |

The five programs above run too, without padding. To recompile, use the command above.
The compiler knows neither BLAKE2s nor QM31, so these instructions stand there as data.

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
   use `cvm_worker_call` of `engine.h` instead: see [docs/host.md](host.md).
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
operand. The next iteration resumes at exactly that instruction. A run that
records its registers uses the same groups and gets a row for every step
([how](loop.md#rows-of-steps-that-run-together)). The assigned path stays separate.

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
input aliases against C. [The arithmetic proofs](../tools/lean_residue.lean)
cover carry identities and reduction bounds. The register constraints
and emitted machine instructions remain in the trusted implementation.

## Faster signature arithmetic

Bind the optional tables of [ec.h](../include/ec.h) with `cvm_use_curve` to speed up
EC_OP, field square roots and ECDSA validation of public inputs. See the
[comparison with Perseverance](../bench/perseverance/README.md).

## Independent Pedersen pairs

For public inputs, pass a contiguous array of `2 * count` canonical words
to `cvm_engine_pedersen_many(engine, out, pairs, count)`. Output word `i`
hashes words `2*i` and `2*i+1`. Either provide a separate output array or
use exactly `out == pairs` for in-place compaction. Other overlap is
unsupported. A live engine is required. Zero pairs succeed. The function
checks all input words and the size before the first write. An invalid
word anywhere in the span fails the entire request.

The lower-level `cvm_pedersen_many(out, pairs, count, table)` accepts a
null table for scalar evaluation. With `CVM_USE_INT128` and a table,
up to 16 independent pairs share one field inversion. A singular case or
a failed group falls back to complete scalar addition before committing
that group. The VM uses the same kernel for eligible builtin rows. A
hash chain still has to complete each link before consuming the next.

## Independent Poseidon permutations

For contiguous canonical rows of three felts, call
`cvm_poseidon_many(states, count)`. It validates the whole span before
writing, returns 1 on success and accepts zero rows. The caller supplies
storage for every row. Independent inputs may be packed in any order.
Consecutive rounds of a sponge still depend on the preceding output.

`cvm_poseidon_width()` reports 8 on the wide path and 1 otherwise. A
native build with `CVM_USE_SIMD`, `CVM_USE_INT128` and AVX-512 IFMA uses
the wide kernel. For a generic Linux x86-64 executable, use
`-O3 -DCVM_USE_INT128 -DCVM_DISPATCH_IFMA` with GCC 12+ or Clang 14+.
This confines IFMA instructions to target-specific functions. A runtime
CPU and OS feature check controls entry. Rust enables this dispatch on
Linux x86-64. Other machines and unsupported compilers keep the independent
scalar path. With `CVM_DISPATCH_IFMA` alone, `CVM_NO_ASM` disables the
optional kernel. Explicit native SIMD builds still require the selected
instruction set. Use the default C89 build for the portable reference.

## BLAKE2s

[blake.h](../include/blake.h) hashes felts as Starknet does, without the VM: one
message, pairs such as a trie level, or many messages of any lengths. Build
with `-DCVM_USE_SIMD` and a vector target to run 4, 8 or 16 messages at once.
The BLAKE2s instruction uses the same compression. See [the
measurements](../bench/perseverance/README.md#hashes).

## Byte hashes and SHA syscalls

[digest.h](../include/digest.h) provides unkeyed BLAKE3-256, SHA3-256 and
variable-output SHAKE128 and SHAKE256 for host byte buffers. They add no
Cairo instructions or syscalls. Existing SHA-256 and SHA-512 syscalls take
a chaining state and one message block per invocation. For SHA-256, each
state and message word must fit in 32 bits.

See the [paired benchmarks and correctness checks](../bench/crypto/README.md)
for build flags, test vectors and the limits of the measurements.

## Limits

* Fixed-capacity segments, host-width offsets and bounded scratch storage.
  Unsupported operations and exhausted buffers return errors. There is no
  general-purpose CairoZero Python hint interpreter. [All hints of contracts](hints.md) run.
* Static layout initialization covers more cases than proof padding. The
  proof runner rejects unsupported layouts, additional builtin declarations
  and noncanonical end loops.
* Contract calls have [an interface of their own](host.md). Blockifier's transaction
  rules, SNOS generation, persistence and consensus remain outside this library.
* The optional `-DCVM_USE_INT128` build uses a compiler extension for widening
  products. Report its results separately. Changing flags refreshes objects.
  `make sanitize` runs the native C test binaries in a separate invocation.
