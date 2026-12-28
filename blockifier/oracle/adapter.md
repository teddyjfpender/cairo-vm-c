# Typed candidates and native receipt checks

The [typed adapter](../rust/starknet.rs) borrows the source calldata and
signatures, checks their combined length and reserves a single buffer for
the translated field elements. Conversion still changes field
representation word by word. The input descriptors receive their slices
only after the last write. Declares and L1 handlers exercise empty spans.
The owning buffer outlives the synchronous executor and its worker joins.

## Allocation measurement

[The isolated driver](translation.rs) counts Rust allocator requests while
converting V3 Invoke envelopes into the input descriptors. It uses the
same public Rust dependencies and payload for both revisions. The reference
is `8371ea8`. The new adapter source blob is `cf2bcdfb0b07b5967ec586dea42d75efeec269e4`.

| Invokes | Previous heap requests | New heap requests | Reduction factor |
| ---: | ---: | ---: | ---: |
| 0 | 0 | 0 | — |
| 4 | 11 | 3 | 3.67× |
| 32 | 70 | 3 | 23.33× |
| 128 | 264 | 3 | 88× |

Each nonempty batch now needs one allocation each for the descriptors,
source span references and converted words. The count includes allocations,
zeroed allocations and reallocations. Each case runs in both orders in a
single thread. The callback checks sender, nonce and every calldata and
signature word, then returns an intentional stop before the executor.
The two signature words are synthetic. Input construction, signing, execution,
fees and finalization are outside the count. These are allocation reductions.
They cannot be used as block throughput ratios.

From the repository root, build the public oracle once and run the driver in
a temporary project. Only the visibility of the conversion entry point is
changed in the two scratch modules. The benchmark uses the pinned public
lock and the same C binding on both sides.

```sh
set -eu
export RUSTFLAGS="-Ctarget-cpu=native"
export CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -mprefer-vector-width=512"
export CARGO_TARGET_DIR="$PWD/blockifier/build/adapter-target"
python3 -B blockifier/oracle/build.py --public
project=blockifier/build/oracle-public
probe=$(mktemp -d)
mkdir -p "$probe/src/bin/translation"
cp "$project/Cargo.toml" "$project/Cargo.lock" "$probe/"
cp "$project/src/main.rs" "$project/src/state.rs" "$probe/src/"
cp blockifier/oracle/translation.rs "$probe/src/bin/"
git show 8371ea8:blockifier/rust/starknet.rs > "$probe/reference.rs"
sed 's/^fn verified</pub(super) fn verified</' "$probe/reference.rs" > "$probe/src/bin/translation/before.rs"
sed 's/^fn verified</pub(super) fn verified</' blockifier/rust/starknet.rs > "$probe/src/bin/translation/after.rs"
cargo run --release --locked --manifest-path "$probe/Cargo.toml" --bin translation
```

## Native receipt agreement

[The bridge](bridge.rs) runs the native and C engines over signed batches
and a mix of deployment, declaration, paid L1 messages and reverts.
The signed comparison includes the complete native outputs checked by
[the independent oracle](check.rs). In the mixed one- and four-worker
tests the [production guard](../rust/node.rs) also checks the original
native execution information. It rejects a missing hash, a changed DA
charge or VM step count, a wrong call parent, a reassigned event,
a missing revert reason and incorrect storage update, outbound message
or code byte counts. Each mutation is reversed before the
independent comparison. Both the public and Perseverance builds passed
the mixed cases and signed batches of 4, 32 and 128 transactions with
1, 8 and 32 paid reverts respectively.

The registry also checks the exact Sierra version supplied at authenticated
class installation. A negative test changes 1.10.0 to 1.10.1 on the same
CASM. The V2 digest and gas metering mode remain unchanged. A declaration
with both copies of the new version fails, as does binding the retagged
class for V1 migration. The caller still authenticates the original Sierra
program, class hash, version and length metadata before installation.

For the [producer capture check](window.md#durable-producer-captures), the
fork ran the 100-block 0.14.4 window with one worker per executor, then
four per executor with read auditing. Both runs verified 374 transactions,
95 paid reverts, 1,525 events and all 100 sets of commitments and state
roots. Both emitted 100 captures totaling 7,847,678 bytes each.
The public build also passed serial capture at all 100 heights. The
separate migration test passed on both builds using a counterfactual
parent at the first height.
The parallel replay had 52 ordered C retries. Parallel Rust saw 78 extra
speculative reads across 14 blocks. Each extra read was checked against
the parent. C matched the serial Rust witness. Those counts depend on the
schedule. The isolated native store and live pre-finalization retention
tests decoded both sets of captures and compared the complete typed
objects. They matched at every height. A Rust hash set can serialize in
different orders across processes, so equality is at the decoded type level.

After extending the guard to compare fee inputs and require contiguous
effect indices, we reran the public serial and fork four-worker captures
with `--check-migration`. Both passed all 100 heights and produced the
same final state root. The four-worker run also used `--audit-reads`.

Reproduce using the [paired window commands](window.md#durable-producer-captures)
and [producer replay test](../rust/perseverance.md#link-and-compatibility-check)
with separate fresh capture directories. For the signed cases run the
following once for the public build and once with `--chained-os` for the
fork, pointing `bin` to each corresponding release directory.

```sh
python3 -B blockifier/oracle/signed_candidate.py "$bin/bridge" --rounds 1 --counts 4 32 128
```

These checks used Rust 1.101.0 and GCC 14.2 on x86-64 Linux. To avoid
rebuilding the entire dependency graph, the local run reused the public
and fork release libraries matching Cargo's recorded dependency
fingerprints for each profile. It recompiled the oracle, node adapter and
both Rust bindings against those dependencies and freshly built static C
archives. Rust used optimization level 3, native CPU targeting and 16
codegen units. The C flags are shown above. The commands here rebuild via
Cargo. Keep the public and fork targets separate.

The native check runs outside the candidate timer. Native-only fields and
the missing execution subtrees of reverted transactions are discussed in
[the integration notes](../rust/perseverance.md#native-receipt-comparison).
The tests cover the isolated execution and producer libraries. They do
not establish universal equivalence or validate a running node, persistent
state application, SNOS execution or proof generation.
