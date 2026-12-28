# Signed transaction execution in Rust, C and Blood

See [mainnet execution and the latest signed controls](MAINNET.md) for the
extended implementation and results against Perseverance and C.

## Earlier signed benchmark at `3758de3`

**Blood won the three-transaction batch. C won both 128-transaction blocks.**
On the wider block Blood executed 4,505 transactions/s, about 85% of C's
throughput. All three implementations agreed on each receipt, final balances
and per-call guest resource counts.

These are serial in-memory execution results on the synthetic
`BF_SIGNED_TEST` chain. Each implementation runs its own transaction
executor and Cairo VM. The Rust peer uses **upstream** Blockifier
0.21.0-rc.1 and cairo-vm 3.2.0. [The Perseverance comparison](PERSEVERANCE.md)
uses its vendored VM for CPU calls only. Neither experiment measures a
running node or provides a mainnet throughput estimate.

## Results

Median wall time in milliseconds per fresh ledger. Each link opens the raw
samples, toolchain settings, binary digests, ledger and receipt digest.

| Signed workload | Rust | C | Blood | Rust tx/s | C tx/s | Blood tx/s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [3 transactions](results/signed-3.json) | 9.571 | 0.903 | **0.791** | 313 | 3,323 | 3,792 |
| [128, one recipient](results/signed-128.json) | 477.004 | **23.161** | 28.884 | 268 | 5,526 | 4,432 |
| [128, 188 recipients](results/wide-128.json) | 492.919 | **24.439** | 28.410 | 260 | 5,238 | 4,505 |

Paired throughput ratios use elapsed peer time divided by elapsed Blood
time within each sample. The median of these ratios can differ from the
ratio of the medians. Brackets show 95% paired bootstrap intervals with
10,000 resamples. They describe within-host variation only.

| Workload | Blood / Rust | Blood / C | Blood time, middle 50% |
| --- | ---: | ---: | ---: |
| 3 | 12.05× [11.87, 12.14] | 1.12× [1.11, 1.15] | 0.788–0.797 ms |
| 128, one recipient | 16.71× [15.87, 17.12] | 0.80× [0.78, 0.82] | 28.30–29.94 ms |
| 128, 188 recipients | 16.90× [16.33, 17.46] | 0.85× [0.80, 0.86] | 28.10–30.05 ms |

The two Blood block intervals overlap. The small difference between their
medians gives little evidence of a speed difference. The wide run matters
because it exercises many new storage keys and higher allocation fees.
Across the two blocks, total fees went from 194,343,988 to 251,874,580.
The ordinary transfers still moved exactly 67,921 units in both runs.

## What ran

The [fixture](../blockifier/signed/README.md) uses a Cairo account contract
and a Cairo ERC20 class as STRK. The sender starts undeployed with a
balance of 10¹⁵. A V3 deployment sets the owner, a signed invocation
transfers seven units, and a multicall sends thirteen before overdrawing
on its second transfer. That transaction must drop **both** payload effects
and the first transfer event, while keeping the nonce increment and fee.
Every fee transfer runs the token's own CASM.

The [generator](stack/rust/sign.rs) signs distinct envelopes using the
repository's public fixture key. It checks the original three vectors.
Longer blocks contain one deployment, 95 successful single transfers, 16
successful multicalls and 16 paid reverts. The wide variant varies recipients
after the first three transactions. Of 188 recipients, 143 received funds,
and 45 appeared only in rolled-back calls. Both blocks emitted 271 events.
The input file carries only nonces, signatures and calldata, with lengths.

The [comparison](stack/compare.py) checks hashes, status, gas vectors, DA,
fees, ordered event contracts, keys and data, nonce and all balances. A
separate [untimed check](stack/diagnostics/check.py) instruments each runner
in a scratch tree, compares each call in completion order and includes
validation, failed branches and fee calls. For Rust it reads CairoRunner
resources before Blockifier adds OS charges. Both fast and reference Blood
passed.

| Transactions | Calls | Cairo steps | Syscalls | Range checks | EC_OP | Pedersen |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 3 | 12 | 3,540 | 67 | 243 | 9 | 21 |
| 128, each variant | 574 | 200,542 | 3,769 | 14,061 | 384 | 1,224 |

These are guest builtin counts. The contracts use zero Poseidon builtins.
The host still computes the Starknet Poseidon transaction hashes, including
the calldata hash, and derives the deployment address using Pedersen.

## Where Blood spends time

A [separate instrumented build](stack/profile.py) of the wide case measured
the following median shares over 21 executions. Instrumentation adds
overhead. The main timings above use uninstrumented binaries.

| Work | Time | Share |
| --- | ---: | ---: |
| EC_OP | 12.55 ms | 43.2% |
| Random point draws | 1.46 ms | 5.0% |
| Field square-root hints | 1.19 ms | 4.0% |
| Pedersen builtins | 0.74 ms | 2.5% |
| Transaction hashes and address derivation | 2.61 ms | 8.9% |
| Invoke prefix setup | 0.02 ms | 0.1% |
| Other VM and executor work | 10.56 ms | 36.0% |

The largest remaining cost is the EC builtin. Repeated bases share up to
eight doubling chains and switch to batched affine normalization after
reuse. Every operation checks the supplied points, the scalar and Cairo's
equal-x condition, including zero bits. No signature verdict or full
EC_OP result is cached. Field and point hints use checked root tables and
fall back to Tonelli–Shanks. Each block receives a fresh OS random seed.

The fixed-base Pedersen table covers both halves of both inputs. A small
per-block cache compares full input pairs and retains a partial sum for a
repeated first operand. Exact pair hits dropped from 1,221 to 1,028 out of
1,224 on the wide block. The transaction hasher reuses exact prefixes and
absorbs the remaining words and padding every time. In a [separate chained
permutation test](results/poseidon.json) Blood took 2.91 µs per Poseidon
permutation and C took 3.79 µs on this target. That kernel ratio depends
on CPU features and compiler flags.

In a [separate paired control](results/wide-control.json) the fast Blood
runner was **6.38×** as fast as the checked Blood runner on the wide block
[6.26, 6.48]. The control uses single-step execution, direct EC_OP and
Pedersen builtins, uncached hint roots and full calldata hashing. Both
modes share the transaction engine and deployment address implementation.

## Measurement boundary and limits

The timed interval starts with prepared classes, signed envelopes and a
fresh prefunded ledger. It includes address derivation, transaction hashes,
signature validation in Cairo, constructors, nested execution, storage
changes, rollback, resource pricing, fee transfers and receipt production.
It stops before ledger checks, JSON serialization and teardown. One
untimed pass precedes each timed process. The Blood runner compares the
full serialized receipts and ledger from every timed round to its first
pass after stopping the clock. No observed output enters execution.

Class loading, class hash verification, fixture signing, worker and
constant-table construction, network access, persistence, scheduling,
block commitments, proof generation and node capture are outside the
interval. Blood reuses worker buffers. Mutable state and operand caches
start fresh per block. Rust constructs its ordinary execution-info objects.
C and Blood use smaller receipt representations. The public outputs and
guest work are matched, but the stacks have different bookkeeping costs.
C and Rust implement much wider protocols than this Blood executor.

[Blood Blockifier](blockifier.blood) handles this signed **Starknet
0.14.4 V3 profile** with unit prices, blob DA, fixed bounds, zero tip,
one account, one token and a constructor plus external calls. The
[host](system.blood) implements GetExecutionInfo, StorageRead,
StorageWrite, EmitEvent and CallContract on the account-to-token edge.
The [loader](stack/prepare.py) verifies the two pinned CASM digests and
lowers their entry points and nine hint forms. The Blood executable
performs all transaction execution and arithmetic without a C or Rust VM.

Use only these trusted images and generated corpora. The profile does
not support arbitrary classes, additional call graphs or assets, Declare,
L1 handlers, historical schedules, the full admission and failure rules,
block capacity enforcement, a production state backend or parallel
scheduling. The C and Rust control drivers expect the generated overdraw
pattern. These fixtures have one signer and hot shared keys even in the
wide case. Blood is pre-alpha and this implementation has no formal
refinement or production audit.

## Reproduce

The [measured revision](https://github.com/teddyjfpender/cairo-vm-c/commit/ce03cdaa73c6380682cd44d2f21d07a0b02452ed)
ran on a shared AMD EPYC 9V74, pinned to Linux logical CPU 0, with Blood
0.0.25, Clang 19.1.7 and Rust 1.101.0. The C peer combines the in-tree
Blockifier with the ordinary contract worker from
[PR 48](https://github.com/teddyjfpender/cairo-vm-c/pull/48).
The separate compact CPU worker is outside this comparison.

Use Python 3.11+, Make, pkg-config, OpenSSL headers, the Blood toolchain
and a Rust build environment with the dependencies of
[the upstream oracle](../blockifier/oracle/). The standalone peer scripts
retain the published crate pins and checksums from that lockfile. Use a
clean checkout so existing objects do not retain different flags.

```sh
git worktree add --detach ../cairo-c f6f041365fe43b484ad2c220f157eab00310dad7
export CVM="$(cd ../cairo-c && pwd)"
export BLOOD_CPU=x86-64-v3 CC=clang
export CFLAGS="-O3 -march=x86-64-v3 -DCVM_USE_INT128"
export RUSTFLAGS=-Ctarget-cpu=x86-64-v3
make -C blood stress
make -C blood check-stack
python3 -B blood/stack/diagnostics/check.py
python3 -B blood/stack/compare.py --cpu 0 --samples 12 --rounds 15 --json build/small.json
python3 -B blood/stack/compare.py --cpu 0 --samples 12 --rounds 3 --corpus build/signed128.words --json build/narrow.json
python3 -B blood/stack/compare.py --cpu 0 --samples 12 --rounds 3 --corpus build/wide128.words --json build/wide.json
python3 -B blood/stack/control.py build/wide128.words --cpu 0
python3 -B blood/stack/profile.py --cpu 0 --corpus build/wide128.words --rounds 21
python3 -B blood/hash_bench.py --cpu 0 --samples 18
```

Each main result uses 12 paired processes per implementation. The harness
rotates and reverses peer order, so each of the six permutations runs
twice. It takes the median of 15 fresh ledgers per process for the small
case and three for the larger ones, then reports the median across
processes. Change the CPU number to match local affinity constraints.
Omitting `CVM` builds the C VM in this checkout instead.

To run only Blood with the public three-transaction fixture, no Rust,
OpenSSL or node checkout is needed. The optional `signed-check` mode adds
signature, calldata, nonce replay and whole-candidate rollback checks.

```sh
make -C blood
python3 -B blood/stack/prepare.py build/signed.words
build/blood-vm signed-check build/signed.words 0 fast
build/blood-vm signed build/signed.words 5 ref
```
