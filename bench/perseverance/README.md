# Comparison with Perseverance's cairo-vm

## Matched comparisons with the tuned fork

The [mainnet replay](results/window.md) checks 100 archived blocks, with
live fee inputs and state commitments. The [synthetic block report](results/blocks/README.md)
separates equal-capacity, disabled and larger C reuse tables. See the
[signed Ekubo workload](../contracts/signed_swaps.md) for account validation,
and the separate [field division](results/inversion.md) and
[Pedersen prefetch](results/prefetch.md) measurements for arithmetic costs.

## Historical primitive and signature baselines

The signature results below are from `a12166b`. The hash results come from the commit that added this paragraph.

Perseverance vendors cairo-vm 4.0.0 with faster EC_OP, square roots, Pedersen
and instruction paths. It is a stronger baseline than the published crate.
These runs compare it with the tables of [ec.h](../../include/ec.h).

26 December 2026. Perseverance `f358b43c`, base `14116cd`. One pinned core of a
shared 2-core Xeon at 2.10 GHz, GCC 13.3, Clang 18.1, rustc 1.100.1 with fat LTO.
21 interleaved samples. Native CPU flags and `CVM_USE_INT128` unless noted.
Rust uses native flags throughout. Raw data is in [results](results).

## Whole signed transaction

The Argent transfer of `captured.py`: validation, two token transfers and the
fee transfer. Every transaction carries a new signature by one test key, 16 per
sample. Median microseconds per transaction, frame installation excluded.

| C build | Stage | Perseverance | C before | C with tables | Perseverance / C |
| --- | --- | ---: | ---: | ---: | ---: |
| Clang | validation | 382 | 527 | **168** | 2.31× |
| Clang | all | 833 | 650 | **286** | 2.89× |
| GCC | validation | 378 | 598 | **225** | 1.72× |
| GCC | all | 821 | 729 | **359** | 2.30× |
| GCC, strict C89 | validation | 391 | 783 | 421 | 0.95× |
| GCC, strict C89 | all | 846 | 946 | 595 | 1.44× |

Before the tables, this VM was slower than Perseverance at validation.

Perseverance is driven as its Blockifier drives it: a new runner per call over
the shared program, hints bound to the class, `run_until_pc`. With
`CVM_STEPWISE=1` the harness steps instructions itself over a warm decode
cache. That took 668 µs without installation and 1,421 µs with it, so the
ratio for the whole transaction is 2.3× against its best loop time here.

## Builtin and hint calls

Median nanoseconds, through each VM's own builtin deduction.

| Case | Perseverance | C before | Clang | GCC | Strict C89 |
| --- | ---: | ---: | ---: | ---: | ---: |
| EC_OP, new base | 104,231 | 121,663 | 63,204 | 89,805 | 188,918 |
| EC_OP, generator | 25,085 | 124,209 | 18,850 | 24,905 | 51,203 |
| EC_OP, known key | 33,635 | 124,090 | 24,660 | 33,368 | 102,299 |
| FieldSqrt, residue | 17,820 | 53,087 | 7,324 | 11,296 | 32,586 |
| FieldSqrt, nonresidue | 25,254 | 59,741 | 10,038 | 16,791 | 43,988 |

Perseverance and "C before" are from the Clang run. The strict C89 run was
disturbed during its known key case, where Perseverance also slowed to 52,942.

## Hashes

Run `hash` the same way as `cvm-perseverance-curve`. Every output is checked
against the other implementations first. Medians of 41 rotated rounds, in
nanoseconds. `types_core` is starknet-types-core 0.2.4, which Starknet nodes in
Rust use. `blake2s_simd` 1.0.5 is given bytes already encoded, so it does less
work than the others. Raw data is in `results/hash-*.jsonl`.

| Case | Unit | Clang | GCC | Strict C89 | Perseverance | types_core | blake2s_simd |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| BLAKE2s compression | block | 90 | 98 | 115 | 164 | | |
| BLAKE2s VM instruction | instruction | 176 | 174 | 200 | 1,081 | | |
| One message of 2,000 felts | block | 112 | 116 | 125 | | 152 | 91 |
| Trie level of 1,024 pairs | pair | 19 | 23 | 141 | | 267 | 28 |
| 256 messages of 1 to 290 felts | block | 39 | 43 | 134 | | 205 | |
| Pedersen | hash | 11,888 | 17,725 | 27,397 | | 32,238 | |
| Poseidon permutation | permutation | 3,753 | 6,090 | 10,167 | | 7,056 | |

The Clang row is its quieter first run. Its repeat shows host noise of up to
1.7× in all columns of some rows. Before this round, Pedersen took 15,254 ns and
Poseidon 7,537 ns with Clang, and the C89 Poseidon is still slower than Rust.

## Limits of the historical primitive and signature measurements

* The hosts around both VMs are this repository's bounded benchmark hosts. The
  Rust one has its own hint code, some of it on big integers. Neither is
  Blockifier, and state access, resource accounting and fees are absent.
* The instruction case runs 1,000 BLAKE2s instructions with fresh output
  cells in each VM. Perseverance steps them with `step_instruction`.
* Perseverance's cross-call Pedersen reuse and this VM's result cache are off.
* `RandomEcPoint` draws from the same supplied points on both sides.
* The Lean checks do not cover `ec.c`. Its evidence is `tests/ec.c`, which
  compares it with `cvm_ec_op` and `felt_sqrt`, and the runs above.

## Reproduce

Run from `cairo-vm-c/`. `PERSEVERANCE` is a checkout, `FIXTURES` the directory
described in [the contract guide](../contracts/README.md).

```sh
VM="$PERSEVERANCE/third_party/vendor/registry/cairo-vm-4.0.0"
PATCH="patch.crates-io.cairo-vm.path='$VM'"
export RUSTFLAGS="-Ctarget-cpu=native" CARGO_TARGET_DIR="$PWD/build-perseverance"
FLAGS="-O3 -march=native -DCVM_USE_INT128"
make CC=clang CFLAGS="$FLAGS -mprefer-vector-width=512 -DCVM_USE_SIMD" all build/routes.so build/test-ec
./build/test-ec

FLAGS="$FLAGS -mprefer-vector-width=512 -DCVM_USE_SIMD"
for x in probe opcode; do clang -Iinclude $FLAGS -c bench/perseverance/$x.c -o build/$x.o; done
CVM_BUILD="$PWD/build" cargo build --release --config "$PATCH" \
    --manifest-path bench/perseverance/Cargo.toml
"$CARGO_TARGET_DIR/release/cvm-perseverance-curve" 21
"$CARGO_TARGET_DIR/release/hash"

# Work on a copy. The patch rewrites the lock file of the stock baseline.
cp -r bench/rust "$CARGO_TARGET_DIR/live"
cargo build --release --features perseverance,cairo-vm/pedersen-reuse --bin live --config "$PATCH" \
    --manifest-path "$CARGO_TARGET_DIR/live/Cargo.toml"
python3 -B bench/contracts/signatures.py "$FIXTURES" \
    --live "$CARGO_TARGET_DIR/release/live" --samples 21
```
