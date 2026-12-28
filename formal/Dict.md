# Cairo 1 dictionary accesses

An entry consumes the dictionary. Finalizing that entry consumes its handle and returns the dictionary. A read also occupies a row, writing back the value read. For a droppable value type with a zero default, the entry destructor finalizes to zero and the resulting dictionary is destructed by squashing. Thus an abandoned entry can have a legal compiler-inserted close. The accepted histories require exactly one close per open and no further mutation after squash.

## Source correspondence

The C interface in [hints.h](../include/hints.h) has the hints of every Cairo 1 compiler. These are the reference points for the single-cell felt profile. The matching operations were also checked against [Cairo 2.22.0](https://github.com/starkware-libs/cairo/tree/v2.22.0).

| Boundary | Rule used here |
| --- | --- |
| [Corelib ownership and destructors](https://github.com/starkware-libs/cairo/blob/v2.19.0/corelib/src/dict.cairo#L150-L243) | `entry` and `finalize` form a linear pair. Destructors in the supported profile finalize with the default and squash. |
| [Entry lowering](https://github.com/starkware-libs/cairo/blob/v2.19.0/crates/cairo-lang-sierra-to-casm/src/invocations/felt252_dict.rs#L727-L763) | Access number `i` occupies cells `3*i + {0,1,2}` for key, old, new. The handle points past the triple. The update hint runs before the assertion filling or checking the new cell. |
| [Squash lowering](https://github.com/starkware-libs/cairo/blob/v2.19.0/crates/cairo-lang-sierra-to-casm/src/invocations/felt252_dict.rs#L387-L631) | Group by strictly increasing key. The first old value must be zero. Positive index gaps encoded as `delta - 1` and the previous new value constrain the next old cell. The loop accounts for the full row count. |
| [Runner hints](https://github.com/starkware-libs/cairo/blob/v2.19.0/crates/cairo-lang-runner/src/casm_run/mod.rs#L2052-L2180) | The tracker supplies old values and the squash scope supplies ordered access indices. The largest key determines whether a 128-bit comparison suffices. Empty dictionaries bypass the nonempty initialization hint. |

[Dict.qnt](Dict.qnt) separates open handles from completed rows. It lets the witness propose old words and arbitrary next indices. The cursor only checks local order, chaining, bounds and count. The invariant independently checks exact coverage, successful closure and equivalence to chronological replay. The model uses one dictionary, keys 0 and 1, values 0 through 2 and at most four accesses. An access is an entry, or a read or write by the hints of the compilers before 1.0.0-rc0, which fill a row without an open handle. Rejection is a failed source or squash history. The dictionary functions of `internal.h` only propose witnesses, even for histories that cannot pass the full Cairo checks.

[Dict.lean](Dict.lean) uses naturals for canonical keys, indices and values. `closed_once` and `sealed_sound` prove the exact token sequence and chronological execution for a sealed history with arbitrary proposed old values. `squash_iff_execution` connects each key's continuity chain to the direct read/write semantics. Given valid key reads, strict lexicographic order and the correct total count, `cursor_complete` and `per_key` prove exact coverage in each key's original order. These are semantic obligations for a single dictionary. They do not establish compiler correctness, CASM range-check arithmetic, arena ownership across dictionaries, termination or refinement of compiled C pointers. No new axioms are used.

## Optimizing the C witness

[dict.c](../src/dict.c) reads positive segments directly only after the last key offset is checked against both host overflow and the used extent. Every key still needs a felt tag. Program and temporary segments retain the generic reader. `key_span` proves the intermediate address bounds. Equal keys have increasing original indices, so nondecreasing inputs need no sorting (`skip_sort`). For unordered byte keys with at least 128 rows, the implementation counts occurrences, computes bucket starts and writes records in original order. `partition`, `scatter_bound` and `count_sort` justify that stable layout and its index bounds. `unique_order` shows that every sorted permutation gives exactly the same cursor. Other inputs retain the prior heapsort.

The byte path uses 256 stack counters and the two preallocated workspaces. It overwrites the active array only after both outputs pass the atomic hint commit. A rejected replacement therefore preserves the previous cursor. [The native test](dict.c) compares each output with an independent qsort of indices for all 1,092 nonempty ternary lists through length six and 29 larger cases. It checks the 127/128 threshold, high-limb outliers, alias conflicts, failed publication mid-cursor, holes, limit and overflow failures, a split program segment, and a temporary span before and after relocation. It also runs every history of up to four accesses of the model, in which entries, old reads and old writes mix, and checks each proposed value against a plain array and the rows against the squash rule.

## Source-level checks

[The VeriFast entry](source/dict_verifast.c) includes the same [byte-key sort kernel](../src/dict_bins.h) as the interpreter. Under the LP64 separation contracts, this covers arbitrary positive input lengths, a disjoint writable output workspace of that length, an initially zero count table, and byte keys with three zero upper limbs. The containing VM owns these buffers. The kernel uses each row's input position as its original index.

- `dict_prepare` computes the first occupied key and the histogram obtained by incrementing the corresponding bin for every input row. The source proof establishes the exact sum, with overflow checks.
- `dict_distribute` takes that histogram and the same rows across a successful VM publication. It proves the exclusive prefix sums, the bound on every subsequent bin increment, and the exact updates to all four limbs and the access index. Each store targets the next unfilled position in its key's bucket. The representation allows uninitialized output storage.
- [DictScatter.lean](DictScatter.lean) transcribes the list operations of the VeriFast contracts. Starting with zero counts, `histogram_count` and `rank` give the exact bin and destination after every prefix. `exact_output` fixes all four limbs and the index, for arbitrary prior contents of equal-length scratch space. `chronological` then reads the original key, old and new words through those indices. For byte keys, `CDictScatter.squash_iff_execution` proves zero-seeded validation of the resulting groups against a proposed final dictionary succeeds exactly when chronological execution gives that dictionary. The transcription from VeriFast to Lean and the connection to actual CASM reads remain manual.

[The CBMC harness](source/dict_cbmc.c) includes the actual dictionary implementation and links the VM memory and felt sources. The checks assume the following bounded contexts.

| Function | Checked executions |
| --- | --- |
| `check_compare` | All canonical felt pairs and 64-bit index pairs compared with an independent low-to-high comparator |
| `check_order` | Four-row heapsort over four relative key classes including every tie pattern, checking original-index membership and strict order |
| `check_cursor` | A sorted two-row window, both valid positions and the exhausted position, every cursor operation, arbitrary canonical keys and indices, fresh and conflicting output cells. Includes rejection without cursor advancement |
| `check_entry` | One initialization and update, the CASM key and new-value writes, and a subsequent initialization. The starting tracker is empty or contains that same key. Keys and values are symbolic canonical felts |
| `check_old_hints` | One `Felt252DictWrite` and one `Felt252DictRead`, the hints of the compilers before 1.0.0-rc0. The tree is empty or holds one key, with or without room for another. Any keys, any old value, a felt or a pointer as the new value, and result cells that are free or taken. An unknown key reads as zero and stays unknown |

Lookup keeps the last keys that it found. These checks begin with any memory of that kind, as long as each place names a node of the dictionary that it belongs to. Each operation gives what the tree says and keeps that rule. So they hold after any number of operations on trees of that size. There are two dictionaries: one with one key, one with up to two.

| Function | Checked executions |
| --- | --- |
| `check_remembered` | A lookup of any key in either dictionary, whatever is remembered. The same key in the other one is not found by mistake |
| `check_remembered_write` | A write of any key into the larger dictionary, new or known, with or without room, also one that turns the tree. Then a lookup of any key in either |
| `check_remembered_reset` | A reset forgets all of it, also when a new dictionary takes the same nodes |

[The driver](source/dict.py) plants five faults in this memory that have to be rejected.

The source checks do not prove the entire VM wrapper, allocation, arbitrary AVL rotations, general heapsort, the equivalence of the two proof languages, or compiled CASM ownership checking. The source-language token discipline remains a separate theorem. In particular a raw update hint alone does not enforce linear ownership. The CBMC driver uses the portable carry configuration and runs with unsigned and signed overflow, pointer, bounds and unwinding checks. Only `check_remembered_write` turns a tree, one of three keys. The others insert at the root or right below it.

Two mutation controls were run on separate scratch copies. Removing the counter increment in `dict_slot` broke its VeriFast postcondition. Returning the raw index difference instead of the difference minus one in what is now `cvm_squash_delta` produced a CBMC counterexample to the output assertion in `check_cursor`.

## Run it

```sh
make check-source-dict    # VeriFast and CBMC
make check-formal-lean    # Dict.lean and DictScatter.lean, with the other theorems
make check-quint          # the model, and the comparison with an independent sort
```

The speed comparison below was made in the repository where this code was written:

```sh
git show 145f5e062e90846724f171cc9437d8e52f79c3dd:cairo-vm-c/src/dict.c > build/dict-base.c
cc -std=c89 -pedantic-errors -Wall -Wextra -Werror -O3 -fPIC -Iinclude -Isrc formal/dict.c build/dict-base.c build/libcvm.a -o build/dict-base
cc -std=c89 -pedantic-errors -Wall -Wextra -Werror -O3 -fPIC -Iinclude -Isrc formal/dict.c src/dict.c build/libcvm.a -o build/dict-new
./build/dict-base
./build/dict-new
```

The two executables use the same library for everything except the dictionary implementation. This comparison isolates the cost of initializing the squash cursor. Each sample measures the mean process CPU time for 400 initializations of 4,096 preloaded rows, after a warm-up, with identical idempotent output writes. It excludes entry generation, CASM checks and traversal. The paired ratios below use 11 alternating pairs on a shared AMD EPYC 9V74 host with GCC 14.2 at `-O3`. The two fallback cases varied substantially between pairs. These medians were remeasured with the source-verified bucket kernel in `c9806ba`. No block throughput claim follows from this measurement.

| Key order | #232 median µs | New median µs | Median paired speedup |
| --- | ---: | ---: | ---: |
| All equal | 263.115 | 10.970 | 25.43× |
| Nondecreasing from 2^128, each key twice | 256.990 | 10.703 | 23.82× |
| Shuffled byte keys | 378.120 | 17.192 | 23.16× |
| Shuffled wide keys | 341.190 | 307.565 | 1.08× |
| Descending | 290.817 | 262.040 | 1.10× |

```sh
python3 - <<'PY'
from statistics import median
from subprocess import check_output
pairs = []
for i in range(11):
    pair = {}
    for name in (['base', 'new'] if i % 2 == 0 else ['new', 'base']):
        out = check_output(['taskset', '-c', '7', 'build/dict-' + name, '--bench', '400'], text=True)
        pair[name] = {s[0]: float(s[1]) for s in map(str.split, out.splitlines())}
    pairs.append(pair)
for mode in pairs[0]['base']:
    print(mode, *(median(p[b][mode] for p in pairs) for b in ['base', 'new']),
          median(p['base'][mode] / p['new'][mode] for p in pairs))
PY
```


A separate 31-pair check of the shuffled byte case used 4,800 warmed initializations per sample and the earlier fast implementation at `f0ef06a`. The paired ratio was 1.006× (median times 20.002 and 19.118 µs). This is consistent with retained performance on that input. An earlier variant that stored each zero upper limb separately was slower in this check. The final variant keeps the four limb reads together, enabling GCC to emit vector loads and stores.
