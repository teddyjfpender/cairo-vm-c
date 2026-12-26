# Prefetching public Pedersen windows

[The inversion results](inversion.md) predate this change. Both versions
below already use batched field division and native component arithmetic.

Previously each point addition waited for its table entry. The native
kernel now decodes the signed digits first, asks the CPU to prefetch the
selected entries, then adds the points in the same order. A signed
one-based index preserves the sign even for the first entry. A nonzero
full digit lies in 1..ROW_LEN after reflection. The unsigned tail plus
carry lies in 0..TAIL_LEN. Skipping zeros therefore leaves at most one
in-bounds lookup per row. The table size and fallback formulas are unchanged.
The lookup pattern depends on public operands.

## Paired measurements

Shared AMD EPYC 9V74, logical CPU 6, 26 December 2026. Each compiler ran
21 alternating before/after pairs at the default 11-bit width. Each process
ran `bench/arithmetic.c` with `4000 1`, generating the same 4,000 distinct
input pairs. Times are median process CPU nanoseconds per call, excluding
input generation and table setup. Ratios are medians of paired before/after
times. Wins count faster candidate batches.

| Compiler | Operation | Before ns | After ns | Ratio | Wins |
| --- | --- | ---: | ---: | ---: | ---: |
| Clang 19.1.7 | Full width | 13,165.25 | 9,650.75 | 1.35× | 21/21 |
| Clang 19.1.7 | Both components | 14,178.00 | 10,181.00 | 1.33× | 21/21 |
| Clang 19.1.7 | 64-bit inputs | 3,861.25 | 3,326.50 | 1.12× | 19/21 |
| Clang 19.1.7 | Division control | 1,067.75 | 1,091.25 | 1.00× | 9/21 |
| GCC 14.2 | Full width | 14,804.50 | 10,850.50 | 1.37× | 19/21 |
| GCC 14.2 | Both components | 15,204.50 | 11,624.50 | 1.32× | 21/21 |
| GCC 14.2 | 64-bit inputs | 4,298.50 | 3,674.50 | 1.17× | 21/21 |
| GCC 14.2 | Division control | 1,208.00 | 1,218.50 | 1.00× | 7/21 |

The component test computes both points from scratch and combines them.
It excludes cache lookup. The two full-width paths
returned the same low-limb checksum `787cad1fd8d954b1` across all 84 runs.
The 64-bit checksum was `dbb490bb79f9d138`.

For a separate Clang comparison on CPU 7, both C builds used the same
512-pair cache and 128-transaction workloads. Across 25 alternating pairs
the median paired CPU speedup was 1.109× for linked payments (22 wins),
1.035× for eight routes (22 wins) and 1.020× for one route (21 wins).
With the larger component cache, eight routes improved only 1.006× in
21 pairs (12 wins). The workload driver checked identical receipt and
state digests. These measurements isolate this C change.

## Reproduction and checks

From `cairo-vm-c/`, use each `src/curve.c` blob with the same remaining
sources. Alternate the binary order on one core, starting with the baseline.

```sh
set -eu
dir=$(mktemp -d)
git cat-file blob b426b1b9d776f582b380ce9a943c6128c7ac5ba0 > "$dir/before.c"
git cat-file blob 9e0751134f8c06e91db4b046542726a2b033cef0 > "$dir/after.c"
for cc in clang-19 gcc; do
    for side in before after; do
        "$cc" -O3 -march=native -DCVM_USE_INT128 -std=c89 -pedantic-errors \
          -Wall -Wextra -Werror -Iinclude -Isrc bench/arithmetic.c \
          src/felt.c src/poseidon.c "$dir/$side.c" -o "$dir/$side"
    done
    for n in $(seq 0 20); do
        order="before after"
        if [ $((n % 2)) = 1 ]; then order="after before"; fi
        for side in $order; do
            taskset -c 6 "$dir/$side" 4000 1 > "$dir/$cc-$n-$side.txt"
        done
    done
done
printf '%s\n' "$dir"
```

Both compilers passed `tests/curve.py` at all seven native window widths
from 8 through 14, including the independent affine checks, carry cases
and 248 sparse right operands. The portable build also passed. GCC ran
three 3,000-call batches per width at `-O2 -g -march=native -DCVM_USE_INT128`
with ASan and UBSan, with matching checksums across widths. Leak detection
was disabled because the sandbox uses ptrace.
