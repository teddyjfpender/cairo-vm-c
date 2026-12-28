# Resource accounting and fee checks

[fee.c](fee.c) has the rules of 15 Starknet versions. The reference is
[Blockifier v0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier/src/fee).
The public [constants of 0.14.4](https://github.com/starkware-libs/sequencer/blob/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json)
have SHA-256 `667326aa18078a851ba874e8316c9375a23efab5c0a8f7eceb530617ca046038`.
The fee-relevant fields also match the constants pinned by
[the mainnet harness](../tools/lean_archive.py). Each function takes
the rules as its first argument. `bf_schedule` finds them by the exact version string
of an authenticated header. A missing or unknown version returns NULL, which every
function rejects. No function has a version of its own.

The 15 supported versions span 0.13.0 through 0.14.5, including 0.13.1.1
and 0.13.2.1. [schedules.py](schedules.py) pins every input digest and
generates [schedules.h](schedules.h). No files are opened at runtime.
The generator separates the old explicit syscall gas prices from the OS
resource counters. From 0.13.4 it derives prices from resources. It also
preserves the old 200-step L1 rate, the two short-lived code price changes,
zero KZG overhead before 0.13.2 and the allocation and tip transitions.
The gas APIs price supplied counters, including any available proof cost.
They make no statement about envelope validity for historical blocks.

## Starknet 0.14.5

This version is not released, and its numbers are not final. The row here has those of
[sequencer 38ff83bf](https://github.com/starkware-libs/sequencer/blob/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier/resources/blockifier_versioned_constants_0_14_5.json),
the tag of the published crate `blockifier-v0.21.0-rc.1`. The file is the same at
[6c62a282](https://github.com/starkware-libs/sequencer/blob/6c62a282c0087bb098d8ab93b36f4fb54da1dfb5/crates/blockifier/resources/blockifier_versioned_constants_0_14_5.json),
the tag `APOLLO-0.14.5-RC.1`. The main branch has
[other numbers](https://github.com/starkware-libs/sequencer/blob/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/blockifier/resources/blockifier_versioned_constants_0_14_5.json)
under the same name (commit `8834bbc5`, 27 December 2026):

| OS steps | 0.14.4 | 0.14.5 at RC.1, used here | 0.14.5 on main |
| --- | ---: | ---: | ---: |
| Invoke | 4779 | 4788 | 4781 |
| Declare | 3938 | 3944 | 3941 |
| Deploy account | 4989 | 4998 | 4995 |
| L1 handler | 1329 | 1332 | 1320 |
| CallContract | 901 | 904 | 901 |
| Deploy | 1173 | 1176 | 1173 |
| LibraryCall | 874 | 877 | 874 |
| MetaTxV0 | 1307 | 1310 | 1310 |
| SendMessageToL1 | 127 | 127 | 128 |
| Proof versions | PROOF1, PROOF2 | PROOF1, PROOF2 | PROOF2 |
| SHA-256 of the file | `667326aa…` | `fdec494f…` | `d0058fb5…` |

Between the first two columns nothing else differs but the list of virtual OS programs,
and `test_fee.c` holds each of these numbers. When 0.14.5 is released, take its file,
put its SHA-256 into [schedules.py](schedules.py) and generate the table again. Until
then a block of 0.14.5 can only be compared with a Blockifier of the same commit, and
[node.rs](rust/node.rs) refuses any other.

**The limit of events.** Since [a7a0a47f](https://github.com/starkware-libs/sequencer/commit/a7a0a47fd53f)
0.14.4 allows 3,000 events, before that 1,000. The rule is for validation, execution and
the payment of the fee each, so a transaction can have more. The arrays of `bf_limits`
hold 1,000 per transaction, and one with more ends with `BF_LIMIT`, which is no verdict.
`bf_create` takes up to 9,000 in `BfLimits.events`, and so does the second worker of
[`BfHost.large`](README.md#what-cairo-vm-c-does-and-what-is-here). With it 3,000 events in
one execution are included and 3,001 are a paid revert, as in Blockifier.

## What the caller provides

Use separate `BfUsage` counters for VM resources and Sierra gas. A
Sierra-metered frame contributes gas. A CairoSteps frame contributes
instructions, holes, builtin instances and the syscall's OS overhead.
Count each subtree once. Arena counts exclude the initial segment header.
Reverting an account's execute phase drops its writes, messages, events,
holes and builtin counters, retaining charged steps and Sierra gas. A
reverted L1 handler uses an empty summary with only its inbound payload.
Keep the fee transfer outside all billable call counters.

State counts describe net changes before fee transfer. For an account
transaction, include the sender's low fee-token balance slot exactly once
and omit the fee-token address from modified contracts. Count net
zero-to-nonzero storage allocations separately. For an L1 handler, omit
the L1 origin from calldata length. Declare code size is in bytes.
`proof` is a presence flag and calldata includes any proof facts.
The fee routines assume structurally validated transactions and do not
authenticate proofs, derive the state diff or call a token contract.

## Calculation order

| API | Reference operation |
| --- | --- |
| `bf_fee_minimum_at` | `gas_usage::estimate_minimal_gas_vector` charges minimum DA and OS steps, including the historical KZG step estimate for both DA modes. |
| `bf_fee_pre_at` | `AccountTransaction::check_fee_bounds` and `verify_can_pay_committed_bounds` check amount, price and committed balance. Maximum commitments saturate at 128 bits. |
| `bf_fee_syscall_at` | `VersionedConstants` supplies the 36 OS rows, including per-word factors. The compiler prepays 10,000 gas. Keccak rounds pay the whole additional rate. OS accounting includes one base per frame that used Keccak. |
| `bf_fee_os_at` | `get_additional_os_tx_resources` computes transaction and optional KZG overhead. Each scaled primitive rounds up independently. |
| `bf_fee_gas_at` | `TransactionResources::to_gas_vector` combines archival, allocated state, messages, DA and computation. The most expensive aggregated Cairo primitive sets VM gas. |
| `bf_fee_compute_at` | `GasVector::cost` prices L1, L1 data and tipped L2 units. The returned fee is zero for Declare v0 and final L1-handler receipts. |
| `bf_fee_post_at` | `FeeCheckReport` compares quantities before balance. A resource overdraft returns a fee clipped per resource. A post-execution balance failure recommends the actual fee after rollback. |

All three block prices must be nonzero for monetary checks. Amounts and
counters are unsigned 64-bit. Prices, fee caps and both token balance
halves are unsigned 128-bit integers represented in the two low limbs of
a Felt. One price times one amount fits 192 bits, and adding three terms
stays below the Cairo prime. This lets the implementation use the VM's
field multiplication with an explicit 128-bit result check. The old V3
L1-only path uses ceiling division for discounted L1 data gas. Invalid
inputs and unrepresentable costs return distinct failures. A successful
fee calculation alone gives no permission to charge a transaction.

## Verification

```sh
make build/test-fee
build/test-fee
python3 -B blockifier/check_fees.py \
  "$SEQUENCER/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json"
```

The standalone C suite covers both DA modes, all four pricing modes,
rounding, a dominant builtin, a dominant opcode, minimum commitments,
clipped fees and arithmetic limits. The optional Python cross-check reads
the pinned JSON, tests every syscall at four lengths and compares 10,000
deterministic synthetic summaries with independent integer calculations.
For 6,000 of these inputs it checks the minimum gas vector, exact and
underfunded commitments, and recommended fees at the cap and one unit over.
These tests check the arithmetic given resource counters. The [paired
Rust driver](oracle/README.md) exercises the execution path separately.

For a direct differential run, build the optional [Rust fee
oracle](oracle/fees.rs). It receives the same raw counters and prices,
constructs upstream transaction resources, then calls
`TransactionResources::to_gas_vector` and `GasVector::cost`. The Python
checker compares every Rust result with the C gas, DA and charge.

```sh
python3 -B blockifier/oracle/build.py --fees "$SEQUENCER"
python3 -B blockifier/check_fees.py \
  "$SEQUENCER/crates/blockifier/resources/blockifier_versioned_constants_0_14_4.json" \
  --rust build/oracle-sequencer/target/release/fees
```

### Historical schedule differential

From the repository root, use the same pinned public checkout and fees
binary built above. The directory argument checks every version, including
the four-component versions. A single JSON file is one of 0.14.4. The Rust oracle takes the selected version from the runner,
looks it up in its own `VersionedConstants` and applies its effective tip.
Only the fee vector, DA vector and monetary result are compared to Rust.
Python independently checks syscall rows, OS resources and bound cases.

```sh
resources="$SEQUENCER/crates/blockifier/resources"
python3 -B blockifier/schedules.py "$resources" --check
python3 -B blockifier/check_fees.py "$resources" \
  --rust blockifier/build/oracle-sequencer/target/release/fees
```
