# Checking execution order in the C VM

The layer matters. In Cairo, assigning a different value to an occupied
cell is an error. Updating a dictionary appends an access record in fresh
memory. Reverting a Starknet call restores the host's storage and visible
outputs. It never erases instructions from a Cairo execution trace.

| Boundary | What to check before keeping an optimization | Executable evidence |
| --- | --- | --- |
| [Segmented memory](Memory.qnt) | Equal writes are idempotent. Translate both addresses and stored pointers before checking collisions. Stop a fused copy before any observable instruction boundary. | [Lean Store proofs](Memory.lean), [C prefix tests](memory.c) and [trace replay](memory.py) |
| [Cairo 1 felt dictionary](Dict.md) | A sealed history closes each entry exactly once. Squash covers every access in key order and preserves chronological order for ties. | [Cursor model](Dict.qnt), [ownership and sort proofs](Dict.lean), [independent C sort comparison](dict.c) |
| [Starknet call host](Calls.md) | A failed subtree drops its storage effects, events and L1 messages. Gas spent remains spent. A caller can catch the failure. | [Nested calls](Calls.qnt), [undo and exit proofs](Calls.lean), [Quint traces compiled to CASM](calls.py) |
| [Cairo 2.19.0 u64_safe_divmod](Hints.md) | Arbitrary quotient and remainder proposals can pass only if they are correct. The same holds after replacing the honest witness generator. | [Attacker choices](Hints.qnt), [typed CASM projection and image](Hints.lean), [native injections](hints.c) |

The dictionary model includes reads, explicit finalization and the supported
zero-default destructor. The C tracker generates witnesses. Cairo's ownership
rules and squash checks enforce the stronger contract. The call model extends
Perseverance #1181
for the 0.14.4 Sierra execution phase. Its C implementation is opt-in via
`route_execute_effects` in the benchmark host. It does not cover admission,
fees or all syscalls. Each linked note gives the source mapping and limits.

## Run the checks

Use the repository's [Lean pin](../lean-toolchain), Python 3.10+,
Node with Quint 0.35.1, and an LP64 C89 toolchain. Run from `cairo-vm-c/`.
Set `LEAN` and `QUINT` to executable names on PATH or absolute paths.
[Source checks and proof boundaries](source/README.md) describe the
additional VeriFast, CBMC and Z3 dependencies and the required inputs.

```sh
npm install --prefix "$PWD/build/quint" @informalsystems/quint@0.35.1
export PATH="$PWD/build/quint/node_modules/.bin:$PATH"
make -j4 check check-formal check-heap check-bindings
# Symbolic checking, tested with JDK 21 and Apalache 0.62.4
JAVA_TOOL_OPTIONS="-Xmx1500m -XX:ActiveProcessorCount=2" make verify-quint
make check-source
# Or run all the above checks after setup
JAVA_TOOL_OPTIONS="-Xmx1500m -XX:ActiveProcessorCount=2" make check-assurance
```

`check` includes native memory and dictionary regressions without Lean or
Quint. `check-formal` compiles the actual Store (`CairoVM/Memory/Store.lean` in cairo-vm-lean)
and its two dependencies, regenerates the memory oracle and hint image, and
[checks every named theorem](audit.py) with warnings as errors. It is
independent of the full repository build and upstream submodules.
`check-heap` needs GNU ld on Linux and `check-bindings` needs Rust.

| Model | Directed Quint tests | Apalache bound in transitions | Additional observations in C |
| --- | ---: | ---: | --- |
| Memory | 3 | 3 | 128 ITF traces, 1,090 operations, 12,288 Lean comparisons |
| [Rule flattening](Rules.qnt) | 4 | 3 | 3,000 rule graphs and two arbitrary LP64 rows in CBMC |
| Dictionary | 14 | 8 | 1,092 short key lists and 29 boundary cases |
| Calls | 13 | 4 | 13 directed and 61 completed random traces plus four negative controls, each run twice |
| Hints | 4 | 5 | 61,440 proposals per engine, boundaries and four deliberately weakened programs |

Quint also simulates 1,000 traces per model at up to 24 transitions with
the TypeScript backend and seed 222. Override with `FORMAL_SAMPLES`.
Symbolic checks quantify over the finite choices at the listed depths.
Five transitions cover proposal and all four checks in the hint model.
Longer scenarios such as the caught grandchild are directed tests. Neither
sampling nor bounded checking proves unbounded execution.

The audit checks 61 named results, including [transfer and undo](Move.lean), [sorted dictionary replay](DictScatter.lean)
and [nested journal restoration](Journal.lean). `CvmHint.image_exact` is axiom-free.
`CMemory.chain`, `CMemory.walk_exact`, `CMemory.walk_row` and
`CDict.closed_once` use only `propext`. The others use a subset of
`propext`, `Classical.choice` and `Quot.sound`. The [source checks](source/README.md)
establish C contracts. The [strict copy refinement](../tools/lean_repeat_refinement.lean)
additionally relates a parsed C loop to the registered CPU. The other
contract translations, all caller obligations and the link to complete
CPU, runner and AIR semantics remain open.

## Temporary memory and write-once behavior

The [optional C interface](../include/temporary.h) implements the total,
pointer-only case of Rules and Transfer (`CairoVM/Memory/Relocation.lean` in cairo-vm-lean).
Compare the [pinned Rust relocation loop](https://github.com/starkware-libs/cairo-vm/blob/9a6db011e52ccc4d21ffaad391cb6bd0e61bf1fb/vm/src/vm/vm_memory/memory.rs#L391-L450).
The runner continues to use ordinary segments unless the caller opts in.

1. Call `cvm_temp_reserve` once with the capacities for segments −1, −2,
   and so on. Execution uses raw segmented coordinates. No rule is active yet.
2. After execution, call `cvm_temp_finish` with one destination for each
   source at offset zero. Chains must end at a positive ordinary mutable
   segment. Program, builtin and arena metadata targets, retained negative
   segments, integer destinations and mid-run rules are outside this API.
3. [The transfer](../src/temporary.c) flattens chains with path compression,
   bounds even the one-past-end increment and preflights permanent pointers.
   It skips holes and records only newly installed cells while moving the
   temporary segments in reverse order. Aliased values may coincide after
   translation. On a conflict it restores cells and used extents in reverse.
   The caller can retry. Permanent pointers change only on success.
4. Finalize or export after success. Code and trace PCs must be permanent.
   Only memory moves. Do not resume with stale handles. Reset reopens the
   reserved segments. The transfer needs no allocation after setup.

Preflight records the first and last permanent segments containing a
negative pointer. A successful move only installs translated pointers in
holes. The commit pass can therefore skip every segment outside that
interval, including all permanent memory if no pointer needs fixing.
`CMemory.span_covers` proves inclusion for arbitrary ordered hits and
`skip_rescan` proves equality with a full patch for every occupied cell
under that preflight and insertion contract.

`CMemory.chain` accounts for a link offset. For host-valid translated
bindings, `compatible_iff` gives the exact pairwise acceptance condition in
Quint. `graph`, `conflicting_alias` and `reorder` determine the final read
view and exclude conflicting aliases regardless of scan order. The first
diagnostic can depend on order. For any terminating raw walk, `walk_exact` proves
agreement with the flattened table under local link equations.
`walk_row` applies this to both the cell key and its stored pointer.
[The chain tests](chains.py) separately exercise flattening on eight-segment
graphs, including 2,206 cycles and 600 conflicts. The Lean oracle enumerates
six cells with four choices and three mappings. C uses an extra hop on the
same cases and checks every cell and extent, including 9,324 rejected moves.

## Faster copies and export

For identical supported `ASSERT_EQ` copies, an immediate or a fixed FP
operand stays constant. With AP[-1], the previous result is the next input.
`CMemory.snapshot` proves that reading once and filling the destination
prefix has the same Store result as rereading for every step. It includes
pointers and failure results. [The class plan](../src/hints.c) selects runs
of at least four copies only if the hint counters agree across the span.
`CMemory.repeat_guard` uses their monotonicity to show that [the dispatch
limit](../src/cpu.c) cannot skip a hint, exceed the budget or step through
a halt PC. An immediate is data. A halt inside that data is never visited.
The shared [append helper](../src/specialize.h) checks the dummy operand,
operand availability, capacity and freshness. Traced runs retain single steps.

[Export](../src/relocate.c) walks the program image and the segment suffix
directly, skips holes and passes scratch values to the sink. `CMemory.suffix`
proves the offset and host bounds under a checked segment layout. Native
tests compare all cells and registers across 210 direct copy prefixes and
[test the hinted path](../tests/quick.py) at stops, hints, gaps and faults.

See [measurements and reproduction](Measurements.md) for the time spent in
each operation and the separate 100-block comparison.
