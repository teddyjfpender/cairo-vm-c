# Starknet transaction identifiers

These functions implement the hash inputs used by
[starknet_api](https://github.com/starkware-libs/sequencer/tree/8834bbc5cd1e1c2c9fcd7df52fe9a15727094da6/crates/starknet_api/src)
in `transaction_hash.rs`, `core.rs` and `abi/abi_utils.rs`. They call the C VM's
Pedersen, Poseidon and Keccak implementations and allocate no heap memory.
Pedersen hashes come from cairo-vm-c.

Zero-initialize `BfTx`, fill the fields for one row and borrow any array
storage until execution returns. All arrays count felts. The chain ID is the
felt encoding of its short string. The query flag sets bit 128 of the signed
version and must be zero for an L1 handler.

| Kind | Versions hashed | Meaning of sender and calldata |
| --- | --- | --- |
| Invoke | 0, 1, 3 | Contract and args for v0, account and execute args otherwise |
| Declare | 0, 1, 2, 3 | Account and empty calldata. Supply class hash and, from v2, compiled hash |
| DeployAccount | 1, 3 | Derived address and constructor args. Supply class hash and salt |
| L1Handler | 0 | Destination contract and origin address followed by payload |
| Deploy | 0 | Derived address and constructor args. Archive use |

For the deploy forms, compute the sender with `bf_contract_address` and
a zero deployer. The transaction hash function recomputes and checks the
address. For the Deploy syscall, the deployer can be a contract address.
The selector field is used only by Invoke v0 and L1Handler. Prices, legacy
max fees and fees paid on L1 are unsigned 128-bit values. Use `l1_only = 1`
for early v3 bounds with a zero L2 row and no L1 data row. Otherwise v3
includes all three rows. Nonempty proof facts are included only for Invoke
v3. Signatures and the L1 fee are external to the signed preimage.

`bf_tx_valid` checks the shape, canonical felts and array ranges. Callers
own memory validity, decode untrusted RPC fields before narrowing integers,
and apply transaction admission and execution policy separately. Hash support
does not imply a version is admitted by the executor. For historical data only,
`bf_tx_matches_archive` also recognizes pre-version hashes up to mainnet
block 1470 inclusive and on other chains, as in upstream. Use `bf_tx_hash`
for live execution.

The test adapts all normal and supported query examples from
`crates/starknet_api/resources/transaction_hash.json` and the three
`deprecated_transaction_hash.json` records at the revision above. The
all-resource Invoke with proof facts is from mainnet block 9023035,
`crates/blockifier_reexecution/resources/raw_rpc_json_objects/transactions.json`.
Only hash-relevant fields are copied. The long-name selector cases use
independent Nettle Keccak permutation results. The same transaction corpus
runs twice, the second time from the hash cache.

## Work shared within one executor

Each worker retains copies of both operands and the result of recent Pedersen
calls. For Poseidon it retains all three input and output words, including the
capacity word. The first two absorptions of an array use separate sets so a
long calldata suffix cannot displace shared prefixes there. Each lookup
compares at most eight entries. The index and recency counter only decide
where to look and which entry to replace. Even a counter wrap can at worst
lose reuse. The cache owns no pointers into the transaction or the state.
Its size on LP64 fell from 60,424 to 54,288 bytes per worker.

For archive checks, verify the entire transaction and the derived deployment
address before trying either encoding. For eligible v0 transactions through
height 1,470, try the pre-version hash first. If it differs, check the
versioned one. Above that height mainnet permits only the versioned hash.
Other networks still permit both. The live path always uses the versioned
hash. [Tests](test_tx.c) change operands within one set, wrap the clock,
alter data omitted from historical preimages and check both sides of the
mainnet height boundary.

### Measurements

Compared with `d1b97ad` on Linux x86-64, using VM `5b2aa72` for both builds
and GCC with `-O3 -march=native -DCVM_USE_INT128`. A local diagnostic
counted calls to `bf_poseidon` and `cvm_engine_pedersen` with linker wrappers
and checked each transaction hash against the archived receipt. Counts cover
transaction identities only.

| Inputs in archive order | Calls before | Calls after | Median paired speedup |
| --- | ---: | ---: | ---: |
| 374 Invoke v3 transactions at 20,061,000–20,061,099, one cache, Poseidon | 5,718 | 5,423 | 1.05× |
| 4,731 v0 transactions at 0–145, fresh cache each block, including deployment address derivation, Pedersen | 108,394 | 41,396 | 2.51× |

The isolated clocks measured thread CPU time with alternating binary order
on one logical CPU. The first row used 15 pairs of five traversals, taking
the median within each process and resetting the cache before every
traversal. The second used five pairs of single traversals.

The [Cairo 0 replay](legacy/replay.py) also checked all 146 state roots,
receipts and block hashes in five alternating pairs. Replay times below
include the Python checks and callbacks and exclude the separate commitment
timer. The host was shared and timings varied. The median of paired ratios
was 1.46×. These runs compare two C builds and do not measure Perseverance.

| Replay milliseconds | Pair 1 | Pair 2 | Pair 3 | Pair 4 | Pair 5 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Before | 1,833 | 2,058 | 1,874 | 3,394 | 2,764 |
| After | 1,257 | 1,620 | 1,299 | 1,336 | 1,302 |

To repeat that replay with a checkout of each revision, run from each
`blockifier/` directory. Supply the pinned genesis archive and the directory
of continuation records for blocks 100–145.

```sh
make CVM="$VM" CFLAGS="-O3 -march=native -DCVM_USE_INT128" build/genesis.so
python3 -B legacy/replay.py "$ARCHIVE" --continuation "$CONTINUATION"
```

## Batched INVOKE V3 candidate hashes

When the VM exposes a wide Poseidon kernel, a candidate worker looks
ahead at most 16 of its own immutable inputs, stopping at a non-INVOKE
or unsupported envelope, a failed structural check, or a signature or
calldata longer than 256 words or the VM limit. This bound only controls
speculation. The ordinary executor determines the result at that index.
The input arrays must remain immutable throughout the call, including
during callbacks.

Each eligible transaction has three sponges. Fee words and calldata are
independent. The outer sponge waits for the fee hash before absorbing
words 2 and 3 and the calldata hash before words 8 and 9. A worker groups
up to eight distinct, complete three-word permutation inputs. It resolves
cache hits and duplicates by comparing all three words and publishes a
cache entry only after computing its result. Longer calldata starts
first. Hashes return to the corresponding slots in the original order.
The window is local to one forward pass. Retries use the ordinary scalar
hash and serial fallback starts a fresh window.

Only the public transaction digest is prepared. State reads, account
validation, fee transfer, admission, effects and error handling still run
at the original position. Single transactions, query and replay keep the
scalar schedule. Defining `BF_SCALAR_HASHES` selects that path for all
candidates. [test_tx.c](test_tx.c) compares both schedules with the
uncached hash over strided inputs, cache collisions, age wrap, mixed
lengths, duplicate preimages and noncanonical words.

Run `make proofs-hash` in `blockifier/` to check the
[Lean scheduler model](formal/Invoke.lean). It proves the indexed
padding rule for every calldata length, progress of a nonempty frame
and equality with the scalar V3 digest for a completed slot under
arbitrary interleavings. A transition models one completed absorption.
A full-state cache hit or a shared permutation result must implement
that same transition. The model assumes canonical packed fee words, an
immutable input and a correct mapping from scheduled lanes to output
slots. The C implementation, cache, array checks and machine code are
outside this proof. Differential and mutation tests cover that boundary.
