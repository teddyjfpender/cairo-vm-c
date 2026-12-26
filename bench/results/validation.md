# What was checked

The live oracle used Lean 4.23.0-rc2 and the Cairo VM modules from
the PR base.
The historical Rust fixtures use 3.2.0. The independent release binaries
use [cairo-vm 4.0.0](../rust/Cargo.lock). The optional v4 classifier and
compressed public archives come from
the pinned CVM-216 source.
No external compiled classes or raw archives are checked in here.

## Independent observations

| Check | Result | Boundary |
| --- | ---: | --- |
| C interpreter and optimized execution | 31,200 prefixes | Same registers, memory and verdict |
| CPU execution against Lean | 4,990 cases | 1,496 successful, 3,494 rejected |
| C histories checked by Lean's CPU dispatcher | 143 accepted, 11 altered claims rejected | Includes five isolated contract frames and five padded runs |
| Full runner histories | 7 accepted, 36 witness mutations and 7 changed files rejected | First stop, resource counts, minimal padding, exact binary exports and page-zero AIR JSON |
| Lean axiom audit | 26 named theorems | Only the three standard dependencies allowed in [the test](../../tests/lean_axioms.py) |
| Builtin deduction and final validation | 1,137 cases | 12 kinds, including 96 Pedersen cases checked again with a table and a one-entry cache |
| Layout, initialization and relocation | 126 cases | 14 static layouts |
| Fixed memory success and failure cases | 844 | 135 successful and 709 rejected |
| Optional v4 decoder classification | 4,718,592 | 131,072 tag patterns at 36 offset combinations |
| CPU comparison with live Rust v4 | 8,752 cases | 53,504 steps, 1,033 rejection cases |
| Standalone C command | 7 fixtures and 32 binary comparisons | Both execution paths, 26 malformed inputs, budget and argument rejection |
| Binary exports and dense PIE interchange | 2 fixtures | Output and permissions fixtures, 2,060 and 79 trace rows |
| Proof mode with Rust | 5 fixtures | Trace and memory bytes, parsed AIR public inputs |
| Allocator wrappers | Zero calls inside tested intervals | 262,144 CPU steps and two further 32-trade batches for each cache configuration after warmup, plus two more blocks of each of six mixes |

These are overlapping test sets. Do not sum them as distinct executions.
The Rust comparisons start in ordinary deduction mode, then repeat with
the terminal memory held fixed. Two negative cases with frozen holes
report a missing cell earlier than the ordinary BLAKE write conflict or
unreduced QM31 operand. The original executions still require the Rust
diagnostic. The frozen replays require the same register prefix, rejection
point and memory, and agreement between the two C interpreters.

## Block scaling pass

The [block checks](blocks/README.md#what-the-checks-cover) extend the
earlier checks below. The [manifest](blocks/manifest.json) records
request, trace and receipt digests for the four new Lean workloads.
The 32-trade block uses full-width wallets, so its digest differs from
the earlier compact-address workload despite identical step counts.

## Whole batches

Follow the [workload instructions](../contracts/README.md#audit-the-actual-workloads-with-lean)
to regenerate the three application runs. For the separate 100-block
window, follow the [archive instructions](../../tools/lean_assigned.md).

| Workload | Frames | CPU steps | Input origin |
| --- | ---: | ---: | --- |
| Eight-route swap batch | 608 | 750,496 | 32 serial two-hop trades with synthetic deployed state |
| Same trades through OpenZeppelin | 640 | 791,264 | Account execution without validation |
| Signed Argent transaction | 5 | 4,415 | Public block 20,061,000, transaction 0 |
| Visible call frames | 3,340 | 3,629,063 | Reconstructed from 374 invokes in blocks 20,061,000–20,061,099 |
| Discarded execution | 497 | 484,793 | Reconstructed for 95 reverted invokes in that window |

Each set passed register replay to the first stop with both C engines,
Lean and Rust v4. The archive checker also reconstructed the request bytes
from the two streams and checked the public effects and discarded paths.
For the application batches the traced C interpreter under a Python host
emitted the register transcript. Both optimized native hosts matched each
frame's memory and terminal state. The assigned CPU replay reproduced the
transcript byte for byte.

The checks establish agreement on the supplied witnesses. The archive's
gas model and local execution context are restricted. These files are
reconstructions, with no claim to be original Blockifier traces. No theorem
here establishes full transaction semantics, C source refinement or the
validity of arbitrary syscall implementations.

## SHA-256 of the regenerated JSONL files

The response digest refers to the complete register stream, including
request identities. Compare it to `traced.jsonl` for the three application
runs and to `answers.jsonl` for all five runs.

| Workload | Requests | Responses |
| --- | --- | --- |
| Swaps | `0103242c593d0cf1708d01a415c6ec93d0117fa71b9302a7715e5068a2e3f917` | `fd9fcf18440942b9a055a04db3d47006ee5a368e8237550e43979e073a41a755` |
| Account | `250a0611e8bd9b63ede4d15ce29f12ddbcd80b36fc4dc4134f3b7014256d7f1f` | `0a0ecf601c94f3807cdf50f48df406f0c3554820605440131de6ae9d9a1e03c3` |
| Argent | `168e39e28936384f07d41b5597bc4fbfcabd3d478bdb4c5a40ce87dd49087d05` | `ad972a203528c3e2b9c5a1aafa18598e7fe0e118b72a42844055c0a6d8fe7c92` |
| Visible | `8240c10d550a9aa25487869b4b2d26a72ec07e8fb5968461653142d7bc46f389` | `c08d76578226c568194b9838d16117cbf2186656a4b0e109298282c5ec598037` |
| Discarded | `9450c779be71ea5b53b536ea139b3a6510a8300092ebf8d189ab07cd62c036a6` | `87975d9fa09f36aa685d8b1f1d0719122cdcafa35d45d2d2fb3ebf974a0ab60d` |
