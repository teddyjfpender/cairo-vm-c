# Failure handling and historical replay

## Transaction outcomes

Decide whether to publish state from the `BfStatus` returned by
`bf_execute`. Read `bf_failure(executor)` before the next attempt for the
last available rejection, failed VM request or fee postcheck. A successful fee transfer leaves the original
execution failure intact. The view, the transaction and their diagnostic
all borrow the executor's storage. Copy the text before reusing the executor.

| Result | State effect in a committing mode | Evidence |
| --- | --- | --- |
| `BF_INCLUDED` | Commit after admission. | Receipt, calls, logs and resource counters. |
| `BF_REVERTED` | Roll back execution. Retain validation effects, nonce and fee where applicable. | Reverted gas and steps, fee status, failed calls and any VM diagnostic. |
| `BF_REJECTED` | Roll back all writes. | Phase, fee status and any VM diagnostic. |
| `BF_FULL` | Roll back all writes for the attempt. | Capacity phase. |
| `BF_LOCAL`, `BF_LIMIT`, `BF_UNSUPPORTED`, `BF_VM_ERROR`, `BF_INVALID` | Roll back the attempt. Abort the candidate. | Phase, any VM diagnostic and the host error. |

### Envelopes without a verdict

A gateway refuses these transactions of an account, but Blockifier has no such rule and
executes them. A block with one is not wrong, and this folder cannot say what it gives.
New blocks (`BF_CANDIDATE`) and `BF_PREFLIGHT` end with `BF_UNSUPPORTED`:

* a version other than 3, or bounds for L1 gas only,
* a data availability mode other than 0 for the nonce or the fee,
* paymaster data or account deployment data,
* no fee at all, so that `TransactionInfo::enforce_fee` is false: every bound times its
  price is zero, and there is no tip on L2 gas. Blockifier then checks no bound and no
  balance and transfers nothing. `BF_REPLAY` gives the same answer for it, except for the
  old forms that never had a fee.

The [Rust comparison](oracle/README.md) checks that Blockifier includes the V3 ones.
`BF_REJECTED` remains where Blockifier refuses too: a wrong nonce, signature or balance,
bounds below the minimum, and a sender that cannot be an address. A call from a
transaction of version 0, such as a message from L1, to the one class that Blockifier
refuses there gives `BF_UNSUPPORTED` as well.

### Outcomes in detail

An account validation panic has phase `BF_VALIDATE` and status
`CVM_PANICKED`. Cairo 1 prints the validation panic summary directly.
A Cairo 1 account that returns the wrong validation data has phase
`BF_VALIDATE` and status `CVM_RETURNED`. Its text includes the actual
retdata. Cairo 0 accepts any successful validation result.

A fee postcheck that reverts a successful execution has phase
`BF_POSTCHECK` and status `CVM_RETURNED`. The fee that is charged comes from the bill
before the rollback: what the bounds allow if one is exceeded, all of it if the balance
is too low. Its text uses the original fee,
resource amounts and balances before rollback. Nonce mismatches,
duplicate declarations and replay proof-fact errors record the transaction
phase, `CVM_RETURNED` and `BF_ROOT`. No VM frame owns those errors. Addresses
and nonces use 64 hex digits. Proof-fact error values use the full unsigned
decimal representation. A diagnostic can still be missing on a malformed
envelope, a fee precheck or failure to resolve a top-level class. The final status takes precedence over the diagnostic. For
example, the VM can stop on a protocol rule and the state reader can then
fail while fetching a value for the OS. This gives `BF_LOCAL`.

`BfFailure.first_call` is the base of this VM request in the transaction's
call list. Check `detail.call != CVM_NO_CALL` and bounds before indexing.
Rejected receipts deliberately omit the call list. `detail` still records
the location, reason, refused target and syscall supplied by the engine.
A panic has its own failure words and a zeroed `detail`. The formatter in
[revert_text.c](../examples/revert_text.c) handles supported panic and
protocol-stop traces. For instruction failures, the worker inspects the innermost
machine before clearing it. It can name integer assertion operands, code
and stack pointers, missing operands, failed return register writes and
several invalid operations. This cold path never invokes a hint or performs
a builtin deduction. The parser also distinguishes an invalid address
domain, Patricia key, block number, gas, deployment flag and parity bit
from a pointer or a missing word in the same cell. These cases use the
VM error and syscall error formats of the pinned Rust implementation.
Operand evidence is borrowed until the next request. Segment numbers
outside code and stack can differ from Rust. A missing builtin deduction,
a pointer with unstable numbering, or a malformed span may lack text. Long panic data takes precedence over
frames when applying Starknet's 15,000-character limit. See
[the formatter contract](../examples/revert_text.h). A consumer building
receipt commitments must recover missing text from an authoritative
executor. Substituting an empty string changes the commitment.

The optional `BfRevertSink` in `bf_candidate_with_reverts`,
`bf_run_candidate_with_reverts` and `bf_run_parallel_with_reverts` runs
after each ordered reverted receipt. Its index is the transaction's
index in the block. It borrows the diagnostic just for the callback.
Worker retries never publish speculative diagnostics. Discard every
staged receipt and diagnostic if the block fails, even at finalization.

The Rust `run_with_reverts` and `run_parallel_with_reverts` interfaces
return a `CandidateReport` with the candidate, scheduler statistics and
one owned `Revert` per reverted receipt. Missing text stays `None`.
The ordinary interfaces keep their existing layouts and skip this copy.

After `CVM_ENDED`, every access is marked undone. A write to a fresh slot
still triggers a read of its initial value in the transaction state. These
reads remain available to `bf_state_os_reads` after rollback, while the fee
and capacity calculation excludes the reverted execution's visits. No
event, message, class replacement, deployment or storage write escapes that
subtree. In [the VM tests](../tests/calls.c), a four-call chain covers every
panic mask, every depth of an additional protocol stop, and both execution
loops. [Transaction tests](test_calls.c) independently check the paid
revert, recovery of old values, failure of the reader, and preservation of
diagnostics across fee transfer.

## Historical execution

`bf_replay(executor, input, expected_hash, receipt)` checks the supplied
transaction hash with [the archive rules](tx.md) before running any class
and passes the verified hash through to the contract. `BF_REPLAY` without
this entry point computes the ordinary versioned hash. Both are for
authenticated replay inputs. Current account candidates and preflight still
require V3.

Candidates also admit v0 L1 handlers with a nonzero payment supplied by
the host. The node must validate the L1 message, its nonce and its fee
against the L1 provider. The message nonce enters the hash but does not
advance an account nonce. A reverted handler retains the inbound message
and OS costs. Execution calls, steps, events, outgoing messages, class
charges and storage writes are discarded. No L2 fee transfer is made.

* Cairo 0 Declare v0 skips account validation and nonce increment and
  charges no fee. Declare v1 uses account validation and fee transfer.
  Both write a declaration flag without a compiled class hash. The
  policy of 0.14.4 and 0.14.5 rejects redeclarations.
* Pre-account Deploy checks the derived address, accepts the authenticated
  Cairo 0 class carried by the transaction and executes its constructor.
  The old zero-fee Invoke v0 runs its explicit selector. These forms have
  no validation, nonce increment or fee transfer. A failure rejects the
  transaction. Attaching a modern bouncer to this historical path returns
  `BF_UNSUPPORTED`.
* For other older envelopes the fee, syscall, limits and class rules still
  use the selected protocol constants. The caller must choose a compatible
  window. There is no automatic reconstruction of every former schedule.

## Genesis replay

Use the CVM-216 `tools/oracle/fixtures/genesis.json.gz` capture. Its
compressed SHA-256 must equal
`d38605d52b1be7c59842288038ee16d32851c8a53bbac151d21a2b10dd9508e8`.
The archive stays outside this repository. From the repository root, run

```sh
make -C blockifier build/genesis.so
python3 -B blockifier/legacy/replay.py "$CVM216/tools/oracle/fixtures/genesis.json.gz"
```

The [replay driver](legacy/replay.c) starts from empty state, uses one
authenticated Cairo 0 class and executes the original envelopes. The
[checker](legacy/replay.py) compares transaction hashes, receipts, call
tree shape, callers, addresses, calldata, results, messages and state
diffs. It reconstructs the storage and contract Patricia trees from the
executor's writes. It also checks each transaction commitment, state
root, block hash and parent link. The archive checksum pins the class
bytes. The driver relies on that association with the known class hash.
The genesis window has one class, no account fee transfers and no
signatures. It covers blocks 0 through 99 and contains 1,588 transactions,
including 176 deployments.

Pass `--direct` to measure the same replay using direct Pedersen evaluation
for transaction hashes, fee keys and address derivation. Both paths keep
the VM's tables enabled. The default path reuses those tables via
`cvm_engine_pedersen`. The timer starts after loading the class and engine.
It includes executor creation, transaction execution and Python comparisons.
The extra commitment verification time is reported separately. This
comparison isolates a C optimization. Comparing against a production
Blockifier node requires timing the same workload and checks on that node.
