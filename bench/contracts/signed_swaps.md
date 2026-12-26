# Signed two-hop Ekubo swaps

[Run the benchmark](signed_swaps.py) with 32 distinct OpenZeppelin
`AccountUpgradeable` traders. Each trader validates and executes one
Invoke V3 containing the original four application calls. Eight paths
span 16 pools, with four visits to each path on evolving state.

**The keys are public test fixtures.** The script generates deterministic
keys and signatures offline and uses the `SN_MAIN` domain of the existing
[Invoke hash implementation](envelope.py). Never fund these accounts,
use these keys for another purpose or broadcast these envelopes.

## Reproduce

From `cairo-vm-c/`, build the [pinned Ekubo and token classes](README.md#local-classes)
and [OpenZeppelin account](README.md#optional-openzeppelin-account-execution).
Use the [window peer and 0.14.4 constants](../perseverance/results/window.md#reproduce).
The script needs only the constants file from CVM-216. No archived transactions
or prices from a receipt enter this workload. With `src`, `V4`, `PERSEVERANCE`
and an available `CPU` set as in those instructions, run

```sh
set -eu
out=$(mktemp -d)
vm="$PERSEVERANCE/third_party/vendor/registry/cairo-vm-4.0.0"
constants="$V4/upstream/sequencer/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json"
make CC=clang-19 CFLAGS="-O3 -march=native -DCVM_USE_INT128" all build/routes.so build/window-meter.so
cp -r bench/rust "$out/rust"
RUSTFLAGS="-Ctarget-cpu=native" CARGO_TARGET_DIR="$out/target" \
    cargo build --release --features perseverance,cairo-vm/pedersen-reuse \
    --config "patch.crates-io.cairo-vm.path='$vm'" \
    --manifest-path "$out/rust/Cargo.toml" --bin live
python3 -IB bench/contracts/signed_swaps.py "$src/target/release" \
    build/erc20.casm.json build/account.casm.json \
    --constants "$constants" --live "$out/target/release/live" \
    --cpu "$CPU" --samples 6 --json "$out/signed-swaps.json"
```

## What is checked

The setup runs each account constructor with a distinct owner and reads
the public key back. [The signing helper](signatures.py) signs the V3
hash of the trader, nonce, calldata and resource fields. On each engine
the host recomputes the hash from the envelope, supplies it with the
signature through the full transaction-info syscall, and passes the same
calldata to the real `__validate__` and `__execute__` entry points. Only
a read-only validation returning `VALID` advances the nonce and reaches
execution. A repeated nonce fails the host check.

Both peers reject an empty signature, a signature over the same hash by
a different trader, and two stale signatures after changing the input
token transfer by one base unit or raising the tip. Each failure must
return `Account: invalid signature` without execution or state changes.

The drivers compare chronological syscall requests, responses, call
arguments, gas, return words, steps, memory holes, builtin stops, writes
and events. They also check the final ledger, the four application calls
and nested effects against an untimed [original account route run](routes.py)
that checks debits, credits and two swap events per trade. This reference
uses the C VM under a different Python host and gas schedule. Its gas
values are excluded from that comparison.

The ledger, addresses, class identifiers, resource bounds and block
context are synthetic. The host treats untouched storage as zero and
uses fixed public EC witnesses. It applies entry and syscall debits and
uses the same Sierra budget policy for all classes. Execution failures
abort the run. There is no fee transfer, full resource pricing, network
admission, database or scheduler.

## Paired measurements

On 26 December 2026, an AMD EPYC 9V74 guest pinned to logical CPU 4
ran one warmup and six alternating pairs. Each pass restores the same
ledger and the same 32 signed envelopes. The 512-entry cross-call
Pedersen caches start fresh in both engines. The clock sums native thread
CPU time inside frames, excluding setup, signing, hashing, VM installation,
syscall callbacks, transport and post-run checks. Child frames count once.
These measurements describe the native part of the workload.

| Stage | C median ms | Perseverance median ms | Median paired Rust/C |
| --- | ---: | ---: | ---: |
| Validation alone | 9.178 | 12.099 | 1.318× |
| Validation and execution | 45.834 | 157.329 | 3.616× |

Every pass had 814,280 steps including 23,016 in validation, 672 frames,
4,944 syscalls, 1,408 writes and 256 events. The paired ratios use
individual samples. Raw thread CPU times below are in nanoseconds.

| Pair | C total | C validation | Rust total | Rust validation |
| --- | ---: | ---: | ---: | ---: |
| 1 | 47745452 | 9084405 | 152947620 | 14412313 |
| 2 | 41337226 | 8533114 | 152045206 | 15206602 |
| 3 | 44870243 | 9091087 | 184498818 | 12069689 |
| 4 | 46258964 | 9265704 | 170600490 | 12127317 |
| 5 | 47937086 | 9551123 | 153301850 | 10180744 |
| 6 | 45409807 | 9657716 | 161356152 | 11351495 |

The output includes build flags, binary hashes, cache counts and SHA-256
digests. The envelope digest includes the signatures.

| Input or result | SHA-256 |
| --- | --- |
| C library | `d5b013c998ae38c97af0112b54b9688480df320d5e9af7151562acefb6004a78` |
| Rust peer | `8089648073e4e8e8dc0143dd1ae4771b6eb519008f4e81bebc3ba5fd4132f599` |
| Signed envelopes | `3a42f52dbbce075bb7d3d5d790ad5be07f785a473fe4a827467fcc8be827bad2` |
| Successful journals | `e94e9e460f306a16a6d695177f6cca8ba1a1719e2a49a4bc743533a73b47d18a` |
| Rejected journals | `79cee0420c4fa8f2bc4edea8e6e92fb5bcd79cf244984216cd0709077d20e08b` |
| Final nonzero slots | `220fce6eff84c61560b3dd8bab03c6d67728f6f89c949c8b5a1f38d2102bec33` |
