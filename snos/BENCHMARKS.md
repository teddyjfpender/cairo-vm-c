# What has been measured

**The 25× target for fresh Rust SNOS versus fresh C SNOS remains open.**
The timed replay begins with a Rust-produced ZIP. A fair production clock
must begin at the same parent snapshot and finish after publication of a
fresh, synchronized PIE. It must include class loading, state reads,
Blockifier, proof path construction, OS hint execution, encoding and I/O.
Report cold and warm caches separately and verify the resulting proofs
outside the timer. None of the ratios below include proving.

## Latest replay measurements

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
