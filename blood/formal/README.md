# Blood transaction proof checks

Run from the repository root with Python 3.10+ and either the `z3` executable on
`PATH` or the Z3 shared library on the system library path. Tested with Z3
4.13.3. No Python packages, Blood compiler, RPC endpoint or fixture files are
needed.

```sh
python3 -B blood/formal/check.py
python3 -B blood/formal/mutations.py -v
```

To inspect or replay the exact formulas, run

```sh
python3 -B blood/formal/check.py --emit build/smt
z3 build/smt/window-price.smt2
```

Each labeled pair must return `sat` for the premises and `unsat` after
adding the negated conclusion. A counterexample, inconsistent premises,
`unknown`, a solver error or a missing answer fails the check. Each
`check-sat` has a 30 second timeout. The negative controls change temporary
source copies to exercise both counterexample detection and source checks.

## What the solver checks

| Module | Connection to the implementation | Obligations |
| --- | --- | --- |
| [fees.py](fees.py) | Translates the signed guard, `charge_os`, `price_signed` and the arithmetic part of `window_price`. Reads 0.14.4 constants from [schedules.h](../../blockifier/schedules.h). | Exact u32 guard, u64 intermediate bounds, event fold, outbound L1 charges, OS overhead, resource maxima, allocation cost and gas totals. |
| [journal.py](journal.py) | Checks normalized bodies of the five storage primitives, the first-touch walk and alias assignment. Extracts table sizes and the limb comparisons in `eqf`. | Probe sequence, collision handling, undo induction, event truncation, net storage counts, alias freshness and reuse. |
| [transaction.py](transaction.py) | Translates the account class predicates and tip threshold. Reads limits from `read_invocation`. Checks selected action sequences in the transaction drivers and exact bodies of numeric helpers. | Account compatibility with [constants.h](../../blockifier/constants.h), fee coverage, nonce progression, paid revert, value conservation, narrowing and gas budgets. |
| [metering.py](metering.py) | Extracts syscall cost coefficients and checks selected gas forwarding and grouped execution actions. | Eleven syscall charges against the C schedule, forwarded gas conservation and step limits. |
| [chain.py](chain.py) | Checks the chain driver and frame swap actions. Translates the direct cache hit predicate. | Nonce isolation, height and delayed-key bounds, nested frame ownership cache collision handling, first-read validation, slot bitmap indexing, merge isolation and disjoint retry draw ranges. |

## Reading the results

The source translator handles a small expression language. It assigns a new
symbol to every arithmetic result, uses integer division by positive constants
and proves every translated u64 operation stays in range. The reference
equations are a manual transcription of the relevant parts of
[fee.c](../../blockifier/fee.c). The Keccak cost check covers successful rounds and the per-frame base.
The syscall checks compare affine cost
expressions over the supported argument lengths. They assume that execution
reaches the correct branch and charges it once.

The other checks are local lemmas over explicit state models. Exact body
checks reject unexpected changes to selected primitives. Ordered fragment
checks for longer functions can miss new code between the fragments. Review
both the model and the source whenever the control flow changes.

* **Storage.** Start with a valid table whose occupied buckets each identify
  one unique live slot. Check the probe rules separately for the 8,192
  and 65,536 bucket tables. Each limits live entries to half its size,
  keeping the one-based labels in u16. Every earlier probe on the path to a key must be
  occupied by a different key. For `n` live slots the first `n + 1` probes
  are distinct and within the table. At least one is empty by counting.
  Insertion preserves each older bucket and therefore each earlier probe
  prefix. Removing the newest insert recovers the preceding table. Reverse
  order matters for collision chains. Only exact 512-bit contract/key
  equality is a hit.
* **Rollback.** The inductive invariant is that undoing the newest-first
  suffix after a mark recovers the original logical values. The step permits
  repeated writes to the same index and child writes retained by a parent.
  Inactive slots represent zero and disappear on truncation. The event
  argument assumes append-only execution after a mark. Host counters and VM
  memory are outside this journal.
* **State changes.** With a unique slot per key, the first retained write
  supplies the original value. Pricing compares that value to the final
  state, skips the history contract and counts the payer slot once. The
  comparison uses the unsplit fee-count model in [state.c](../../blockifier/state.c)
  with history outside the C transaction. It assumes distinct initial
  account and deployment addresses. Alias lemmas assume valid prior aliases
  below the next counter and a sorted input. They do not verify heap sort or
  the population of the key list.
* **Pricing.** The profile uses blob DA without proof facts, code bytes or
  unlisted builtins. Window Invoke includes outbound L1 messages. The
  signed Invoke and DeployAccount fixtures have no messages and use unit
  prices and zero tip with u32 counts. Window Invoke assumes each aggregate
  count is below 2^40, calldata and signature lengths are each at most 4096,
  and the class-change checkpoint is in range. The proof covers supplied
  counts. Their derivation from an entire CASM run remains a separate
  obligation. Dynamic charges fit the reserved amount and the low 128-bit
  balance limb. The current bill narrows to u64 and rejects larger fees.
* **Settlement.** Validation and execution state are symbolic. Successful
  token code is assumed to debit and credit the stated amount. A paid revert
  retains validation, rolls back execution and consumes the nonce. Rejected
  candidates must be discarded. The signed driver restores its mark on a
  host fault. The window driver abandons the private candidate, which may
  already have emitted diagnostic rows. Its caller must reject the entire
  faulted window. Grouped stepping assumes a successful group consumes
  between one and the offered number of instructions. Returned gas must be
  no greater than the amount forwarded.
* **Continuous chain.** The nonce table starts with unique addresses.
  The model composes one successful transaction at a time with the
  settlement contract. Header hashes and initial openings are trusted
  inputs here. The delayed-key check covers height arithmetic only.
  Nested frames assume serial, properly nested calls, exclusive ownership
  of swapped vectors and a successful return. Each deeper swap preserves
  earlier saved frames. The cache allows arbitrary bucket collisions and
  assumes one valid entry per occupied bucket, exact prior results and
  deterministic hashing. It checks reuse independently of the hash
  algorithm.

The trusted base includes the Python translations, the correspondence
between the hand-written models and Blood, Z3, the compiler and runtime, and
the field operations used by the VM. These checks do not establish full
VM or Starknet equivalence. Keep differential replay and fault-path tests
alongside them.
