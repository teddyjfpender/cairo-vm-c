# Cairo 0 classes

Use `cvm_legacy_compile` on the original program words with the class builtin
list on every entry and typed hints in PC order. Use `CVM_BY_STEPS` for the
resulting image. It shares the engine, worker, state journal, step budget and
receipt format with CASM. Only the entry and return layouts, hint set and
syscall packets differ. The first zero-selector entry of an entry type
provides the default implementation when it comes first in that type's list.

The library never sees the Python text of a hint. The host needs a loader that
knows each hint and says which operation it is. [compile.py](compile.py) is
such a loader for the tests. It reads a compiled class, also with the
compressed program of the RPC, and can serve as a pattern for your own.

The loader resolves AP tracking once. It accepts the exact standard hint
texts in `hints.json`, the corresponding arithmetic constants in
`constants.json`, and the direct and indirect AP/FP references documented in
`engine.h`. Other hints need more typed handlers. An unknown hint, constant or
expression is refused before execution: then there is no verdict, never a guess.
It also returns where the class has error messages (`with_attr error_message`).
The loader verifies no class hash and executes no Python from a class.

Run `make build/test-legacy && build/test-legacy` for [the tests](../legacy.c), and
`python3 -B tests/legacy.py` for what the loader refuses. Both are in `make check`.
The first exercises all 18 deprecated syscalls, mixed calls in both directions,
the default entry point, ERC20 transfers, validation restrictions, step
exhaustion and malformed programs on the fast and checked VMs. The additional
usage counters after `CVM_SYS_COUNT` are for OS resource accounting. Cairo 0
does not consult the CASM gas price table for a syscall.

## Signed floor division

The typed operation `CVM_LEGACY_SIGNED_DIVREM` takes four references.
The first three read the value, divisor and quotient bound. The fourth
resolves the remainder cell. Use this operation only when the loader
has checked that the biased quotient goes in the immediately following
cell of that same segment. For example, the class at mainnet block 146
uses `[fp-5]`, `[fp-4]`, `[fp-3]` and `[[fp-6]]`. Its second output is
`[[fp-6]+1]`. The public structure still has four references.

The hint needs the range-check builtin. The divisor is positive and at
most floor(p / 2^128), and the bound is at most 2^127. Interpret the
input in the centered interval of the field. Division rounds toward
negative infinity. For example, -7 divided by 3 yields quotient -3 and
remainder 2. At bound 3 the two cells contain 2 and 0. The quotient
may be anything in `[-bound, bound]`, both ends included, as in the VM
that Starknet runs. For any other the hint fails and writes neither cell.
It is the assertion that Cairo's `signed_div_rem` makes afterwards that refuses `+bound`.
The typed tests cover both ends of this interval in checked and fast
execution. The Blockifier loader handles this historical source text.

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
Versions of the Rust VM differ about a `split_int` remainder that equals its bound, and
about 2^250 itself in `assert_250_bit` and the square root. There is no verdict then. `memset` and `memcpy`
share a field-valued counter, with separate counters and excluded arcs for
nested scopes. The loader also recognizes split-at-64 and split-at-128 forms,
sign tests, exponent and scalar bits, bit length, and Poseidon length tests.

The dialect tests check the worker's actual memory through the witness
callback on both the checked and fast paths. They cover boundary failures
and successful computations.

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
The loader checks the constants for the Cairo and builtin Keccak
modules separately. Tests reject wrong constants, missing span data,
misplaced pointers, conflicting writes and oversized byte counts.
