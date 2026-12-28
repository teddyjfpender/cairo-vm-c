# What has been measured

**The 25× target for fresh Rust SNOS versus fresh C SNOS remains open.**
The timed replay begins with a Rust-produced ZIP. A fair production clock
must begin at the same parent snapshot and finish after publication of a
fresh, synchronized PIE. It must include class loading, state reads,
Blockifier, proof path construction, OS hint execution, encoding and I/O.
Report cold and warm caches separately and verify the resulting proofs
outside the timer. None of the ratios below include proving.

## Authenticated block preparation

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

[Bootloader and Stwo job](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52263591092/job/161623165420)
at `4593049` for 15627905–15627907. The original Rust PIE, recorded
reconstruction, separate producer with recorded assignments and sealed
handoff yielded the same compact input hash and byte-identical proofs.
Zig and the independent Rust verifier accepted the proof. A truncated
copy failed. SHA-256 was
`8bcc95ab7b341b38abb60d9dafdae0b6f6ba5ff4c50abd140e7c04a2c60488a2`.
[Proof and reports](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52263591092/artifacts/18038367241)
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
cc -pthread -std=c11 -O3 -DCVM_USE_INT128 -DSNOS_INDEPENDENT_OPENS -Iinclude -Isnos \
   snos/test_patricia.c snos/build/old.c build/libcvm.a $(pkg-config --cflags --libs json-c) -o snos/build/old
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
