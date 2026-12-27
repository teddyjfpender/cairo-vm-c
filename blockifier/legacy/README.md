# Cairo 0 classes

Use `cvm_legacy_compile` on the original program words with the class builtin
list on every entry and typed hints in PC order. Use `CVM_BY_STEPS` for the
resulting image. It shares the engine, worker, state journal, step budget and
receipt format with CASM. Only the entry and return layouts, hint set and
syscall packets differ. The first zero-selector entry of an entry type
provides the default implementation when it comes first in that type's list.

The Rust loader is `blockifier_c::legacy::compile_with_costs`. Pass an
authenticated class with a decompressed program object. Set
`Resolved::sierra` to false and `migration` to None. The estimated hash
resources follow `CompiledClassV0` in Blockifier. The Python loader in
`compile.py` also accepts the compressed RPC program for replay tests.

The loaders resolve AP tracking once. They accept the exact standard hint
texts in `hints.json`, the corresponding arithmetic constants in
`constants.json`, and the direct and indirect AP/FP references documented in
`engine.h`. Additional hint dialects require more typed handlers or verified
translations. Unknown source and unsupported expressions fail before execution.
The Python replay also accepts the exact signed division hint described below.
The replay driver verifies class hashes before calling the loader. Neither
loader executes Python from a class.

From the blockifier directory run `make build/test-legacy && build/test-legacy`.
The test exercises all 18 deprecated syscalls, mixed calls in both directions,
the default entry point, ERC20 transfers, validation restrictions, step
exhaustion and malformed programs on the fast and checked VMs. The additional
usage counters after `CVM_SYS_COUNT` are for OS resource accounting. Cairo 0
does not consult the CASM gas price table for a syscall.

## Fixture provenance

Copyright 2023 StarkWare Industries Ltd. Distributed under the Apache License
2.0, reproduced in [LICENSE](LICENSE). The source is the public
[sequencer repository at blockifier-v0.21.0-rc.1](https://github.com/starkware-libs/sequencer/tree/38ff83bf3baa20e5e9a3e4060efd0015d11c91c4/crates/blockifier_test_utils/resources).
Under `feature_contracts/cairo0/compiled` the inputs are the following files.

| Local fixture | Upstream input |
|---|---|
| account.json | account_with_dummy_validate_compiled.json |
| block.json | block_info_test_contract_compiled.json |
| other.json | test_contract2_compiled.json |
| proxy.json | delegate_proxy_compiled.json |
| security.json | security_tests_contract_compiled.json |
| test.json | test_contract_compiled.json |
| tx.json | tx_info_writer_compiled.json |

The token.json fixture comes from
`ERC20/ERC20_Cairo0/ERC20_without_some_syscalls/ERC20/erc20_contract_without_some_syscalls_compiled.json`.
The JSON files keep the original bytecode, entries, builtins and hints. They
omit the ABI, debug information, attributes and unused identifiers. Only
referenced records and their value and AP tracking fields remain in the
reference manager, with indices remapped. The initial hint catalogue and constants
were extracted from these public compiled classes. The two small CASM entries
and the hint test wrapper are hand-written.

## Additional dialects

Additional exact hint strings come from the Apache-2.0 licensed
[cairo-vm 4.0.0 hint catalogue](https://docs.rs/crate/cairo-vm/4.0.0/source/src/hint_processor/builtin_hint_processor/hint_code.rs).
The comparison handlers distinguish the Cairo 0.6 assertion, the Cairo 0.8
assertion that also writes `small_inputs`, and the newer arc decomposition.
`split_int` uses Cairo VM 4.0.0's strict remainder bound. `memset` and `memcpy`
share a field-valued counter, with separate counters and excluded arcs for
nested scopes. The loader also recognizes split-at-64 and split-at-128 forms,
sign tests, exponent and scalar bits, bit length, and Poseidon length tests.

The dialect tests check the worker's actual memory through the witness
callback on both the checked and fast paths. They cover boundary failures
and successful computations. The genesis window provides a regression test
for older classes. It does not exercise every new dialect.

Wide arithmetic includes add-low and Uint128 carry, Uint256 subtraction
and both square-root return layouts, Uint256 and Uint384 sign tests, and
division with the ordinary Uint256, expanded Uint256, Uint384, and
Uint768-by-Uint384 layouts. The latter accepts both upstream whitespace
variants. Full felt limbs can overlap before the guest performs its range
checks. The packer retains that carry, and the divider reserves two extra
64-bit words per operand. The test generator checks these four division
layouts against 80 Python integer vectors, including oversized limbs.

The hash input helpers cover both Blake2s Uint256 word orders, its
63-bit packed-value test, SHA-256 and Keccak word-length flags, Keccak
argument packing, the five byte cuts at input offsets 3 through 15,
and the 56/128-bit split of the second output. Keccak byte-count
division requires an unsigned 64-bit length and an eight-byte word.
The loaders check the constants for the Cairo and builtin Keccak
modules separately. Tests reject wrong constants, missing span data,
misplaced pointers, conflicting writes and oversized byte counts.

## Mainnet continuation through block 145

From the repository root, point `ORACLE` at the trusted CVM-216 checkout
containing `fixtures/genesis.json.gz`. Use the separate Cairo VM checkout
for `CVM`. Only the capture command contacts the network. It reads the
Starknet mainnet RPC over HTTPS at `mainnet.nodes.starknet.org/rpc/v0_10`.
Re-running it resumes an interrupted download.

```sh
make -C blockifier CVM="$CVM" build/genesis.so
python3 -B blockifier/oracle/rpc.py blockifier/build/continuation --traces
python3 -B blockifier/legacy/replay.py "$ORACLE/fixtures/genesis.json.gz" \
    --continuation blockifier/build/continuation --traces
```

The replay starts at empty state, runs the original 100 blocks and then
executes the additional 46 using the same class and accumulated state.
The engine recomputes transaction hashes and deployment addresses. Each
block must agree on receipts, messages and state differences. The driver
rebuilds the state and transaction trees from execution, checks the parent
links and block hashes and pins the last hash. Some RPC responses return
a zero transaction commitment on nonempty legacy blocks. Capture then
requires a nonzero one from `getBlockWithTxHashes` with the same block
hash and the same ordered transaction hashes. Missing data fails replay.

The trace check also requires the same transaction order, call tree,
callers, targets, arguments, return data and ordered messages. Historical
trace requests sometimes time out at the feeder gateway. Capture retries
each timeout up to five times, alternating the height and block hash. To check the extension without its call
traces, omit `--traces` from both commands. The result reports exactly
how many transaction traces were checked.

On 27 December 2026 with VM `5b2aa72`, all 146 roots and block hashes
matched with both the default hashing mode and `--direct`. The added
blocks had 2,849 invokes, 294 deployments, 6,427 calls and 979 outbound
messages. This brings the total to 4,731 transactions,
9,682 calls, 1,446 messages and 604,237 steps. All 4,731 transaction
traces matched. This remains the default continuation.

## Optional continuation through block 182

Use a VM checkout that exposes `CVM_LEGACY_SIGNED_DIVREM` in `engine.h`.
The original checkout at `5b2aa72` still supports replay through 145.
From the repository root, reuse the earlier capture directory.

```sh
make -C blockifier CVM="$CVM" build/genesis.so
python3 -B blockifier/oracle/rpc.py blockifier/build/continuation --through 182
python3 -B blockifier/legacy/replay.py "$ORACLE/fixtures/genesis.json.gz" \
    --continuation blockifier/build/continuation --through 182
```

Add `--traces` to both Python commands to require the call-tree checks.
The driver retains the checkpoint at 145 and pins a second block hash at
182. It authenticates both new programs against the decoded JSON digests
and recomputes their Cairo 0 class hashes from the program, ABI, builtins
and entry points. At block 146 it checks the two newly deployed classes
against the deprecated declarations in the RPC state diff. Five Invoke
transactions supply signatures. Their words reach the VM and their hashes
are included in the transaction commitment.

The class beginning `0x74ddc960` requires a typed signed division hint at
PC 203 to compile. Its remainder and biased quotient must reference
adjacent output cells. The archived calls through 182 do not execute this
particular hint, so its arithmetic is covered by the VM tests.

Both hashing modes matched all 183 roots and block hashes, with 5,221
transactions, 10,682 calls, 1,605 messages and 665,550 steps. Block 183
introduces another class outside this capture. These Cairo 0 runs do not
contribute to the modern performance benchmark.
