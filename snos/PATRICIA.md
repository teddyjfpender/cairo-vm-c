# Authenticated state transitions

## Extending a partial parent

Use [account.h](account.h) to recover from a missing account, storage
key or deletion sibling at the same committed parent. The caller decides
which paths are needed and obtains their proofs. This works for either an
initial parent or one returned by `snos_parent_advance`.

1. Authenticate the header and use the same parent hash and state root for
   every new opening. For a known account, include its earlier keys in the
   request. Every replacement must add at least one key, stay within
   `SNOS_MAX_OPEN_KEYS` and preserve all previously verified values.
2. Use `snos_account_open_reusing` with the prior verified account or
   `snos_account_open_parallel` for a larger proof. Previously verified
   Pedersen records can be reused even across blocks when their full
   bodies match. Every requested path must open under the supplied root.
   Use `snos_account_absent` for a proven missing address.
3. Call `snos_parent_extend(parent, openings, count)` with the new and
   expanded openings in strictly increasing address order. On success,
   the new parent owns its account references. It rebuilds the sorted
   contracts index and copies the current contract overlay. It shares
   unchanged accounts and their storage nodes without rehashing them.
   A failed extension leaves the parent untouched.
4. Bind the result with [snos_registry_rebase](registry.h) if the class
   root and trusted class inputs still match. Keep the result alive until
   the new registry and its chains are released. Retry from the same
   height. Missing classes and unavailable proofs still require the
   caller to supply additional authenticated inputs.

`make check-paths` with the [pinned fixtures](README.md#prepare-consecutive-blocks)
starts with 298 accounts, adds the final opening, frees all original
handles and checks 100 subsequent transitions and their paths. Its
`extend_ms` covers index construction from already authenticated inputs.
It excludes proof parsing, proof verification and the initial index.
The public synthetic regression replaces an opening, advances the block,
adds another contract and checks both writes against a direct transition.

## Empty-block state transition

`snos_empty_transition` checks one fresh state change without a PIE or a
post-state proof. In the supported mainnet profile a block with zero
transactions still writes the hash of block `n - 10` at storage key `n - 10`
of contract `0x1`. The caller must check the block profile, zero transactions,
the exact diff, the header chain and the historical hash. This helper
checks the state commitment implied by those inputs. It does not execute
the Cairo OS, generate a PIE, or establish that a provider is canonical.

## Input

Pass the `result` from `starknet_getStorageProof` at the parent height
`n - 1`, with an empty class list, only address `0x1` in
`contract_addresses` and only that contract and key in
`contracts_storage_keys`. For example, block 15,627,905 is one of the
zero-transaction 0.14.3 blocks recorded in the
[collector index](https://github.com/starknet-innovation/stwo-zig/blob/main/vectors/starknet/mainnet/blocks.jsonl).
Its parent height is 15,627,904 and its storage key is 15,627,895.
A live check requires an archive provider with historical storage proofs.

The function takes trusted comparison values for the parent hash,
parent state root, expected child root and historical hash. To check
data from an untrusted provider, anchor those values independently.
An RPC provider supplying every value can still describe a different chain.

## Alias counter

`snos_verify_alias` accepts a second, separate parent proof, queried with
only address `0x2` and storage key `0x0`. It verifies the counter supplied
by the caller against that slot and then proves membership of contract 2
under the same parent block hash and state root. A nonzero counter is
required. The caller obtains the counter from `starknet_getStorageAt` or an
equivalent source. The function proves its value and leaves the trie
unchanged. Neither proof by itself authorizes the other.

Both system addresses must have class hash and nonce zero in this profile.
The [Cairo alias code](https://github.com/starknet-innovation/perseverance/blob/main/protocol/cairo/starknet-os-program/src/cairo/starkware/starknet/core/os/state/aliases.cairo)
also supports initialization of the counter. This API covers an existing,
initialized counter only.

## Verification

1. Bind the returned block hash and the Poseidon commitment to the parent.
2. Recompute the Pedersen hash of each binary node or edge. Follow the
   storage path for the requested key and require a diverging edge proving
   that the key was absent. Split that edge at the first differing bit,
   insert the historical hash and fold the path back up.
3. Check the parent contract leaf against its storage root, zero class
   hash and zero nonce. Replace it using the changed storage root and
   fold the contracts path back up. The class commitment stays unchanged.
4. Compare the resulting global state root with the expected child root.

Each path is bounded to 251 records. Nodes may appear in any order.
Duplicates, disconnected records, missing nodes, adjacent compressed edges
on the traversed path and out-of-range path bits fail. The routine only
supports an existing, populated system contract and one new nonzero slot.
Multi-key requests, general updates, other state changes and genesis are
outside its scope.

## Local tests

From the repository root with a C11 compiler, pkg-config and json-c installed,
run the following commands.

```sh
make -j4 build/libcvm.a
cc -pthread -std=c11 -Wall -Wextra -Werror -Iinclude snos/test_patricia.c snos/patricia.c \
    build/libcvm.a $(pkg-config --cflags --libs json-c) -o build/test_patricia
build/test_patricia
build/test_patricia --fixture
build/test_patricia --alias-fixture
```

The three synthetic fixtures use precomputed roots from a separate
integer implementation with affine Pedersen arithmetic and the repository
Poseidon parameters. Their insertion points are the last bit, an interior
branch and the first bit. The test also alters hashes, roots, paths,
lengths, leaf data and proof shape. The `--fixture` command prints one synthetic
parent proof for integration tests. Its example height is 17, parent hash
is `0x3` and the hash written at key 7 is `0xd`. The `--alias-fixture`
variant supplies two proofs for a common parent. It includes the same
historical hash update and an authenticated counter of 179 at address 2.

The [reference Patricia operations](https://github.com/starknet-innovation/stwo-zig/blob/main/tools/starknet-block-collector/patricia.py)
and [system contract constants](https://github.com/starknet-innovation/perseverance/blob/main/domains/execution/os-host/generate-pie/src/constants.rs)
describe the trie and block-hash conventions used here.
