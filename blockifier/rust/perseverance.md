# Connecting a node in shadow mode

[perseverance.rs](perseverance.rs) belongs at the node composition layer.
It depends on the private execution, canonical application and proving
crates. It leaves the C library, its Rust binding and the public oracle
independent of those crates.

## Selecting the Cairo VM checkout

By default Cargo uses the VM and Rust binding in this tree. To compare another
VM checkout from this repository root, use its headers, revert formatter and
Rust binding together. Both the oracle builder and the node link check supply
the Cargo path override when `CAIRO_VM_C` is set. A direct Cargo command needs both settings.

```sh
vm=$(cd ../cairo-vm-c && pwd)
CAIRO_VM_C="$vm" cargo test --locked --manifest-path blockifier/rust/Cargo.toml \
  --config "paths=[\"$vm/bindings/rust\"]"
CAIRO_VM_C="$vm" python3 -B blockifier/oracle/build.py --perseverance --bridge "$PERSEVERANCE"
```

The build rejects mixed VM ABIs. Supply the complete decoded Cairo 0 program,
including its attributes. ABI 2 refuses classes with custom error messages.
ABI 3 records their PC ranges. If a failure or its caller falls in a range,
the VM cannot reconstruct the class's message and the revert text is absent.
Use the native execution result for such a receipt.

## Candidate lifecycle

1. Run [Registry::execute](node.rs) with a pinned parent and
   `session.capture_execution_reads(true)`. Its standard-constants and
   class-installation restrictions still apply. For this consumer use
   ordinary fee-paying V3 account transactions. Keep the native path on
   unsupported configurations, impersonation, private hooks or L1
   payloads. A failed C candidate has no publishable prefix.
2. Pass `perseverance::Observe` to
   `mc_exec::candidate::execute_candidate_retaining` on that same parent,
   execution context and payload. Keep the returned candidate and witness
   together. A rejected attempt on its cache disqualifies the capture.
   The native transaction trees remain authoritative. The observer reads
   the live cache before aliases are allocated, so retain it with the same
   fault handling as the node's existing execution observer.
3. `perseverance::state_diff(&output)` produces a sorted
   `mp_state_update::StateDiff` suitable for the node's existing
   `FullBlockWithoutCommitments`. Classify deployment versus replacement by
   the prior class at the address, and migration versus declaration by the
   prior compiled hash of the **class identity**. Two classes with the
   same compiled digest can be declared and migrated in one block.
4. After normal header and commitment validation use
   `Pending::prepare(&output, &reader, &previous, &inputs, &native, witness)`
   with the exact `mc_db::ApplicationInputs` intended for persistence.
   This checks the proposed parent link, execution context, normalized
   diff, weights, transaction order, fee, gas, DA gas, ordered events,
   messages, revert text and hydrated witness. It binds the result to the
   owner's complete input identity. Keep it private in the candidate
   entry. A mismatch must not select C. Drop an unapplied candidate's
   pending value.
5. Keep normal node decision, application and recovery. Only the
   existing owner may persist canonical state. A successful staging
   result or a serialized identity is insufficient. After an owner-issued
   `ApplicationReceipt` and the journal's Applied mark, read both headers
   from the canonical database. Dispatch
   `pending.publish(&receipt, &applied, &previous, &store)` on the
   bounded capture writer, off the consensus thread. It consumes the
   pending value, checks the full identity, anchor and hash order, calls
   the node's own `ExecutionCapture::decode` and
   `ExecutionCaptureStore::publish`, and verifies the stored native object
   through `load`. Use the same directory as
   `SnosServiceConfig::with_execution_captures`. If capture or proving
   fails, use the service's replay path. Never repeat the canonical
   application because of a capture failure.

## Native receipt comparison

[Output::check_native](node.rs) checks the ordered C receipts against the
producer's native transaction information before either capture path can
stage them. It reports the first mismatching transaction index. It checks
hashes, fees, gas, DA, revert reasons and charged computation. It also
compares the fee inputs before transfer, including calldata, signature
and code lengths, proof presence, event sizes, message counters,
allocations and state update counts. It then walks the surviving call
trees in phase order. Each call binds to its parent,
callee, caller, selector, entry point type, metering mode, consumed gas,
status and returned words. Ordered events and messages bind to the call
that emitted them, even when two calls share a storage address.

Blockifier omits reverted execution subtrees. Their C calls remain local
diagnostics. The comparison still checks the revert, fee transfer, charged
reverted computation and all surviving effects. The native producer
remains authoritative for extra per-call data such as its storage tracker.
This check belongs to capture staging and is excluded from candidate timing.

The [opt-in benchmark](../oracle/full_receipts.md) collects VM frame detail
and constructs a separate C-origin native record for each supported invoke.
It checks all fields and both hydrated captures against independent execution.
It does not remove the production observer or change the publication rules.

## Link and compatibility check

After [the archive check](../oracle/window.md#durable-producer-captures),
run this from the cairo-vm-c root with the matching complete Perseverance
checkout and its normal build environment. The directories are the
independently verified windows, one per configuration. Supplying several
also checks the full decoded objects for equality across runs.

```sh
python3 -B blockifier/oracle/check_node.py "$PERSEVERANCE" \
  --replay "$PWD/blockifier/build/capture-replay.jsonl" \
  "$PWD/blockifier/build/capture-check"
```

The command generates a temporary Cargo project under `blockifier/build`.
It links the adapter against the checkout's actual crates and runs the
collision, binding, corruption and store tests. The replay test reruns
serial Blockifier on the recorded inputs. Before each finalization it
calls generate-pie's own `RetainedExecution::retain_borrowed`, checks
that an excluded attempt would fail, and binds the live result to the
verified anchor. It compares the entire typed object with each stored
capture. Serial Blockifier alone advances the parent. The test neither
edits the node checkout nor opens a live database.

An isolated source check exercised the generate-pie store, codec, parent
hydration and producer retention on both published Blockifier 0.21.0-rc.1
and the fork. All 100 captures matched the live producer on each run,
including 374 native transaction records. The consumer's header check
accepted the 99 complete parent/child pairs per run and rejected the
missing pre-window parent, altered state roots and reordered transactions.
The store source blob was
`19b1e8e97bef7fb535df196825c7931ccb9818b2` and the codec blob was
`ad8842e989ad3a688400497b6804e9a970f2ae14`. The declaration and
migration collision test also passed with the upstream state conversion.
The separate adapter type check used stand-ins for unavailable node
dependencies.
A complete node link, durable application/restart, SNOS replay versus
capture PIE comparison and rollout remain separate checks. This repository
does not change the running node or make C the default backend.
