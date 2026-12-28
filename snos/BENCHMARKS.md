# What has been measured

**The 25× target for fresh Rust SNOS versus fresh C SNOS remains open.**
The timed replay begins with a Rust-produced ZIP. A fair production clock
must begin at the same parent snapshot and finish after publication of a
fresh, synchronized PIE. It must include class loading, state reads,
Blockifier, proof path construction, OS hint execution, encoding and I/O.
Report cold and warm caches separately and verify the resulting proofs
outside the timer. None of the ratios below include proving.

## Current results for PR 42

These tests time two distinct workloads. The first executes real archived
transactions in C through authenticated witness capture. The second starts
with an existing PIE and measures secure VM replay through durable output.
The native hint provider still needs the production OS artifact, its
resolved site map and additional handlers to join the two.

### Cold and warm preparation

[Paired trials](results/window-round3.txt) used the same 100-block private
projection and the same compiler flags on a shared Xeon Platinum 8573C,
GCC 14.2, `-O3 -DCVM_USE_INT128`. Old is `d92b3a6` and rebased is
`3836a4e`, both with full witness capture, one class reader and fresh
processes. Four pairs alternated version order for each worker count.
All 16 processes matched the existing witness and RPC trace fingerprints.

| Workers and revision | Median block | p95 block | Prepare 100 | Process wall | Process CPU | Peak KiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 prior | 7.63 ms | 37.25 ms | 1,204 ms | 2,754 ms | 2,702 ms | 207,924 |
| 1 new | 6.00 ms | 32.77 ms | 1,004 ms | 2,393 ms | 2,368 ms | 206,938 |
| 4 prior | 5.57 ms | 24.54 ms | 819 ms | 2,095 ms | 2,297 ms | 231,670 |
| 4 new | 3.93 ms | 20.03 ms | 645 ms | 1,867 ms | 2,344 ms | 231,654 |

The previous C implementation re-sorted contract paths during state
updates. A shared verified index now survives each transition and
independent contract branches run concurrently. The new four-worker
median fell 29.4%, p95 fell 18.4%, and prepare time fell 21.2%.
Whole-process CPU increased 2.1%. The process includes setup and
additional negative and registry reuse tests on the new binary. Each
column takes the median of four trials. P95 uses the 95th sorted
per-block sample. The earlier series below ran under different load.

In the single-worker runs, opening the 75 classes cold, including
the proof, took 678.22 ms. Sharing the compiled images and binding
a new class proof took 3.98 ms (170× faster). For a separate job
with the same authenticated class root, sharing the existing index
averaged 1.42 µs per new handle (median of four 100-iteration loops).
These are class costs only. All measurements start with local data.
The fast rebase requires an authenticated parent, immutable trusted hints,
the same metering and pricing, and an identical class root.

[Cold loader trials](results/classes-round3.txt) at `3573e59` kept four
execution workers and varied only the class reader count. Four processes
per setting ran in alternating order. Class time includes engine creation,
JSON input, V2 hashing, pricing and compilation. Initial parent authentication
is included in setup. Parallel readers cost extra memory.

| Class readers | Class time | Setup | Native wall | Native CPU | Peak KiB |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 803 ms | 1,125 ms | 2,006 ms | 2,575 ms | 231,912 |
| 2 | 337 ms | 709 ms | 1,421 ms | 2,378 ms | 247,192 |
| 4 | 256 ms | 587 ms | 1,371 ms | 2,596 ms | 283,870 |

### Nonempty block CLI

[Four paired trials](results/snapshot-round3.txt) at `3c23b5a` ran
`snos-prepare` with four workers, `--witness` and `SNOS_STATS=1` on
block 20061000. All eight JSON results were equal, including 98 hydrated
reads, 26 writes, receipt fees, nested calls and access logs. Each result
occupied 60,590 bytes. Both snapshots were prepared in advance. Selecting
the smaller one requires knowing the access set, including siblings
needed for deletions. The [fixture test](test_snapshot.py) derives the
child contracts root with a separate C run for the local RPC projection.
The accepted child state commitment comes from the pinned archive.
This is neither a live node test nor an independent child-root oracle.

| Metric | Window-sized snapshot | Selected snapshot | Ratio |
| --- | ---: | ---: | ---: |
| Snapshot bytes | 47,915,524 | 3,882,553 | 12.34× |
| Read snapshot | 31.50 ms | 2.15 ms | 14.69× |
| Engine, digest, classes and proofs | 746.96 ms | 79.49 ms | 9.40× |
| Process wall | 810.15 ms | 98.96 ms | 8.19× |
| CPU through flush | 1,998.66 ms | 185.35 ms | 10.78× |
| Peak KiB through flush | 268,358 | 65,330 | 4.11× |

The CLI clock includes startup, reads, parsing, authentication, execution,
emission to a pipe and exit. The CPU clock and VmHWM end after stdout
flush and before teardown. Plan discovery, projection, initial archive
construction and JSON comparison are outside the CLI clock. No proof
or synchronized file write is included. All key and hash pins come from
the fixture manifest or the application. Private data is omitted from
the results. `make check-paths` separately rehashed 416,338 node visits
across 2,488 contract, 17,560 slot and 871 class paths at each worker
setting. It checked old and new paths, including proved absence.

```sh
# From snos/ with ORACLE as described in README.md
ROUNDS=4 make check-witness
SNOS_CLASS_THREADS=2 ROUNDS=4 make check-witness
SNOS_CLASS_THREADS=4 ROUNDS=4 make check-witness
make check-paths
SNOS_SNAPSHOT_ROUNDS=4 make check-snapshot
```

### Streaming 100 nonempty blocks through the CLI

[Four alternating pairs](results/stream-round3.txt) at `b15bec9` used
the same archive, host and compiler as above. [The driver](test_stream.py)
supplied a 47,915,524-byte authenticated parent and 2,109,040 bytes of
pinned requests over stdin. Each fresh process imported that parent once
and wrote 10,399,243 bytes of full JSON witness data to a pipe. All eight
outputs were byte-identical. The first capture also matched single-block
mode. The archived state updates, fees, revert status, 1,525 ordered events
and 3,340 RPC-visible calls matched the serialized output. No messages to
L1 occur in this window. The projection uses the same child contracts-root
derivation described above.

| Workers | Wall, all 100 | CPU, all 100 | First block | Warm median | Warm p95 | Peak KiB |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 2,775 ms | 2,724 ms | 1,491 ms | 6.97 ms | 40.56 ms | 228,528 |
| 4 | 1,385 ms | 2,656 ms | 652 ms | 4.24 ms | 20.62 ms | 271,910 |

With four workers the process delivered 72.2 blocks/s including startup,
2.00× the single-worker rate for this particular mix of 374 transactions.
The four-worker median process spent 24 ms reading the parent, 618 ms
importing it and starting the engine, 29 ms reading and parsing batches,
597 ms preparing and 55 ms emitting and flushing captures. Each column
is a separate median. Warm rows exclude the first block and include
stdin and stdout waits. P95 is the 95th of 99 samples. Peak uses VmHWM
through the final flush. Total wall and CPU include process exit.

Run `SNOS_STREAM_ROUNDS=4 make check-stream` with `ORACLE` set. Seven
negative cases also require the exact successful prefix and a failing exit
status. Fixture generation, archive acquisition, reference execution,
output comparisons, durable storage and OS execution are outside the timer.
These measurements do not predict throughput for larger or live blocks.

### Secure recorded replay

[GitHub runner](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52279788945/job/161676953094)
at `05b883f`, [64 samples and 16 medians](results/round3.json). Each mode
ran in four fresh processes, rotated within each round. All columns below
start with identical full ZIP inputs and include file synchronization.
Prior C uses its default writer. New C shows both default and parallel
writers. Ratios compare Rust with the new parallel writer. The later
plain-cell decode change is outside these timings.

| Blocks | Rust VM 3.2 | Prior C | C default | C parallel | Rust / parallel | Peak KiB, Rust / parallel |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 3 | 1,868 ms | 154.2 ms | 148.3 ms | 128.5 ms | 14.54× | 232,200 / 55,900 |
| 30 | 30,405 ms | 2,160 ms | 2,018 ms | 1,828 ms | 16.63× | 2,642,062 / 592,256 |

On 30 blocks parallel C used 77.6% less peak RSS and 85.4% less CPU
than Rust. It consumed 4,385 CPU ms compared with 3,910 prior C,
4,285 default C and 30,085 Rust. The parallel ZIP was 92,570,907 bytes
compared with 117,098,607 prior C and 79,122,115 Rust. Four compression
workers use 2 MiB less scratch and buffer storage than before. The
write path retains exact member contents. `validate_ms` measures time
after CPU execution, including any remaining worker wait. Early checks
can overlap the CPU. Do not sum the overlapping timers. The sparse
builder and the replay oracle do different work.

## Earlier authenticated block preparation

The [100-block client](test_mainnet.c) checks heights 20061000–20061099.
It reuses 75 V2 classes and 299 parent account openings, four of which prove
absence. It authenticates 12,139 hydrated reads, compares 374 receipts
including 95 paid reverts, validates 2,104 writes with four deployments
and matches 100 successive state roots. The caller trusts the starting
snapshot, header chain and class artifacts, including their hint maps.
The [fixture adapter](test_mainnet.py) pins all three archives and
selects paths using the archived requests and known changes. It sends no
trace or prior execution results to the native executor. The timing assumes
available data and an access set covering the whole window.

For each mode, four fresh process pairs alternated one and four workers
on a shared Xeon Platinum 8573C host, GCC 14.2, `-O3 -DCVM_USE_INT128`.
[Compact runs](results/window.txt) are from `9e8b562`.
[With witness capture](results/window-witness.txt) uses `17cf5d1`.
The two series ran under different machine loads. Some trials overlapped
other compilation and sanitizer work. The numbers cannot isolate the
incremental cost of recording a witness.

| Mode | Workers | Setup | Prepare 100 | Median block | p95 block | Process wall | Peak KiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Compact | 1 | 1,731 ms | 1,445 ms | 8.42 ms | 45.10 ms | 3,245 ms | 207,578 |
| Compact | 4 | 1,700 ms | 1,426 ms | 9.26 ms | 44.92 ms | 3,268 ms | 231,418 |
| With witness | 1 | 2,038 ms | 1,749 ms | 10.89 ms | 46.80 ms | 3,901 ms | 207,994 |
| With witness | 4 | 3,133 ms | 1,607 ms | 9.97 ms | 51.12 ms | 4,980 ms | 231,850 |

Each column takes the median of four trials. Each trial's p95 is the
95th sorted per-block sample. Setup includes engine creation, JSON class
loading, compilation and authentication of the initial openings. Prepare
measures `snos_chain_prepare` after parsing each block. Process wall also
includes native input reads, parsing, negative retry tests, fingerprints,
teardown and exit. The Python fixture projection and trace comparison
are outside these clocks. Peak is native VmHWM from /proc. **No OS hint
execution, PIE generation, RPC or proving is timed here.** Start with
one worker for these small blocks. Four workers showed no consistent
process wall advantage and consumed about 23 MiB more resident memory.

The largest successful capture used 289,280 bytes compact and 567,568
bytes with the witness enabled. The latter includes calldata for 3,837
calls (30,392 felts) and 20,146 ordered accesses, of which 1,656 were
undone. After execution, a separate [RPC trace reader](trace_check.py)
matched the ordered identity, depth, calldata and results for all 3,340
visible calls, including 2,313 inner calls. RPC hides execution subtrees
on paid reverts. The complete access log and hidden calls have serial
versus parallel C agreement only. This is a regression check, not an
independent proof of those values.

For 20061000 alone, a plan from a successful first pass reduced the JSON
input from 47,900,464 to 3,897,096 bytes and the required preload from
75 to 7 classes, 295 to 10 existing accounts and 3,774 to 72 slots.
The second pass reauthenticated all selected openings. This compares
a window-sized preload to a known single-block workload. An unseen block
may need more data. The earlier experiment used the existing accounts
only, before the window test added the four nonmembership proofs.

```sh
# In snos/ with ORACLE set as in README.md
make check-mainnet
ROUNDS=4 make check-window
ROUNDS=4 make check-witness
```

## Proof verification

[Bootloader and Stwo job](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52279788945/job/161676952748)
at `05b883f` for 15627905–15627907. The original Rust PIE, recorded
reconstruction, separate producer with recorded assignments and sealed
handoff yielded the same compact input hash and byte-identical proofs.
Zig and the independent Rust verifier accepted the proof. A truncated
copy failed. The 2,069,779-byte proof had SHA-256
`8bcc95ab7b341b38abb60d9dafdae0b6f6ba5ff4c50abd140e7c04a2c60488a2`.
[Proof and reports](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52279788945/artifacts/18043454659)
expire after 14 days. This does not establish proof parity for the fresh
100-block execution path or a 30-block proof.

## Paired replay after overlapping I/O and verification

[Four-vCPU EPYC 9V74 runner](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52263591092/job/161623165174)
at `4593049`. [64 samples and all medians](results/round2.json).
Each group used four fresh processes per mode in rotated order. Wall time
covers startup through synchronized output and exit. GNU time measures
peak RSS and user plus system CPU time at 10 ms resolution. Prior C is
`bb745fd` on the same runner. Rust is secure cairo-vm 3.2.0 replay.
All replay columns start with the same full ZIP for a given range.

| Heights | Rust | Prior C | C default | C parallel | Rust / parallel | Peak RSS, Rust / parallel |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 15627905–15627907 | 1,731.0 ms | 164.3 ms | 134.4 ms | 132.3 ms | 13.08× | 232,242 / 57,146 KiB |
| 15630654–15630683 | 28,368.5 ms | 2,307.4 ms | 1,808.3 ms | 1,737.1 ms | 16.33× | 2,642,090 / 593,594 KiB |

On 30 blocks the parallel codec reduced elapsed time by 24.7% from prior C.
It used 3,395 CPU ms versus 3,180 prior C, 3,310 default C and 28,005 Rust.
It took 77.5% less peak RSS than Rust and about 0.5% more than prior C.
The parallel output occupied 92,500,656 bytes, versus 117,098,607 default
and 79,122,115 Rust. Choose based on disk limits and spare cores.
CPU time, elapsed time and cloud charges are different measures.

The parallel sparse rebuild dropped from 155.3 to 115.3 ms on 3 blocks
and from 2,201.9 to 1,646.5 ms on 30. Those rows use previously recorded
assignments. They are ineligible for a Rust full-input speedup.
The reference rows exercise the independent VM codec. For replay, the
CPU, builtin and publication clocks now overlap. Do not add their times.

On one 30-block native producer run in that job, the count-only sink took
116.4 ms, the sealed handoff 284.1 ms and synchronized fast ZIP 1,182.3 ms.
The sink discards bytes. The sealed file consumes shmem and lacks crash
durability. A [later release-as-you-encode run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52264102409/job/161624838161)
advised away 588,754,944 bytes of private mappings on that job. This is a
count of pages successfully submitted to MADV_DONTNEED. It cannot be
subtracted from peak RSS. Two valid DEFLATE streams can differ in length.
Tests independently compare member names, order, expanded bytes, sizes
and CRCs, and pin the reconstructed content before publication.

## Parent reads and retries

[Live state check](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52263083880/job/161621495874)
at 20061000 took 820 ms with ten extra queries in two HTTP batches and
one embedded opening. Peak RSS was 17,944 KiB. A 156,979-byte proof
sidecar let each of four subsequent processes recheck the identical 26
claimed changes including one deletion in 20 ms at 10 ms resolution,
12,348–12,448 KiB, without network access. Removing a batch failed.
This 41× ratio includes avoiding the network. These are delta checks only.

[Local CPU samples](results/reader.txt) are seven alternating pairs of
500 iterations on core 0 of a Xeon Platinum 8573C with GCC 14.2,
`-O3 -DCVM_USE_INT128`, sharing the same VM. Times exclude JSON parsing,
network and table construction. The prior file came from `bb745fd`.
Medians in microseconds per synthetic operation follow.

| Operation | Prior | With reuse | Ratio |
| --- | ---: | ---: | ---: |
| Authenticate alias | 1,676.0 | 1,003.6 | 1.67× |
| Open a second key at the same verified leaf | 71.216 | 1.790 | 39.79× |
| Open an adjacent account | 76.502 | 50.546 | 1.51× |
| Compute root after one insertion | 92.444 | 73.162 | 1.26× |

To compare against the prior implementation from the repository root, run

```sh
make -C snos check-input
git show bb745fd:snos/patricia.c > snos/build/old.c
git show d92b3a6:snos/test_patricia.c > snos/build/old-test.c
cc -pthread -std=c11 -O3 -DCVM_USE_INT128 -DSNOS_INDEPENDENT_OPENS -Iinclude -Isnos \
   snos/build/old-test.c snos/build/old.c build/libcvm.a $(pkg-config --cflags --libs json-c) -o snos/build/old
taskset -c 0 snos/build/old --bench
taskset -c 0 snos/build/test_patricia --bench
```

## Earlier replay measurements

[Retest with the shared serializer](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52198613218/job/161414937622)
at `9b29cde` with [all 32 samples](results/producer-codec.json). The same
four-round protocol ran on a different hosted runner. Both implementations
took longer there. Use the within-run ratios. The raw medians from the
earlier run are preserved below to show variation.

| Mainnet heights | Rust wall | C wall | Speedup | Rust peak KiB | C peak KiB | Reduction |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 15627905–15627907 | 1,954.8 ms | 172.0 ms | 11.36× | 232,200 | 54,450 | 76.6% |
| 15630654–15630683 | 32,048.8 ms | 2,556.3 ms | 12.54× | 2,642,110 | 590,434 | 77.7% |

For 30 blocks, the C metadata and cell medians totaled 585.5 ms versus
1,878.5 ms to read in Rust. Execution and validation took 820.4 ms versus
14,126.4 ms. Encoding and publication took 1,084.5 ms versus 15,915.2 ms.
The standard C output remained larger. The native producer also wrote
a second, compact copy and checked all five members for equality.

## First paired run and method

[Paired run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52197702441/job/161411976117)
on Ubuntu 24.04 at `f8d340f` with [raw samples](results/replay.json).
Four runs of each variant in separate processes in rotated order. The
inputs are the same full ZIPs from the [pinned Stwo tree](https://github.com/starknet-innovation/stwo-zig/tree/a0edecd5d56af894b039350716bdc2fb9f5996e2/vectors/starknet/mainnet).
Process wall times include startup, loading, validation, encoding, sync and
exit. Peak RSS is measured with GNU time. Values are medians. Machine
load, CPU model and filesystem cache affect these measurements.

| Mainnet heights | Steps | Rust wall | C wall | Speedup | Rust peak KiB | C peak KiB | Reduction |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 15627905–15627907 | 785,807 | 1,247.6 ms | 111.1 ms | 11.23× | 232,188 | 54,482 | 76.5% |
| 15630654–15630683 | 13,370,386 | 19,715.5 ms | 1,681.5 ms | 11.72× | 2,642,106 | 590,520 | 77.6% |

| 30-block stage | Rust ms | C ms |
| --- | ---: | ---: |
| Read ZIP, metadata and memory | 1,218.7 | 352.3 |
| Execute and validate | 8,503.7 | 466.1 |
| Encode and publish | 9,936.1 | 819.5 |

C input time here adds separate metadata and cell medians. Stage clocks
are internal and need not add up to process wall time. Rust uses the
locked cairo-vm 3.2.0 `cairo_run_pie` with secure execution and the
standard ZIP writer. The C path specializes in the supported OS profile,
checks assigned memory, and requires a trusted independent digest of all
five output members. Rust's memory and decoded program metadata are compared
after each run. This comparison measures these two implementations and
their different validation and compression strategies. It does not
establish equivalent support for arbitrary programs.

The C archive was **larger** at 117,098,607 bytes versus Rust's 79,122,115
for the 30-block fixture. The sparse `build` path took 1,624.9 ms and
starts from 5,239,101 assignments instead of 14,446,802 cells. Its input
excludes the cost of capture. It is not the Rust comparison above.

## Read and write choices

[Separate paired I/O run](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52197333473/job/161410760125)
at `c05b7c3` with [raw samples](results/io.json). Compare rows within
this table. The large input and validation rules are identical.

| 30-block replay | Cell read ms | Encode and publish ms | Process ms | Peak KiB | ZIP bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| 2 threads, level 0 | 644.0 | 552.6 | 1,851.9 | 590,572 | 117,098,607 |
| 3 threads, level 0 | 408.8 | 559.5 | 1,628.5 | 590,448 | 117,098,607 |
| 3 threads, level 1 | 407.4 | 562.2 | 1,618.9 | 590,882 | 91,612,044 |

Overlapping the digest with decoding reduced cell read time 36.5%.
Level 1 cut output bytes 21.8% with a 2.7 ms difference in median write
time at three threads. Level 0 remains available as the default. For the
smaller job, level 1 reduced the file from 7,741,071 to 6,061,172 bytes.
Four rounds on a shared runner are insufficient to distinguish small timing
differences. The alternative parallel block compressor increased size and
latency and was removed.

The [C provider test](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52198747456/job/161415377798)
also measured one serialization of an already finished 30-block run.
A counting sink received 578,795,540 uncompressed bytes in 83.3 ms.
Synchronized ZIP publication took 1,013.1 ms for level 0 and 1,022.4 ms
for level 1. The counting sink only consumes lengths. These are single
observations, and no real prover ingest or storage work occurs in that sink.

## Fresh mainnet read experiment

In a [paired live test](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52199961530/job/161419245557)
at `c23c91b`, both commands fetched block 20,061,000, verified the same
parent proofs and recomputed the same child state root. The 11 account
queries cover ten existing accounts and an additional sibling path.
The initial block batch is common to both commands.

| Grouping | Account proof requests over HTTPS | Wall seconds | Peak KiB |
| --- | ---: | ---: | ---: |
| One query per request | 11 | 3.04 | 16,332 |
| Up to 16 queries per request | 2 | 0.80 | 16,740 |

The batched command ran first. Network and provider caching can vary.
The observed 3.8× difference covers this one RPC and commitment check
only. The CLI writes the original block batch. The extra account proofs
stay in memory. No independent transaction execution or PIE generation
is included here.

## Correctness and proof scope

* [Live input and execution](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52198368507/job/161414156135)
  checked 15,627,905 with six authenticated reads and one historical hash
  write. The 928-byte capture took 0.35 s including RPC and 0.05 s offline,
  with 13,600 and 9,324 KiB peak RSS respectively. These are single runs
  ending before OS hints. An altered alias counter failed verification.
* The same job decoded all four transaction hashes at 20,061,000. It
  authenticated two historical hashes and one absent key plus STRK's
  class hash, nonce and three keys under the parent root.
* [Multi-account transition](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52199402651/job/161417460396)
  at 20,061,000 verified 22 storage changes and four nonce changes across
  ten accounts. One deletion required an additional sibling path. The
  resulting commitment matched the child header. Changing a before or
  after value failed the check. The advertised changes came from RPC.
  The transactions still need independent execution and OS witness generation.
* [Mainnet bindings](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52198368507/job/161414155926)
  passed for the 3- and 30-block recorded jobs. Recorded reconstruction
  reproduced every member byte on all four leaves. The C producer uses
  recorded sparse assignments as a test hint provider. It independently
  writes equal memory bytes and semantically equal metadata, version,
  additional data, step count and builtin counts. It measures holes in
  the merged memory. The source retains pre-merge hole counts.
* Secure Rust replay of both the original and C-produced PIE measured
  328,745 merged holes on the three-block fixture and 3,285,573 on the
  thirty-block fixture. The stored originals report 174,804 and 1,176,613.
  A new serialization is therefore not byte-identical to the original
  resources member. The replay CLI separately preserves that member.
* [Proof qualification](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196071300/job/161406714334)
  at `90b81df` ran 15,627,905–15,627,907. The recorded C reconstruction,
  separately serialized C producer and Rust reference produced identical
  compact input and identical 2,069,779-byte
  binary proofs. Zig and the independent Rust verifier accepted the proof.
  The independent verifier rejected a truncated proof. The [proof and reports](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52196071300/artifacts/18011911822)
  have 14-day retention. Later codec changes are checked against the same
  member contents. The proof job is opt-in and was run on the revision linked above.

Compact input SHA-256
`0b7c0a98594b8ef64b28a70984d4548bcd9dda097da4f57fa8f6b75e716955bf`

Proof SHA-256
`8bcc95ab7b341b38abb60d9dafdae0b6f6ba5ff4c50abd140e7c04a2c60488a2`

No 30-block proof comparison or proof from an independently generated
mainnet hint stream is claimed. The proof toolchain still uses the pinned
Stwo-Zig product and Rust bootloader adapter. See [the build and reproduction
commands](README.md).
