# C versus Perseverance on synthetic blocks

[Complete tables](tables.md) · [Signed swaps](../../../contracts/signed_swaps.md) ·
[100 real blocks](../window.md) · [Field division](../inversion.md) · [Prefetch](../prefetch.md)

On the matched 512-entry configuration, C completed 128 rotating two-hop
swaps in **58.65 ms** against **467.99 ms** for the fork, a median paired
speedup of **7.99×**. That is 1.05× over C at `c14e329`. For 128 transfers
the corresponding ratios are 4.27× and 1.18×. Concentrated swaps were
less sensitive to the arithmetic changes. The 32-transaction hot case
slowed by about 2% and the 128-transaction hot case was roughly flat.
Both beat the previous C binary in only three of nine pairs. No measured
case in this sweep establishes a general 10× gain.

[Matched](matched.json), [reuse disabled](off.json) and [larger C tables](full.json)
cover the same 18 workloads with nine rotated samples each. The same
initial storage, class and binary digests, receipt hashes, call hashes,
final touched storage and work counts must survive all three profiles.
The test also rejects the stock peer when the tuned one was requested,
an inactive table, a changed result or a clock-count mismatch. Use
`make check-results` to audit the checked-in samples without any fixtures.
Run `python3 -B bench/peer_report.py` to regenerate the tables.

## Reading the clocks

These are serial, bounded, synthetic transactions. The payments are linked,
the mixed blocks execute one swap for every three payments, swaps rotate
eight paths, and hot stays on one path. Account wraps a swap in an
OpenZeppelin execution entry. Double wraps two. These rows omit signature
validation, admission and fees. For validation use the separate
[32 signed swaps](signed.json). That run uses 32 distinct keys and checks
four invalid signatures or envelope mutations plus nonce replay.

The synthetic block timers include the route host and state commits.
C resets a preallocated pair table and the fork constructs its 64 KiB
reuse handle inside the clock. Both start each measured block cold with
respect to prior results. The two 512-slot backing stores use 53,248 and
57,344 bytes respectively. The full profile gives C 1,024 pairs plus two
512-slot component caches. Use matched for the equal-capacity comparison.
Off removes cross-call reuse in both engines. Per-frame memoization remains.
Class preparation, immutable tables, initial ledger restoration and
postcondition checks are excluded. Rust installation is deducted from
the main ratio and included in each separate Rust_with_load arm.

The [64](wallets-64.json) and [640](wallets-640.json) transfer tests use
fresh independent senders and recipients. Unlike the payments row these
include one ctypes crossing per payment. [The 32-trade run](trades.json)
uses the original alternating-route fixture with 608 calls, 842,256 steps,
1,408 writes and 256 events. Its two fresh C configurations have 1,024 pair
slots. The larger one adds two component tables. The same 512-slot Rust
peer ran in both comparisons. Medians of paired ratios can rank two arms
differently from their marginal median times. The component arm took
17.67 ms versus 17.44 ms with pairs alone, so these samples provide no
clear reason to enable components by default.

The signed and mainnet comparisons use a different, narrower clock that
excludes callbacks. The same two VM binaries were used in all four runs.
The [rollback control](../../../contracts/rollback.py) forces failure
after a successful swap in both directions. All three hosts discarded
44 provisional writes and eight events before matching a clean retry,
with both stock and tuned Rust peers.

## Sampling the current C build

[Native program counter samples](profile.json) cover repeated matched
128-transaction blocks. The Linux x86-64 helper brackets only the call
into the block driver, after a captured baseline and warmup. It requests
SIGPROF at 1,000 and 1,429 microseconds, aggregates both runs and resolves
the interrupted instruction to the nearest symbol. Scheduling, timer
granularity and inlining affect the percentages. These are flat samples,
not inclusive call trees or retired-instruction counts.

| Workload | Samples | Field and window functions | Division alone | CPU functions |
| --- | ---: | ---: | ---: | ---: |
| Payments | 1,626 | 56.4% | 7.1% | 25.0% |
| Rotating swaps | 2,206 | 11.2% | 1.9% | 58.1% |
| Double swaps | 2,234 | 8.8% | 1.8% | 58.1% |

The field group sums `fe_mul`, `fe_sqr`, `windows` and `felt_div`.
Division alone is a subset. The CPU group sums `cvm_run_hinted`,
`cvm_indirect`, `cvm_control` and `cvm_equation`. A faster division can
still help payments. For dense swaps the next experiment should target
the cost of operand loads and instruction dispatch. An experimental
dispatch byte was left out after inconsistent performance.

## Reproduce

On 26 December 2026 the comparison used logical CPU 5 of a shared AMD
EPYC 9V74 guest, Clang 19.1.7 and rustc 1.94.0 with fat LTO. Expect noise
on a shared host. Prepare the [pinned classes](../../../contracts/README.md#reproduce-the-live-comparison)
and the [fork](../window.md#reproduce) at
`f358b43cd5554214ccc314d3e473b9a5781ae79b`. Set EKUBO, ERC20, ACCOUNT,
PERSEVERANCE and CPU. From cairo-vm-c run the following commands.

```sh
set -eu
out=$(mktemp -d)
old=$(mktemp -d)
git -C .. archive c14e329067b7dd95127180db22247ba9fd3389b7:cairo-vm-c | tar -xf - -C "$old"
flags="-O3 -march=native -DCVM_USE_INT128"
for dir in "$old" .; do
    make -C "$dir" CC=clang-19 CFLAGS="$flags" all build/routes.so build/block.so
done
vm="$PERSEVERANCE/third_party/vendor/registry/cairo-vm-4.0.0"
cp -r bench/rust "$out/rust"
RUSTFLAGS="-Ctarget-cpu=native" CARGO_TARGET_DIR="$out/target" \
    cargo build --release --features perseverance,cairo-vm/pedersen-reuse \
    --config "patch.crates-io.cairo-vm.path='$vm'" \
    --manifest-path "$out/rust/Cargo.toml" --bin live
live="$out/target/release/live"
for profile in matched full off; do
    python3 -B bench/contracts/blocks.py "$EKUBO" "$ERC20" "$ACCOUNT" \
        --cpu "$CPU" --previous "$old" --live "$live" --rust-lock "$out/rust/Cargo.lock" \
        --peer perseverance --cache "$profile" --samples 9 --json "$out/$profile.json"
done
for n in 64 640; do
    taskset -c "$CPU" python3 -B bench/contracts/transfers.py --openzeppelin "$ERC20" \
        --cache-entries 512 --payments "$n" --samples 11 --public-selector \
        --live "$live" --json "$out/wallets-$n.json"
done
taskset -c "$CPU" python3 -B bench/contracts/trades.py "$EKUBO" "$ERC20" \
    --routes 8 --traders 32 --alternate --component-cache 512 --samples 11 \
    --interleave --live "$live" --json "$out/trades.json"
python3 -B bench/contracts/rollback.py "$EKUBO" "$ERC20" --live "$live"
make build/sample.so
python3 -B bench/contracts/profile_blocks.py "$EKUBO" "$ERC20" "$ACCOUNT" \
    --cpu "$CPU" > "$out/profile.json"
```
