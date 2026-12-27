# Paired execution against Perseverance's Blockifier

**128 signed Invoke V3 transactions took a median 82.28 ms in C and
178.82 ms in Rust.** This is a 2.17× ratio of median batch latencies.
The C path was faster in all 30 pairs at that size. The small batch
result is less consistent. This exercise compares two single-threaded
executors on an in-memory parent. A node replacement decision also needs
real block replay and the downstream commitment and OS checks.

These are historical results from before the move to interface 2. See
[the current paired benchmark](window.md#measurements-after-worker-reuse-and-vm-changes) for the signed rerun,
mainnet windows, node integration and remaining limits.

## What was measured

The reference was the tuned Blockifier crate and its patched Cairo VM
4.0.0 from Perseverance revision `66767a5856b4`. The isolated build checked
the selected source and resource blobs and locked dependency versions.
The drivers use public APIs and synthetic state. The private dependencies
are required to repeat that build. For a public control use
[upstream 0.21.0-rc.1](README.md) with Cairo VM 3.2.0. The table below
compares against the tuned build throughout.

The signed candidate test uses [the typed adapter](bridge.rs) and the
[bundled Cairo account and ERC20](../signed/README.md). A funded account
issues sequential payments. Every fourth Invoke overdraws the balance,
reverts, and pays its transaction fee. All signatures are checked by
executing the actual account CASM. A different nonce and digest are used
for each transaction. Cryptographic signing and class loading are setup.
The C clock includes translating native Starknet transaction types,
recomputing hashes, sampling EC hint witnesses and returning owned Rust
results. The baseline uses prehashed native transactions. Both engines
retain their respective execution results until after the clock stops.

Every signed pair checked the transaction hashes, execution status, fees,
gas and DA, ordered events and empty message lists. It also checked every
leaf of both state diffs, OS initial reads and all eight bouncer dimensions.
Both runs used the same binary and pinned fixtures. Times are medians in
milliseconds, pooling all samples. The paired ratio is the median of each
pair's Rust time divided by its C time.

## Measurements

### Signed candidates through the Rust adapter

| Transactions | Samples per engine | Rust ms | C ms | Rust / C | Median paired ratio | Faster pairs |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | 30 | 5.585 | 4.043 | 1.38× | 1.58× | 25/30 |
| 32 | 30 | 65.934 | 31.206 | 2.11× | 2.22× | 29/30 |
| 128 | 30 | 178.819 | 82.280 | 2.17× | 2.26× | 30/30 |

### Candidates with a dummy validator

| Transactions | Samples per engine | Rust ms | C ms | Rust / C |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 110 | 0.567 | 0.350 | 1.62× |
| 4 | 110 | 2.982 | 0.556 | 5.36× |
| 32 | 10 | 74.623 | 5.143 | 14.51× |
| 128 | 10 | 201.961 | 17.714 | 11.40× |
| 600 | 10 | 580.665 | 36.435 | 15.94× |

### Undeployed target with a dummy validator

| Transactions | Samples per engine | Rust ms | C ms | Rust / C |
| ---: | ---: | ---: | ---: | ---: |
| 128 | 10 | 79.191 | 7.857 | 10.08× |

### Signed deployment, transfer and reverting multicall

| Transactions | Samples per engine | Rust ms | C ms | Rust / C |
| ---: | ---: | ---: | ---: | ---: |
| 3 | 18 | 4.272 | 1.799 | 2.37× |

The last row is a separate transaction-loop comparison. It includes
a signed DeployAccount, a signed payment and a signed multicall whose
second leg fails. It excludes the bouncer and block finalization. The
dummy-validator tests run complete candidates and exercise a much cheaper
account. Their ratios should not be applied to signature-heavy traffic.

## Limits and reproducibility

* The comparison uses Starknet 0.14.4, blob DA, default admission limits,
  constant unit prices and one warm class pair. The state reader and
  class resolver are in memory. No node scheduler, networking, database
  latency, trie roots, proof generation or SNOS handoff are timed.
* **Class metadata matters.** The fork charges different step counts for
  computing CASM hashes. The tuned test uses `--use-rust-costs` to supply
  static costs when loading a class. The typed bridge also checks the
  range-check and Blake counts. No transaction output, fee, state diff
  or admission weight is imported into the C execution path. The public
  estimator was checked separately against 199 public and generated cases.
  Using it unmodified on the tuned fork would give incorrect block weights.
* This was a shared Linux x86-64 host, Intel Xeon Platinum 8573C, pinned
  to logical CPU 6. GCC 14.2 used `-O3 -march=native -DCVM_USE_INT128`
  and OpenSSL 3.5.10. Rust 1.101.0 used release mode,
  `RUSTFLAGS=-Ctarget-cpu=native`, and 16 codegen units.
  These are wall-clock samples. Host contention caused substantial scatter.
  In the first ten single-transaction dummy samples the ratio was 0.57×.
  An additional 100 samples gave 1.78×. The table pools both sets.
  A small-block latency guarantee would require dedicated hardware.
* Run [the build instructions](README.md) with `--bridge --full --fees`
  and the selected checkout. For this fork append `--perseverance` to
  the build command, and `--use-rust-costs` to the full and typed
  candidate comparisons. The commands below use `BIN` for the selected
  directory containing the release binaries.

```sh
o=oracle
for n in 10 20; do
    python3 -B "$o/signed_candidate.py" "$BIN/bridge" --use-rust-costs \
        --cpu 6 --counts 4 32 128 --rounds "$n"
done
python3 -B "$o/full/run.py" "$BIN/full" "$ACCOUNT" "$TOKEN" --use-rust-costs \
    --cpu 6 --counts 1 4 32 128 600 --rounds 5 --batches 2
python3 -B "$o/full/run.py" "$BIN/full" "$ACCOUNT" "$TOKEN" --use-rust-costs \
    --cpu 6 --counts 1 4 --rounds 25 --batches 4
python3 -B "$o/full/run.py" "$BIN/full" "$ACCOUNT" "$TOKEN" --use-rust-costs \
    --cpu 6 --counts 128 --undeployed --rounds 5 --batches 2
python3 -B "$o/compare.py" "$BIN/compare" --signed --cpu 6 --rounds 9 --batches 2
python3 -B "$o/report.py"
```

The [raw samples](results/) include the actual binary and fixture hashes.
[report.py](report.py) recomputes the tables from the checked-in data.
It verifies sample counts, recorded medians and ratios and checks the
identities of runs that are combined.
