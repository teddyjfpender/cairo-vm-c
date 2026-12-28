# The final pair on real blocks

This compares the executor of this folder on the VM of `main` and on the VM of
[pull request 36](https://github.com/teddyjfpender/cairo-vm-c/pull/36), with each other,
with the earlier pairs, and with Rust. The results are exact. The speed goals of
[issue 40](https://github.com/teddyjfpender/cairo-vm-c/issues/40), a mean above 8× and
twice the published ratio on each row against Perseverance, **are not reached**.

| Name | Revision | What it is |
| --- | --- | --- |
| host `new` | `997fc34` | This folder. The later commits here change only the tools in `oracle` |
| host `old` | `dbc06af` | The earlier head of pull request 33 |
| host `pub` | `7b42d2b` | The executor of the [published ratios](speed.md) |
| VM `main` | `fbaf824` | `main` before pull request 36 |
| VM `line` | `c9d07a8` | Pull request 36, now merged |
| VM `head` | `77a8416` | `main` at the time of writing, with pull request 44 |
| VM `early` | `1def5eb` | An earlier head of pull request 36, the VM of the earlier pair |
| VM `pub` | `5b2aa72` | The VM of the published ratios |

`old-early` is the earlier pair and `new-line` the final one. `new-head` was added late and
has fewer checks and samples behind it, as said below.

## Exactness

"Exact" means: order, statuses, revert texts, fees, resources, events, messages, state
differences, all commitments, the root after each block and the block hash equal the chain.
The roots are computed from verified openings of the parent. The runs against Rust also
compare the call trees, the reads that the Starknet OS needs and both forms of the state
difference.

| What | Against | Hosts and VMs | Where |
| --- | --- | --- | --- |
| [20,061,000-20,061,199](windows/20061000.json): 505 succeeded, 119 reverted, 2,562 events, 83 classes. Root `0x5593d5f5…7ff7c` | The chain, 1 and 4 workers | `new` on all four, `old` on three, `pub` on `pub` | Linux |
| [20,209,221-20,209,320](windows/20209221.json): 280 succeeded, 20 reverted, 1,373 events, 65 classes. Root `0x2826d628…07a798` | The chain, 1 and 4 workers | The same eight | Linux |
| Both windows | Public Rust Blockifier, 1 and 4 workers | `new` on `main` and `line`, six times; on `head` once, with everything fetched anew | Linux |
| 20,061,000-20,061,099 from the private archive | The chain, 1 and 4 workers | The same eight, and `pub` on `line` | macOS |
| The same | Public Blockifier and Perseverance, 1 and 4 workers | `new` on `main` and `line` | macOS |
| 0-99, Cairo 0: 1,588 transactions, 3,255 calls, 467 messages, 100 roots | The chain | `new` on `main`, `line` and `head` | macOS |
| `make check` of this folder | Its own expectations | `new` on `main`, `line` and `head` | macOS; Linux for `main` and `line` |
| `make compare`: vectors, signed payments, and 1,536 and 1,525 call trees at 0.14.4 and 0.14.5 | Public Blockifier | `new` on `main` and `line` | Linux |

Nothing differed. `new-head` was not run through `make compare` and not against Perseverance.
Seven unusual envelopes that Blockifier includes get no verdict from C. That is a known gap
and not a match.

The two windows come from a public node and can be [repeated by
anybody](window.md#windows-from-public-data). They are disjoint, 148,022 blocks apart, and have
only Invoke V3 transactions of version 0.14.4, without messages to L1 and without new or
replaced classes. So they say nothing about declarations, deployments of accounts or L1
handlers on real blocks. The counts of the 200 blocks equal those of the
[older run](crossed.md) on the private archive.

## Times on Linux

A shared GitHub runner: four hardware threads of an AMD EPYC (two cores), Ubuntu 24.04, GCC 13.3,
Rust 1.97.1. Flags `-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_MMAP`,
`-Ctarget-cpu=native`, 16 codegen units, and the allocator settings of
[the older runs](speed.md#reproduction). That was a shared Xeon: its numbers and these must not
be mixed. Each table ran in one job, so its columns can be compared.

Medians in ms of nine rounds, five for "again". The builds take turns at each block. "Again" is
the mean of three more runs of each block in the same session, with its caches warm. The last
two columns are medians of the paired ratios, and above 1 the final pair is faster.

| Window | Workers | `pub-pub` | `old-early` | `new-main` | `new-line` | `new-head` | line against main | line against `old-early` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 20,061,000, 100 blocks | 1 | 279.3 | 259.7 | 277.4 | 265.0 | 261.6 | 1.061 | 0.980 |
| 20,061,000, 200 blocks | 1 | 446.1 | 419.0 | 448.2 | 424.6 | 420.8 | 1.060 | 0.984 |
| 20,061,000, 100 blocks | 4 | 216.3 | 200.4 | 212.8 | 201.5 | 202.5 | 1.044 | 0.977 |
| 20,061,000, 200 blocks | 4 | 348.0 | 316.2 | 337.6 | 321.5 | 318.3 | 1.059 | 0.983 |
| 20,209,221, 100 blocks | 1 | 185.7 | 171.0 | 184.3 | 172.7 | 172.1 | 1.074 | 0.991 |
| 20,209,221, 100 blocks | 4 | 142.9 | 131.9 | 141.9 | 134.4 | 131.9 | 1.072 | 0.996 |
| 20,209,221, again, 100 blocks | 1 | 98.4 | 87.9 | 98.6 | 89.6 | 88.5 | 1.101 | 0.988 |
| 20,209,221, again, 100 blocks | 4 | 65.5 | 57.9 | 63.5 | 59.6 | 57.8 | 1.056 | 0.968 |

* On the VM of pull request 36 this executor is 4 to 7% faster than on the VM of `main` before it,
  and 6 to 10% in a reused session.
* **The final pair is 0.4 to 2.3% slower than the earlier pair, and 3.2% in the reused session with
  four workers.** That is a regression, small and near the noise, but in the same direction in every
  row. The counts below say 0.3 to 0.4% more instructions.
* The changes of the executor from `old` to `new` gained no time. Compare `old` and `new` on one VM
  in the stored samples: the medians differ by less than the spread.

Instructions in the sessions, by callgrind, in millions, for the 100 later blocks with one worker.
"Portable" is `-O3` alone. "Tuned" adds `-march=x86-64-v3` and the two options. All eight builds gave
the same output.

| Flags| `pub-pub` | `old-early` | `new-main` | `new-line` | `new-head` | line against main | line against `old-early` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| portable | 1908.7 | 1771.1 | 1910.3 | 1775.7 | 1779.2 | -7.04% | +0.26% |
| tuned | 1912.2 | 1768.4 | 1908.3 | 1775.5 | 1775.4 | -6.96% | +0.40% |

Memory: the largest resident memory of the process on the 200 blocks, median of three runs, was 177 MiB on `main`, 172 on `line` and 168 in the earlier pair with 1 worker; 199 MiB on `main`, 194 on `line` and 190 in the earlier pair with 4 workers. This includes reading the classes. It comes from a separate job, because the first one counted the driver's memory.

### Phases

CPU time in a session on `new-line`, medians of five runs with [work.c](work.c). The probes cost time,
so use only the shares.

| Window from | Workers | CPU ms | Validation | Execution | Fee transfer | Transaction hashes | Rest |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 20,061,000 | 1 | 301 | 32% | 53% | 2% | 7% | 6% |
| 20,061,000 | 4 | 417 | 32% | 50% | 2% | 8% | 8% |
| 20,209,221 | 1 | 120 | 33% | 49% | 2% | 8% | 8% |
| 20,209,221 | 4 | 173 | 32% | 48% | 2% | 8% | 10% |

Validation and execution take most of the time. With four workers the session uses about 40% more
CPU than with one, and there are about 21 retries over the 200
blocks and 10 over the 100 later ones.

### One sender and one shared key

[profile.c](profile.c): blocks of 96 synthetic transactions, nine rounds, `new-main` and `new-line` in ms.
"Reused" is the mean of three more blocks in the session.

| Block | Workers asked | `new-main`, new session | `new-line`, new session | `new-main`, reused | `new-line`, reused | Retries per block |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Independent | 1 | 12.7 | 12.3 | 9.8 | 9.4 | 0 |
| Independent | 4 | 9.4 | 9.5 | 4.6 | 4.6 | 0 |
| Heavy | 1 | 20.9 | 20.2 | 16.4 | 15.7 | 0 |
| Heavy | 4 | 13.8 | 14.1 | 7.0 | 6.9 | 0 |
| One shared key | 1 | 11.0 | 10.8 | 8.7 | 8.4 | 0 |
| One shared key | 4 | 10.8 | 10.5 | 6.4 | 6.2 | 3 |
| One sender | 1 | 11.7 | 11.4 | 9.2 | 8.9 | 0 |
| One sender | 4 | 11.7 | 11.4 | 9.2 | 9.0 | 0 |

One sender runs on one worker, whatever is asked for, so four workers gain nothing there. The shared
key costs three retries in each block, and four workers gain only when the session is reused.
With four workers and a new session the line VM is not faster than `main` on the independent and the
heavy blocks.

### Against the public Rust Blockifier

Six runs, medians in ms, the range of the paired ratios in brackets. (Seven were planned. The job was
stopped in the seventh for time, and its two finished rows are left out.) Blockifier 0.21.0-rc.1 with
its own prices. Both sides use the same number of workers and run in one process on verified input. The
clock covers what it covered in [the older runs](speed.md); opening the parent and reading classes are
outside.

| Rust | Window from | Workers | C on `main` | Rust | Rust/C on `main` | C on `line` | Rust | Rust/C on `line` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Public Blockifier | 20,061,000 | 1 | 525 | 15068 | 28.69× (28.09-28.83) | 495 | 15257 | 30.82× (30.55-31.00) |
| Public Blockifier | 20,061,000 | 4 | 427 | 14103 | 33.05× (32.43-33.30) | 402 | 14122 | 35.12× (35.00-35.47) |
| Public Blockifier | 20,209,221 | 1 | 217 | 5396 | 24.92× (24.29-25.11) | 200 | 5400 | 26.94× (26.04-27.35) |
| Public Blockifier | 20,209,221 | 4 | 179 | 4925 | 27.50× (27.29-27.77) | 167 | 4966 | 29.78× (29.20-30.00) |
| Public Blockifier, mean |  |  |  |  | 28.54× |  |  | 30.67× |

**Do not quote these ratios without the allocator.** All rows above ran with the settings of the
older runs, `MALLOC_ARENA_MAX=2`, `MALLOC_MMAP_THRESHOLD_=131072` and
`MALLOC_TRIM_THRESHOLD_=1048576`. A test on one machine (Xeon Platinum 8573C) alternated them with the
default allocator, on the 100 later blocks, with plain `-O3` and this folder's own VM:

| Allocator | Workers | Runs | C ms | Rust ms | Rust/C |
| --- | ---: | ---: | ---: | ---: | ---: |
| Default | 1 | 4 | 237 | 3521 | 14.9× |
| Older runs | 1 | 4 | 235 | 5011 | 21.3× |
| Default | 4 | 4 | 203 | 2688 | 13.2× |
| Older runs | 4 | 3 | 207 | 4543 | 22.0× |

The settings do nothing to C and make Rust 1.4 to 1.7 times slower. With the default allocator the public
Blockifier is about 13 to 16 times slower than C, here, in one run of each cell on both windows with
`new-head`, and on the laptop. That is the fair figure.

The public Blockifier is not the reference of the goals. That is Perseverance.

## Times on the laptop

**Weak evidence.** arm64 macOS 27.3, Apple clang 17, `-mcpu=native`, without pinning, in use by others
with a load average of 8 to 10. Do not mix these with any Linux number. Only the private
archive of 100 blocks was here.

| Window | Workers | `pub-pub` | `old-early` | `new-main` | `new-line` | line against main | line against `old-early` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 20,061,000, 100 blocks | 1 | 133.6 | 128.7 | 134.4 | 131.0 | 1.026 | 0.988 |
| 20,061,000, 100 blocks | 4 | 98.3 | 92.0 | 96.7 | 93.5 | 1.035 | 0.989 |
| 20,061,000, again, 100 blocks | 1 | 95.5 | 89.6 | 94.6 | 90.7 | 1.050 | 0.993 |
| 20,061,000, again, 100 blocks | 4 | 61.2 | 57.3 | 60.4 | 57.8 | 1.045 | 1.010 |

The same against Rust, seven runs, the builds in turn. Perseverance is its `main` at `baafacf8c`
with chained OS pricing, built offline from an export outside this repository.

| Rust | Window from | Workers | C on `main` | Rust | Rust/C on `main` | C on `line` | Rust | Rust/C on `line` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Public Blockifier | 20,061,000 | 1 | 141 | 2066 | 14.63× (14.41-14.89) | 137 | 2057 | 15.02× (13.80-15.29) |
| Public Blockifier | 20,061,000 | 4 | 108 | 1495 | 13.87× (12.60-14.33) | 105 | 1458 | 13.87× (13.64-14.66) |
| Perseverance | 20,061,000 | 1 | 141 | 619 | 4.38× (4.21-4.46) | 134 | 608 | 4.53× (4.43-4.55) |
| Perseverance | 20,061,000 | 4 | 106 | 502 | 4.74× (4.52-4.97) | 102 | 502 | 4.94× (4.77-5.22) |
| Public Blockifier, mean |  |  |  |  | 14.25× |  |  | 14.45× |
| Perseverance, mean |  |  |  |  | 4.56× |  |  | 4.74× |

| Signed payments, blocks of 128 | VM | C ms | Rust ms | Rust/C |
| --- | ---: | ---: | ---: | ---: |
| Perseverance | `main` | 13.1 | 31.4 | 2.39× |
| Perseverance | `line` | 12.6 | 31.9 | 2.54× |
| Public Blockifier | `main` | 13.1 | 158.1 | 12.10× |
| Public Blockifier | `line` | 12.4 | 155.0 | 12.45× |

The mean against Perseverance on the laptop is over two ratios (100 blocks, 1 and 4 workers), not over
the four of the goal.

## What is open

* **The mean above 8× and twice the published ratio on each row.** Against Perseverance only the
  laptop was measured, on 100 blocks: a mean of 4.74×. No row is near its goal.
* **Perseverance on Linux and on 200 blocks.** Its code is private and may not go to a public
  runner. The commands are below.
* **The allocator settings of the older runs.** They make the public Blockifier 1.4 to 1.7 times slower, see above.
  Whether they also did so to Perseverance in the published ratios was not measured. Until it is, take
  those ratios as valid for these settings only.
* **Signed payments against Rust on Linux.** The job was stopped before them.
* **CPU placement.** The Linux machine is a shared runner with four hardware threads on two cores
  and no reserved CPUs. macOS has no pinning. The effects of one percent need a quiet machine.
* **Full receipts and capture staging.** All times here are for the compact output of a session in
  memory. Building the node's full receipts and staging captures were not timed.
* **`main` moved on.** This branch still has the VM at `5b2aa72` in its tree and has to take
  `main`. `new-head` shows what to expect; the checks above have to run again after that.

There is no fallback to Rust in these numbers: a block that C cannot decide stops the run, and
none did.

## Repeating it

The tables, from the [stored samples](results/speed/final-pair.json):

```sh
python3 -B blockifier/oracle/final_pair.py blockifier/oracle/results/speed/final-pair.json
```

New samples against Perseverance, on a quiet Linux machine with a checkout of it in `$FORK`, this
branch in the current folder, and a checkout of the VM in `$CAIRO_VM_C`. Replace the CPU numbers by
four separate cores. First fetch both windows as in
[window.md](window.md#windows-from-public-data).

```sh
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_MMAP"
export RUSTFLAGS="-Ctarget-cpu=native" CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
make -j4 all build/meter.so build/frame.so
make -C blockifier -j4 CVM="$CAIRO_VM_C" all
export CARGO_TARGET_DIR="$PWD/build/fork"       # another one for each VM
python3 -B blockifier/oracle/build.py "$FORK" --perseverance --bridge --fees
bin=$CARGO_TARGET_DIR/release
for round in 1 2 3 4 5 6 7; do
  for w in 1 4; do
    if [ $w = 1 ]; then cpus=2; more=--check-migration; else cpus=2,3,4,5; more="--rust-workers 4 --audit-reads"; fi
    taskset -c $cpus python3 -B blockifier/oracle/window.py - "$bin/fees" "$bin/window_rust" --pair \
        --stream-classes --chained-os --workers $w $more \
        --span blockifier/oracle/windows/20061000.json build/blocks
  done
done
# Then all of it again with the allocator of the older runs, as a separate result:
# export MALLOC_ARENA_MAX=2 MALLOC_MMAP_THRESHOLD_=131072 MALLOC_TRIM_THRESHOLD_=1048576
taskset -c 2 python3 -B blockifier/oracle/signed_candidate.py "$bin/bridge" --counts 128 --rounds 9 --chained-os
```

[matrix.py](matrix.py) times several C builds against each other, `--repeat` adds the reused
session, and [profile.c](profile.c) with [work.c](work.c) gives the phases.
