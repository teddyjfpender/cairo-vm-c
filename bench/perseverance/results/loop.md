# Live CPU loop comparison

On 26 December 2026 the optimized build reached a median paired **2.933×**
on 100 consecutive archived mainnet blocks and **3.889×** on 32 signed
two-hop Ekubo swaps. The 10× goal remains open. The densest 25 blocks
accounted for nearly 80% of mainnet steps and reached 3.079×.

The [raw observations](loop.json) contain every pair from the first
complete before/after batch. The run stopped for reporting before a full
reverse-order replication and the separate native-clock diagnostic were
available. The shared host was busy. The Rust clock also moved between
batches, particularly on swaps. Treat the before/after changes as
preliminary. No outliers were dropped within either batch.

## Paired thread CPU time

Divide the Perseverance time by C within each pair, then take the median.
The engine medians are independent. Times cover the entire stated workload.

| Workload | Revision | Pairs | C median (ms) | Perseverance median (ms) | Paired median | Pair range |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 100 blocks | `145f5e06` | 4 | 629.216 | 1473.617 | 2.351× | 2.258–2.547× |
| 100 blocks | `e8bcc2d9` | 4 | 441.782 | 1326.335 | 2.933× | 2.744–3.221× |
| 32 signed swaps | `145f5e06` | 12 | 63.419 | 177.763 | 2.765× | 2.318–3.962× |
| 32 signed swaps | `e8bcc2d9` | 12 | 54.039 | 202.126 | 3.889× | 2.485–5.306× |
| Account validation only | `145f5e06` | 12 | 11.413 | 13.127 | 1.156× | 0.691–1.772× |
| Account validation only | `e8bcc2d9` | 12 | 9.313 | 12.491 | 1.342× | 1.132–2.796× |
| Execution after validation | `145f5e06` | 12 | 49.446 | 164.996 | 3.181× | 2.542–4.514× |
| Execution after validation | `e8bcc2d9` | 12 | 44.725 | 189.531 | 4.455× | 2.663–5.829× |

### Distance to 10×

Times divide each engine's median by the full step count. The last column gives the uniform cut to C time needed for a median paired ratio of 10×, holding the peer fixed.

| Workload | C (ns/step) | Perseverance (ns/step) | 10× budget (ns/step) | C time to remove |
| --- | ---: | ---: | ---: | ---: |
| 100 blocks | 107.39 | 322.41 | 32.24 | 70.7% |
| 32 signed swaps | 66.36 | 248.23 | 24.82 | 61.1% |

### Paired medians by execution order

Both drivers alternate which engine runs first. Order starts over for each batch.

| Workload | Revision | C first | Perseverance first |
| --- | --- | ---: | ---: |
| 100 blocks | Before | 2.351× | 2.403× |
| 100 blocks | After | 2.983× | 2.933× |
| 32 signed swaps | Before | 2.833× | 2.544× |
| 32 signed swaps | After | 4.189× | 3.468× |

### Mainnet by step count

Each group contains 25 blocks ordered by Cairo steps, breaking ties by height. Each ratio uses the sum of the 25 clocks per engine, then the median over pairs.

| Steps per block | Transactions | Total steps | Before | After |
| ---: | ---: | ---: | ---: | ---: |
| 1,718–1,718 | 25 | 42,950 | 1.877× | 2.421× |
| 1,718–7,834 | 45 | 117,810 | 2.058× | 2.394× |
| 7,834–57,148 | 81 | 672,041 | 2.265× | 2.690× |
| 57,567–380,314 | 223 | 3,281,055 | 2.470× | 3.079× |

## Scope and reproduction

Both processes ran on logical CPU 6 of an AMD EPYC 9V74 guest. Both C
libraries used Clang 19.1.7 with `-O3 -march=native -DCVM_USE_INT128` and
the same strict C89 options. The baseline was
`145f5e062e90846724f171cc9437d8e52f79c3dd` and the timed candidate was
`e8bcc2d94e8d50a1c676be02660ec778c715e7f2`. Both used the same Rust
peer built from Perseverance `f358b43cd5554214ccc314d3e473b9a5781ae79b`.
Both engines started each block with 512 fresh Pedersen reuse slots.

The original thread CPU clock measures the VM, builtin deduction and hints
between syscall callbacks. C retains Python/ctypes crossing overhead.
Installation, host work, transport, final checks and trie operations sit
outside the measured scope. This is a VM comparison under a shared host.
It does not measure whole-node throughput.

The [window](window.md) covers heights 20,061,000–20,061,099. Both
engines reproduced the chronological evidence for 374 transactions,
including 95 reverts. The host checked all 374 pre-fee gas vectors and
recomputed 100 final roots from matching committed changes. The [signed
workload](../../contracts/signed_swaps.md) runs OpenZeppelin validation
and execution for 32 distinct traders over eight synthetic routes. It
checks invalid signatures and nonce replay and excludes fee transfer.
The signed driver runs one untimed warmup per engine per batch.

Run `make check-results` from `cairo-vm-c/` to check the tables, reconstruct
the full reports using [window.json](window.json) and
[blocks/signed.json](blocks/signed.json), and match the commits and library
hashes in the separate [instruction estimates](ic/README.md). The comparison
requires all non-clock observations to reproduce exactly, including
per-block cache counts, receipts, roots and the rejected signed journals.

For a new run, use the pinned inputs and peer from the linked guides.
Set `before` and `after` to the two exported `cairo-vm-c` directories.
Use absolute paths and a fresh output directory. The driver expects the
pinned executable and baseline build hashes. Other machines can use the
individual workload drivers directly. By default the combined driver also
runs the second batch with the candidate first.

```sh
set -eu
for tree in "$before" "$after"; do
    make -C "$tree" CC=clang-19 CFLAGS="-O3 -march=native -DCVM_USE_INT128" \
        all build/routes.so build/window-meter.so
done
python3 -IB bench/measure_loop.py --before "$before" --after "$after" \
    --commit e8bcc2d94e8d50a1c676be02660ec778c715e7f2 --cpu "$CPU" \
    --fixtures "$oracle/fixtures" --oracle "$oracle" --constants "$constants" \
    --artifacts "$src/target/release" --openzeppelin build/erc20.casm.json \
    --account build/account.casm.json --live "$out/target/release/live" \
    --output "$out/paired"
```

See [the CPU checks](../../../docs/loop.md) for the Lean execution
relation, the compiled paths exercised, and the limits of these guarantees.
