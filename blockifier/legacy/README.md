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
The Python loader also knows the exact text of the signed division hint described
below. The VM of this tree refuses a class with it.
The replay driver verifies class hashes before calling the loader. Neither
loader executes Python from a class.

`make build/test-legacy && build/test-legacy` runs [the VM's own test of Cairo 0](../../tests/legacy.c)
on its [public classes](../../tests/legacy/README.md#fixture-provenance), read by the Python loader here. The page
there says which hint dialects the VM has, where the catalogue comes from and what the tests cover.
The Rust loader lowers every entry of the catalogue in `cargo test`. The usage counters after
`CVM_SYS_COUNT` are for OS resource accounting. Cairo 0 does not consult the CASM gas price table
for a syscall.

## Mainnet continuation through block 145

From the repository root, point `ORACLE` at the trusted CVM-216 checkout
containing `fixtures/genesis.json.gz`. Use the separate Cairo VM checkout
for `CVM`, or leave it out for the VM of this tree. Only the capture command contacts the network. It reads the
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

**The VM of this tree cannot do this yet.** One class needs the hint kind
`CVM_LEGACY_SIGNED_DIVREM`, which comes with
[pull request 36](https://github.com/teddyjfpender/cairo-vm-c/pull/36). Set
`CVM` to a checkout that has it in `engine.h`. Replay through 145 needs no more
than this tree.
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
