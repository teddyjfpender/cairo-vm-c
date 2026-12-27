# Temporary memory, copies and export

What the memory proofs are about, and why each shortcut in the C code is allowed.
The theorems named `CMemory` and `CMove` are in [Memory.lean](Memory.lean) and
[Move.lean](Move.lean). They need the private Lean model: `make check-formal-store`.
The bounded checks of the C code are public: `make check-source-memory` and
`make check-source-copy`, with the exact bounds in [source/README.md](source/README.md).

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
operand availability, capacity and freshness. Traced runs take the same groups.

[Export](../src/relocate.c) walks the program image and the segment suffix
directly, skips holes and passes scratch values to the sink. `CMemory.suffix`
proves the offset and host bounds under a checked segment layout. Native
tests compare all cells and registers across 210 direct copy prefixes and
[test the hinted path](../tests/quick.py) at stops, hints, gaps and faults.

See [measurements and reproduction](Measurements.md) for the time spent in
each operation and the separate 100-block comparison.
