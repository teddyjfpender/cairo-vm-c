# Memory metering during block execution

On the authenticated 100-block replay, the metered worker accounted for
99.79% of completed steps in the interpreter. This left **485.21× fewer
register rows** for the separate memory-access scan. The number of
executed steps and the scope of the memory-hole charge stayed the same.

| Revision | Direct | Rows passed to the scanner | Sum |
| --- | ---: | ---: | ---: |
| `8371ea8` | 0 | 3,723,042 | 3,723,042 |
| `e44776f` | 3,715,369 | 7,673 | 3,723,042 |

The [instrumentation](meter_rows.c) wraps the two internal VM functions
at link time. Counts include successful steps on reverted paths and the
separate rows that complete syscall cuts. Both runs used the same verified
serial input for heights 20,061,000–20,061,099. All 374 receipts and state
changes matched the saved reference with times removed. The ratios here
measure work distribution only. Use uninstrumented binaries for timing.

## Why the shortcut is safe on the tested paths

The fast path marks an access only after the corresponding instruction
succeeds. An append marks its fresh cell and its resolved inputs, including
the destination read by inverse deduction. A repeated copy marks only
the completed prefix. Indirect operations mark the stack pointer, the stack
destination and the pointed-to cell. The initial program and builtin
segments keep their previous treatment. Counts for non-stack segments
increase only on the first touch. Existing capacity guards bound every
mark, including the prefix that ends just before a trap.

The VM retains register rows for ordinary fallback steps. Their relative
order is unchanged. The syscall continuation adds its row after those
rows. Traced and checked workers still record every completed step.
[The differential tests](../tests/steps.c) compare marks, segment counts,
holes, registers, memory, limits and errors against single steps over
budget cuts, branches, aliases, missing cells and indirect ranges.
[The fault tests](../tests/faults.py) delete individual marks and shorten
a completed range to check that these mistakes are detected.

## Reproduce the counts

Use the [archive setup](../blockifier/oracle/window.md) with the public
fee helper. Set `ORACLE` and `FEES` to absolute paths. On Linux with GCC
and GNU ld, run the following from the repository root in a fresh tree.
The extra flags only affect the instrumented examples.

```sh
set -eu
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
here=$PWD
work=$(mktemp -d)
make -j3 all build/meter.so build/routes.so build/frame.so build/block.so build/window-clock.so build/window-meter.so
for rev in 8371ea8 e44776f
do
    git worktree add --detach "$work/$rev" "$rev"
    (
        cd "$work/$rev"
        set --
        wrap=-Wl,--wrap=cvm_touch_rows
        if [ "$rev" = 8371ea8 ]; then
            set -- -DMETER_BASELINE
        else
            wrap="$wrap",--wrap=cvm_meter_hinted
        fi
        cc -std=c89 -O2 "$@" -Iinclude -Isrc -c "$here/bench/meter_rows.c" -o rows.o
        cargo rustc --release --locked --manifest-path blockifier/rust/Cargo.toml \
            --example window -- -C link-arg="$PWD/rows.o" -C link-arg="$wrap"
    )
    python3 -B blockifier/oracle/window.py "$ORACLE" "$FEES" \
        "$work/$rev/blockifier/rust/target/release/examples/window" --workers 1 --rounds 1
done
```
