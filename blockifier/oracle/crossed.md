# Blockifier and VM changes measured separately

The goal is to double each of the four [published](speed.md) ratios from
`7b42d2b` and exceed 8× on their arithmetic mean. Neither goal passed.
The measurements below use real in-memory block execution against the
Perseverance fork. The two lengths overlap, so they cover 200 distinct
modern blocks. The historical extension through block 182 is separate.

**Read this first.** The VM revisions `6f1c0d5`, `0acd5dc` and `06d5b0a` are steps of
[pull request 36](https://github.com/teddyjfpender/cairo-vm-c/pull/36) and not the VM of
this tree. With the VM of this tree only the columns "Fresh before" and "Blockifier only"
were measured, and there the host changes of this round gained nothing on average.

## Four builds

The table gives the Rust median divided by the C median for each build.
Times in the last two columns are the medians with both revisions enabled.
Each cell uses three fresh traversals of the entire window.

| Blocks | Workers | Prior Rust/C | Fresh before | Blockifier only | VM only | Both | C ms | Rust ms |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 1 | 4.723× | 4.487× | 4.413× | 4.656× | 4.791× | 355.66 | 1703.92 |
| 100 | 4 | 5.042× | 4.869× | 5.021× | 5.260× | 4.904× | 361.75 | 1774.11 |
| 200 | 1 | 4.596× | 4.756× | 4.554× | 4.580× | 4.771× | 584.24 | 2787.54 |
| 200 | 4 | 5.079× | 4.724× | 4.690× | 5.351× | 5.433× | 530.40 | 2881.88 |
| Mean | | 4.860× | 4.709× | 4.670× | 4.962× | 4.975× | | |

The mean moved up 2.37% relative to the published run and 5.65% relative
to the fresh control. The 100-block parallel ratio fell relative to the
published run. The host-only result is mixed. Most of the improvement in
the mean comes from the VM. Three observations per cell on a shared host
cannot reliably separate small effects from scheduling noise. The VM-only
200-block serial C comparison went backwards in this sample.

| Build | Blockifier | VM | Paired executable SHA-256 |
| --- | --- | --- | --- |
| Before | `7b42d2b` | `5b2aa72` | `8b645fc221dfb01cb90fb0f0e93270f02d01b3439552a960a2036dfb3797bae6` |
| Host | `3cf575e` | `5b2aa72` | `c4718b7bf8dcdf91e1379393d190762868f0f62300e44c10872a659d605200e1` |
| VM | `7b42d2b` | `6f1c0d5` | `39aaf93718048dae2274f9189dab400adabd097905e5c9e37cc43a1e8b1eb96f` |
| Both | `3cf575e` | `6f1c0d5` | `9d33aa83b5dcca9124cfacdd721a8d5bd4a81abedcf9707801f893f55b6af1fe` |

Both executors use the same worker count and chained OS pricing. Each
trial authenticates the parent at 20,060,999, checks transaction outcomes
and exact revert text, and recomputes the intermediate roots, commitments
and block hashes. The 100-block prefix has 374 transactions, including
95 paid reverts. The full window has 624, including 119 paid reverts,
2,562 events and 83 classes. Parallel trials also check extra speculative
reads against serial Rust. Serial trials check the synthetic class
migration. See [the execution boundary](window.md#checking-a-parallel-rust-baseline).
Archive access, compiling classes, the independent checks, node persistence
and proving are outside the clocks.

The run used the same [compiler and allocator settings](speed.md#reproduction)
as the prior run on a shared Xeon Platinum 8573C. The paired drivers
reuse the release execution crates from #20, selected by Cargo fingerprints.
The adapters and drivers were linked with native Rust at optimization
level 3 and 16 codegen units. The original paired executable is byte
identical to the one recorded at `7b42d2b`. The immutable fee helper had
SHA-256 `672ea3d5645743a2a2e9521a4cbaaef92b0dc17bc777c6c7921335ab3b7274a2`.

The order in [crossed.py](crossed.py) rotates the four builds. The first CPU
in the affinity set is used for serial work. Each build occupies each
position once per trial across the four rows. Thirteen attempts were
interrupted, eleven by SIGKILL, one by a broken pipe and one with a
nonzero shutdown status. Their underlying cause was not established.
The launcher resumed at the same scheduled entry and restarted the full
traversal each time. All 48 complete observations are retained, including
the slow ones. Extra executor exit diagnostics were added during collection.
The timed executables and the acceptance conditions stayed fixed.

## Reproduce the comparison

Build the four pairs of checkouts in separate target directories as in
[reproducing the modern comparison](window.md#reproducing-the-modern-comparison).
Set the four uppercase build variables below to the paired executables.
Use the four archive directories from [the single-parent replay](window.md#one-parent-for-200-blocks).
From the repository root, run

```sh
export MALLOC_ARENA_MAX=2 MALLOC_MMAP_THRESHOLD_=131072 MALLOC_TRIM_THRESHOLD_=1048576
taskset -c 2,5,6,7 python3 -B blockifier/oracle/crossed.py \
    "$ORACLE" "$FORK/fees" runs --before "$BEFORE" --host "$HOST" \
    --vm "$VM" --after "$AFTER" --trials 3 \
    --connected "$extra" "$mixed" "$more" "$proofs"
python3 -B blockifier/oracle/four.py runs --crossed --pack raw.json
```

To check the [48 archived reports](results/speed/crossed.json) offline, run

```sh
python3 -B blockifier/oracle/four.py blockifier/oracle/results/speed/crossed.json --crossed
```

Exit 1 means the data passed validation and a performance goal was missed.
Invalid reports exit 2. The checker also prints the median of same-trial
C time ratios for each pair of builds. This statistic has no Rust time in
it. The four goal comparisons always use the published ratios, even when
the fresh control is slower.

## Direct C comparison after worker and code size changes

Compare the earlier Blockifier and VM (`7b42d2b` and `5b2aa72`) with
`092d829` and `0acd5dc`. Both builds use the same standalone reader
from `092d829`, so both can load the mixed Cairo 0 block. The updated VM
keeps the grouped jumps and returns in the hole-counting path, initializes
cache tags without touching unused result payloads, shares Cairo 0 helper
code, and supports the signed division hint.

[Seven pairs per row](results/speed/direct.json) alternated execution
order per block, reversing the initial order for successive pairs.
Each process starts with fresh workers. Every output must match the
verified reference. The ratios are the medians of seven before/after
ratios, including for the nearest-rank block p95. A value above one
favors the updated build. The rank is 95 for 100 blocks and 190 for 200.

| Blocks | Workers | C total speedup | Block p95 speedup | Faster pairs | Median retries |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 1 | 1.053× | 1.020× | 5/7 | 0 → 0 |
| 100 | 4 | 1.018× | 1.076× | 6/7 | 15 → 13 |
| 200 | 1 | 1.031× | 1.025× | 5/7 | 0 → 0 |
| 200 | 4 | 1.202× | 1.295× | 7/7 | 27 → 23 |

The small differences, especially on the shorter parallel window, need
replication on a quiet machine. To check all 8,400 individual block
clocks from the 28 pairs, run `python3 -B blockifier/oracle/check_speed.py`.
To collect the 200-block four-worker case, set `OLD_C` and `NEW_C` to the
standalone executables and run with the same allocator settings as above.

```sh
taskset -c 2,5,6,7 python3 -B blockifier/oracle/paired.py \
    "$ORACLE" "$FORK/fees" "$OLD_C" "$NEW_C" --workers 4 --pairs 7 \
    --interleave --stream-classes --chained-os \
    --connected "$extra" "$mixed" "$more" "$proofs"
```

Omit the connected inputs for 100 blocks. Use CPU 2 and `--workers 1`
for the serial run. The direct speedups measure a different comparison
and must never be multiplied into the Rust/C ratios.

## Independent confirmation on VM 0acd5dc

Twelve additional fresh paired runs used the same execution settings
and the same two revisions as the direct comparison. The paired program
had SHA-256 `c4ee717a1bef93d70d613c179bee13e0401f5de4cf4338d3ae3488853db85f8f`.
Each case has three complete Rust/C traversals. Four attempts at the third
200-block four-worker traversal ended in SIGKILL and were restarted from
the parent. The [complete reports](results/speed/confirmation.json) retain
all valid runs and compare against the published table at `7b42d2b`.

| Blocks | Workers | Prior Rust/C | C ms | Rust ms | Rust/C | Relative change |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 1 | 4.723× | 469.73 | 2483.87 | 5.288× | +12.0% |
| 100 | 4 | 5.042× | 327.33 | 1959.94 | 5.988× | +18.8% |
| 200 | 1 | 4.596× | 579.51 | 2803.92 | 4.838× | +5.3% |
| 200 | 4 | 5.079× | 564.93 | 3095.75 | 5.480× | +7.9% |
| Mean | | 4.860× | | | 5.398× | +11.1% |

Every ratio improved relative to publication. Neither performance target
passed. The 100-block serial C median actually rose from 407.04 ms to
469.73 ms, while the Rust median rose from 1,922.34 ms to 2,483.87 ms.
Changes in machine load can move the ratio substantially. The 48-run
comparison and the interleaved C pairs are better controls for attributing
gains to individual code changes. This confirmation does not reuse their
clocks or replace their results.

The three traversal orders, using blocks/workers, were
100/1, 200/4, 200/1, 100/4 then the reverse order, then
200/4, 100/1, 100/4, 200/1. Rescore the confirmation offline with

```sh
python3 -B blockifier/oracle/four.py blockifier/oracle/results/speed/confirmation.json --final-only
```

The final dispatch change in VM `06d5b0a` followed these measurements.
It restored the guarded branch in plain and traced calls and kept
return unwinding in the row-keeping build. Do not attribute the
three-trial table to this later revision.

## Final dispatch smoke test

A fresh paired executable with Blockifier `092d829` (same execution
sources) and VM `06d5b0a` had SHA-256
`ef88e9b391ad999a5ebeb9b68dd056a8183a93da6c2013a1e88f81b4cb249bec`.
[One complete traversal per row](results/speed/dispatch.json) passed
the same output checks. In table order the ratios were **4.833×, 5.321×,
4.823× and 5.421×**, averaging **5.099×**. This is a single observation
per case. It cannot establish a change relative to the three-run medians.

```sh
python3 -B blockifier/oracle/four.py blockifier/oracle/results/speed/dispatch.json --final-only --trials 1
```

The VM's GCC 14.2 local instruction check passed using the standard 2%
different-compiler allowance. The [GCC 13 check](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52173376612)
failed on 11 rows versus the branch's intermediate reference. Compared
with the original main reference, nine rows exceeded the 0.1% threshold
and the largest increase was 1.45%. These microbenchmarks are independent
of the four Perseverance measurements.
