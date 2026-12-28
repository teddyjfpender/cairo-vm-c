# Full receipts and execution captures

## Compiled execution and owned captures

These results use [d1d445f](https://github.com/teddyjfpender/cairo-vm-c/commit/d1d445fa97f82a9ac5aa770ecb4bcf2352cc0bc0)
and Perseverance `baafacf8c9a62832d825d9c4b7d08b05399e36e4`.
The compact baseline and kernel measurements live on the
[integrated branch](https://github.com/teddyjfpender/cairo-vm-c/blob/perf/compiled-runs-blockifier/bench/crypto/compiled-runs/kernels.md).
Compare within each timed profile. The compact benchmark does less work.

Each profile ran three fresh traversals of blocks 20,061,000 through
20,061,099 with 374 transactions, including 95 paid reverts. Execution-only
always ends at complete native records. Its two series are repeats with
the same code path. The capture policy affects only the capture rows.
The clocks exclude class loading, audits, publication, persistence and
proving. The fork uses chained OS pricing. Measurements used GCC 14.2,
Rust 1.101.0, native CPU builds, the default allocator and an Intel Xeon
Platinum 8573C. Serial execution used CPU 5 and four workers used 2,5,6,7.

| Profile | Workers | C ms | Rust ms | Rust / C |
| --- | ---: | ---: | ---: | ---: |
| Execution only, borrowed series | 1 | 257.04 | 1279.61 | 4.978× |
| Capture, borrowed | 1 | 384.13 | 1470.42 | 3.828× |
| Execution only, borrowed series | 4 | 317.48 | 1323.67 | 4.169× |
| Capture, borrowed | 4 | 409.78 | 1497.86 | Unscored |
| Execution only, owned series | 1 | 258.19 | 1320.96 | 5.116× |
| Capture, owned | 1 | 332.14 | 1345.16 | 4.050× |
| Execution only, owned series | 4 | 318.75 | 1347.30 | 4.227× |
| Capture, owned | 4 | 345.83 | 1417.91 | Unscored |

| Serial capture phase | C borrowed ms | C owned ms | Rust borrowed ms | Rust owned ms |
| --- | ---: | ---: | ---: | ---: |
| execution witness | 276.470 | 294.804 | 1362.023 | 1308.773 |
| retain | 73.509 | 0.157 | 73.573 | 0.232 |
| encode | 35.385 | 37.355 | 34.013 | 36.625 |
| total | 384.126 | 332.138 | 1470.417 | 1345.156 |

On the signed 128-transaction fixture with 32 paid reverts, each complete
capture was 732,995 bytes. Across 11 checked rounds after warm-up,
borrowed execution measured 5.19× and capture measured 4.18× while
owned execution measured 5.66× and capture measured 5.30×.

Each serial traversal encoded 7,847,678 bytes per engine with equal
decoded bodies. Hash map iteration can yield different byte order. Each
four-worker capture had authenticated speculative reads on the Rust
side. The workload differed, so those clocks are diagnostic only.
Totals are medians of whole traversals. Individual phase medians need
not sum to the total. The shared host introduced run-to-run variation.

The serial C retention phase went from 73.509 ms to 0.157 ms. The
ratio using the raw medians is 468.74× for retention alone. The complete
C workload fell by 13.53% from 384.126 to 332.138 ms. Moving ownership
does not eliminate encoding and checksumming.

As a separate publication test, both policies wrote all 100 captures
through the verified-anchor handshake to fresh private directories.
The Rust decoder accepted all 200 frames. Each pair matched in every
typed field, including the ordered call trees and access logs.
Comparing JSON arrays directly would reject valid differences in the
iteration order of `HashSet` fields such as `accessed_storage_keys`.
Arbitrary arrays must retain their order. The matching check uses
Blockifier's native types, without sorting transactions or reads.

### Choosing a retention policy

The default retains borrowed records with the current producer's JSON
round trip. Use `--owned-receipts` when both producers can transfer their
records. In the adapter, `Retained::retain_owned` takes `OwnedNative` and
uses the same height, count, excluded-attempt, witness and candidate checks
as `Retained::retain`. Both keep the identity and application gates.
The node's existing borrowed handoff remains the default. No change to
the live Perseverance application or database is implied.

Both measured arms use the same policy. The owned clock includes moving
the complete records into the capture body and encoding the checksummed
frame. After both timers stop, the comparer decodes the frame, requires
equality to the original body and hands the originals back for independent
C versus Rust comparison. The verification step cannot reconstruct
omitted fields. Detached publication still requires the shadow result
and the verified-anchor handshake. An execute-only retry now discards
speculative access records along with the speculative calls. A forced
conflict tests success and paid revert. A planted omission must fail.

To repeat on the pinned fork, set `PERSEVERANCE` and `ORACLE` as below.
Use allowed CPU numbers on your machine and run from this repository.

```bash
set -eu
export CFLAGS="-O3 -march=native -DCVM_USE_INT128 -DCVM_USE_SIMD -DCVM_USE_MMAP"
export RUSTFLAGS="-Ctarget-cpu=native" CARGO_PROFILE_RELEASE_CODEGEN_UNITS=16
unset MALLOC_ARENA_MAX MALLOC_TRIM_THRESHOLD_ MALLOC_MMAP_THRESHOLD_
export CAIRO_VM_C="$PWD" CARGO_TARGET_DIR="$PWD/blockifier/build/measured"
make -j4 all build/meter.so
make -j4 -C blockifier CVM="$PWD" build/genesis.so mutations
python3 -B blockifier/oracle/build.py "$PERSEVERANCE" --perseverance --bridge --fees --full
run_capture() {
    taskset -c 2,5,6,7 python3 -B blockifier/oracle/full_receipts.py "$CARGO_TARGET_DIR/release" \
        --chained-os --oracle "$ORACLE" --workers 1 4 --serial-cpu 5 --trials 3 --rounds 11 "$@"
}
run_capture --owned-receipts > owned.json
run_capture > borrowed.json
```

The [integration workflow](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52310081949)
also exercises both policies against the public Rust release on signed inputs.
The two comparators have different VM versions.
On that public 128-payment fixture, seven checked rounds measured
17.26× for borrowed capture (23.333 vs 402.746 ms) and 20.09× for
owned capture (17.875 vs 359.061 ms). These synthetic numbers do
not measure Perseverance or mainnet throughput.

## Earlier public comparison

The original comparison starts from cairo-vm-c PR #20 at `a18a79298094332c04abc2bf072bfdff27ac068e`.
Round two's 4.07× serial result timed compact C receipts against native Rust
execution info and excluded retention. Leave those samples in their original
category. Perseverance PR #1185 measures time shares on the same 374 invokes.
Its 88% VM share and estimated speedup do not measure this patch.

## Reproduce on Linux

Use Python 3.11+, Cargo, C89, pthreads and OpenSSL. From the repository root,
the public smoke test needs only the two checked-in signed classes and Cargo
dependencies. The last command verifies the original compact signed path.

```sh
set -eu
make -C blockifier -j4 check
export CARGO_TARGET_DIR="$PWD/blockifier/build/public-target"
python3 -B blockifier/oracle/build.py --public
bin="$CARGO_TARGET_DIR/release"
python3 -B blockifier/oracle/full_receipts.py "$bin" --rounds 7 > public-full.json
python3 -B blockifier/oracle/signed_candidate.py "$bin/bridge" --counts 128 --rounds 7
```

For the fork use a prepared Perseverance checkout at #1185
(`2c1c36c70fdc6f9656471e31a9ee15365a09768c`), with its own Cargo routing.
Use the trusted CVM-216 oracle directory containing `state.py` and `fixtures/`.
The three pinned compressed archive digests match #1185. The verifier checks
the updater and openings too. Without the archive omit `--oracle "$ORACLE"`
to run only the signed comparison. Use at least four allowed CPUs for the
default window widths, or pass `--workers 1` for serial only.

```sh
set -eu
make -j4 all build/meter.so
make -C blockifier -j4 all build/genesis.so
export CARGO_TARGET_DIR="$PWD/blockifier/build/fork-target"
python3 -B blockifier/oracle/build.py "$PERSEVERANCE" --perseverance --bridge --fees --full
bin="$CARGO_TARGET_DIR/release"
python3 -B blockifier/oracle/full_receipts.py "$bin" --chained-os \
  --oracle "$ORACLE" --workers 1 4 --trials 3 --rounds 7 > fork-full.json
```

For one window traversal or detached, independently verified
captures, run the driver directly. The destination must be new.

```sh
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
  --pair --chained-os --workers 4 --rust-workers 4 --audit-reads --full-execution-only
python3 -B blockifier/oracle/window.py "$ORACLE" "$bin/fees" "$bin/window_rust" \
  --pair --chained-os --workers 1 --rust-workers 1 --full-receipts \
  --capture-dir blockifier/build/full-checked --record-input blockifier/build/full-input.jsonl
```

Omit the two full-mode flags for the old window comparison. The old
[acceptance program](acceptance.py) rejects full results. The new program
rejects mixed worker counts, missing phases and inconsistent totals.

## Public signed measurement

[CI run 52182545724](https://github.com/teddyjfpender/cairo-vm-c/actions/runs/52182545724/job/161363197720)
at `6e8aa07` used published Blockifier 0.21.0-rc.1, cairo-vm 3.2.0 and
Rust 1.97.1 on a single allowed x86-64 CPU. Seven paired rounds each produced
732,995 bytes per arm and equal decoded records and witnesses. This is a
synthetic signed workload. No mainnet or Perseverance timing is inferred.

| Median per 128 transactions | C + typed adapter | Public Rust |
| --- | ---: | ---: |
| Execution with witness | 23.744 ms | 319.733 ms |
| Borrowed retention | 4.827 ms | 4.954 ms |
| Framing and checksum | 2.517 ms | 2.340 ms |
| Total | 31.246 ms | 327.034 ms |

The ratio of total medians was 10.47×. A follow-up with separate processes
for execution and capture showed implausibly lower Rust execution time with
capture on. The signed comparison now interleaves both profiles in one process.
Use the measured retain and encode intervals for those costs. Differences
between independent medians also reflect runner and allocator variation.
Compact comparisons use their own driver.

## What each pair produces

| Profile | Work inside both clocks |
| --- | --- |
| Compact | Existing asymmetric comparison, unchanged by default |
| Full execution only | Hashing, transaction conversion, validation, execution, fees, admission, finalization and owned native transaction records |
| Full capture | Full execution plus pre-finalization read collection and hydration, borrowed-result retention and a complete checksummed PVEXCAP1 buffer |

The full signed fixture runs 128 V3 payments with 32 paid reverts in each
profile. Each gets a checked warm-up before reporting. The two engine orders
and two profile orders cycle through all four combinations. See
`signed.execution_only`, `signed.summary` and `signed.capture_first`. Signing, class compilation and digest
verification happen before timing. Each arm hashes each transaction again.
Each round starts at the same immutable parent. The synthetic block anchor is only for
framing. These bytes cannot be published as a mainnet capture.

In [receipt_pair.rs](receipt_pair.rs), each arm receives only its parent,
transactions and context. The C clock includes the binding, registry and
[typed reconstruction](../rust/full.rs). The VM preserves calldata, gas before
the entry charge, own VM counters, syscall usage and ordered access values
before reuse. Per-worker buffers grow on demand and are bounded by the session
limits. A stale retry resets the log. Only an ordered receipt emits detail,
and failure drops the candidate, including any already staged prefix.
Per-call trackers preserve repeated reads and count written keys. A failed
nested call keeps its tracker but loses its effects. A paid top-level panic
produces a structured stack and drops the execution subtree. Validation and
fee transfer survive. No Rust executor runs inside the C timer.

The capture profile reports three intervals per arm. `execution_witness_ns`
includes raw read collection before alias allocation and witness hydration.
Rust hydrates the live state, C uses its pre-finalization log and the pinned
parent. `retain_ns` includes the same per-record JSON copy used by the
producer's borrowed path. `encode_ns` includes framing, serialization and
SHA-256. `total_ns` is their sum. Each arm operates solely on its own
records. Timed encoding uses an untrusted anchor as framing metadata only.
No receipt or expected diff is passed to execution.

Checks, extra serial audits, signing, class loading, independent trie work,
filesystem I/O, database application, networking, SNOS and proving are
outside both timers. Each traversal starts a new process, alternates the
first arm by block and uses matching worker limits and CPU affinity. The
signed fixture alternates by round. The report includes raw samples, output
sizes, hashes and ratios of medians of complete paired runs. It never sums
phase medians to derive a total.

## What must agree

* Every ordered hash and entire typed TransactionExecutionInfo, including
  resources, phase trees, local counters, trackers, events, messages and
  structured reverts. Both encoded copies must decode losslessly. Map
  iteration order can differ. A changed tracker or syscall map must fail
  even if a compact receipt is unchanged.
* Both finalization summaries, compressed and uncompressed state changes,
  bouncer weights, gas maps, migration and OS reads. The original independent
  compact checks still run. A one-unit balance change and a missing balance
  are exercised at the first height, outside timing.
* The Python verifier authenticates class and state openings and recomputes
  roots, commitments and block hashes for heights 20,061,000–20,061,099.
  Full capture feeds C's own receipts and diff to that verifier. Publication
  still requires the shadow check, verified anchor and ordered hashes, and
  the writer reopens the result. Production node authorization is unchanged.
* For parallel Rust, an extra untimed serial execution must match C's
  witness exactly. Every extra parallel read must match the authenticated
  parent. The timed capture is never repaired from the audit. When an extra
  read changes the capture, the report keeps diagnostics and omits the
  full-capture ratio. Full execution without capture has its own traversal.

This is a benchmark for the window's paid Cairo 1 Invoke V3 profile. Cairo 0,
non-panic VM stops and fee postcheck reverts are outside the typed conversion.
Unsupported inputs or any mismatches abort the comparison. The regular
[shadow adapter](../rust/perseverance.md) still requires native execution.
The benchmark does not establish production replacement or proof parity.
