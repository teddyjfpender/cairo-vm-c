# Cairo VM performance and correctness

The [combined executor report](combined/README.md) compares 100 mainnet
blocks against two C revisions and public Rust Blockifier. It includes
raw timings, authenticated replay checks and signed transfer batches.

See the **[block execution report](blocks/README.md)** for the standalone C
engine, 18 workload shapes, two timing orders and the 100-block replay.
The [tables](blocks/tables.md) separate previous-C and Rust comparisons.

## Earlier release baseline

The following measurements predate the field, builtin and contract-host
optimization pass at `4ec0fb8d`. The portable C89 implementation
ran a 32-trade Ekubo batch in 102.95 ms without sharing results between
frames. Clearing the result and component caches once per batch brought
that to **39.92 ms**. The median paired speedup was **6.89×** against
cairo-vm 4.0.0 with frame installation excluded.

[Generated results](tables.md) include the median, p95, corresponding Rust
time and speedup for every primary goal. See [independent checks](validation.md)
for what the Lean and Rust oracles checked and [instruction counts](instructions.md)
for a separate analysis of the work per step.

## Recompute these results

Run the following from `cairo-vm-c/`. The audit uses only Python 3.11 or
later, a POSIX shell, diff and make. It checks the report digests, matches
the workload identities, recomputes the instruction ratios, regenerates
the tables and shows which goals passed.

```sh
make check-results
python3 -B bench/report.py bench/results/portable bench/results/strict bench/results/native
```

[The measurement guide](../MEASURING.md) gives the build and run commands.
Use 20 samples, 500004 CPU steps and 31 isolated calls per sample to match
these observations. The direct and account batches have 32 traders. The
alternating run has 64. The [profile index](profiles.json) records source
pins, training conditions and additional hashes. Checksums detect changes
relative to their manifests. They provide no independent authentication.

## Experimental conditions

The release source
was compiled with GCC 14.2 and rustc 1.101.0 on x86-64 Linux, with
link-time optimization on both sides. Each job used logical CPU 8 of an
Intel Xeon Platinum 8573C. CPU affinity does not isolate other tenants,
frequency or memory bandwidth. Compare the paired measurements inside
each job. Differences across jobs include host variation. For example,
the Rust peer binary was identical for both profiled runs and its batch
median still varied from 148.42 to 181.33 ms.

| Label | C build | Rust peer |
| --- | --- | --- |
| [portable](portable/manifest.json) | LP64 ANSI C89, generic target | Generic release |
| [strict](strict/manifest.json) | Native CPU, ANSI C89 | Native release |
| [native](native/manifest.json) | Native CPU, optional 128-bit compiler extension | Native release |
| [pgo-c89](pgo-c89.json) | Native CPU, ANSI C89, profile-guided | Native, profile-guided |
| [pgo-wide](pgo-wide.json) | Native CPU, optional 128-bit compiler extension, profile-guided | Same profiled Rust binary |

The third complete run, `strict`, enabled native code generation with no
wide-integer extension. The paired eight-route result was 43.08 ms at
5.89×. Its distinct payment medians were 176.15 and 144.37 µs. The three
Rust binaries matched the hashes in `native`, yet the Rust OpenZeppelin
median moved from 186.80 to 320.44 µs. The absolute targets were not
reproducible across build and host conditions.

Both compilers' profiles use nine alternating traders on eight paths.
Training and evaluation share contracts and some inputs. The profiled
rows are separate swap experiments with overlapping inputs. The main
comparison uses the unprofiled portable release.

## What the latency goals mean

* **Under 80 µs per transfer.** The portable release achieved 73.30 µs
  for OpenZeppelin and 85.30 µs for STRK. With a table for the public
  `ERC20_balances` selector the results were 55.77 and 68.32 µs. No wallet
  addresses enter table construction. The separate setup measurements
  are in each payment file. A sample averages 64 direct calls, each with
  a different sender and recipient. A median below the goal does not
  guarantee individual latency. The signed Argent sequence includes
  account validation, execution and fee transfer. It took 1.21 ms versus
  1.94 ms in Rust, a 1.61× speedup.
* **Under 35 ms for 32 two-hop swaps across eight routes.** With both
  caches empty at the start, the profiled C89 run took 33.88 ms at the
  median and 37.87 ms at p95. The optional profiled wide build took 21.22
  and 29.84 ms. The unprofiled portable release missed the target. The
  608 contract calls execute 750,496 steps with 4,688 syscalls, 1,408
  writes and 256 events. Every trade commits before the next starts.
* **10× faster execution.** As a scale estimate, a tenth of the portable
  Rust batch median is 28.10 ms. That requires about 30% less time than
  the 39.92 ms C batch. The actual goal test uses paired ratios. Charging
  frame installation to Rust changes the observed 6.89× to 11.15×.
  That broader measurement does not qualify for the execution goal.
* **15–25 host instructions per step.** Only the fused addition sequence
  reached this budget under Callgrind. The predecoded compiled recurrence
  averaged 209.32. In the five archived calls the assigned CPU path used
  123.29, deduction used 211.76 and complete entry used 1,332.32.
  The full entry includes builtin, hint, host and final validation work.

## Reading the measurements

The portable swap run reused a 1,024-entry table of verified Pedersen
results plus two 512-entry component tables. Each timed batch included a
clear and produced 4,867 pair hits, 413 misses and 132 left and 351 right
component hits. Both components may hit on the same pair miss. No prior
batch contributes results. The `C_repeat` arm in the raw data deliberately
reuses the identical workload. It is excluded from the goal table.

Rust's primary live clock subtracts frame installation. C includes
reset and the native call boundary. Both omit class preparation and
starting snapshot construction. The payment and trade speedups are
medians of paired ratios. The separate signed sequence and assigned
replays use ratios of medians. Assigned replays use thread CPU time,
warm decoded programs and complete supplied memory. They exclude hint
and syscall execution. Every other table uses wall time. The p95 is the
nearest rank across 20 samples.

The [contract guide](../contracts/README.md) explains the restricted
hosts and per-call equivalence checks. Neither host includes production
state access, consensus or proving. No end-to-end speedup for Perseverance,
Blockifier or SNOS follows from these measurements.
