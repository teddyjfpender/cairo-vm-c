# Full receipts and execution captures

This comparison starts from cairo-vm-c PR #20 at `a18a79298094332c04abc2bf072bfdff27ac068e`.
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
