# Capture an executed block in C

[host.h](host.h) turns short-lived Blockifier callbacks into one in-memory input
for an OS host. The caller supplies typed transactions and a pinned parent.
The execution needs neither a recorded PIE nor a Rust process.

Transaction-bearing candidates require **0.14.4**. The host also accepts
empty 0.14.3 candidates. The integrated empty-block path requires exactly
one historical block hash write.
The host supplies inputs for OS hints. A complete OS implementation still
needs the program's hint map and remaining hint logic. The host never
authenticates the header itself.

## Choose the capture

The default keeps receipts, call results, ordered effects, hydrated reads
and the uncompressed and compressed journal. To keep inner calldata and
ordered VM accesses too, set `SnosHostRequest.keep_witness` for a direct
call or `SnosState.keep_witness` for `snos_prepare` and `snos_block`.
For a sequence use `snos_chain_set_witness(chain, 1)` once. Rebuild clients
against the matching SDK when these experimental SNOS structs change.

The [Blockifier callback](../blockifier/parallel.h) reports the ordered
attempt only. The host detaches the arrays before the executor reuses
them. One entry in `capture.witnesses` corresponds to one transaction.
For a call index k use `witnesses[i].calldata[k]` together with
`transactions[i].receipt.calls[k]`. The same k indexes the call behind a
`CvmAccess` record. Storage reads retain the value observed at that point,
including earlier writes within the block. Never use a rolled-back access
as a committed write. The host retains these for the OS. The validated
journal is authoritative for durable changes. A disabled witness has a
NULL pointer and allocates no witness arrays.

The witness covers C VM access kinds, not every syscall request and
response. All variable spans in SNOS live in the supplied arena until
reuse. Allocation failure, invalid call links or a failed session produce
no result. Use `report.capture_bytes` for arena sizing on successful blocks.

## Consecutive state transitions

Use [registry.h](registry.h) to bind V2 CASM hashes to the initial class
multiproof. Load in ascending numeric class hash order. Class JSON is
borrowed for one add operation. Independently pin the complete class,
including hints and Sierra metering, and reject duplicate JSON keys.
The registry owns the compiled images and one reusable Pedersen table.
Its transition callback requires the full hydrated read audit, verifies
the class of each deployment and checks the derived child state root.

A chain retains immutable parent openings. Updates copy changed leaves
and keep reachable new Patricia nodes. Only the current snapshot is kept
in addition to the original. A deployment needs an authenticated absent
address and a declared V2 class. Class trie changes and replacements fail.
The [window test](test_mainnet.py) projects account queries and deletion
siblings before execution. It feeds no RPC trace to the native test. With
`make check-witness`, [trace_check.py](trace_check.py) compares the
exposed calls after execution. It cannot compare unreported subtrees or
per-syscall accesses. For setup and cleanup see the [example](README.md#prepare-consecutive-blocks).

## Decode a mainnet block

Use an accepted batch from [snos-fetch](fresh.h). To check an existing
capture from the 0.14.4 mainnet window in `blockifier/oracle`, run these
commands from `snos/`.

```sh
build/snos-fetch mainnet 20061000 block.json
build/snos-decode 20061000 block.json
```

Supply a trusted block hash as a final argument to both commands when
available. The decoder builds a typed `BfBlock`, reconstructs V3 hashes
on SN_MAIN and checks each against the receipt before execution. It
supports Invoke, Declare and DeployAccount with all three resource bounds,
L1 fee and nonce DA and empty paymaster, account-deployment and proof-fact
data. The transaction profile excludes L1 handlers. The RPC body alone
cannot establish L1 payment or origin.

For in-process use, parse with `snos_input_parse` and pass the resulting
`SnosInput` directly to [host_json.h](host_json.h). Allocate separate,
non-overlapping decode and capture buffers. Each call returns a diagnostic
on failure. The caller checks all three results before consuming any data.

```c
SnosDecoded decoded;
SnosCapture result;
SnosHostError detail;
size_t index;
const char *why = snos_host_decode(input, decode_buffer, decode_bytes, &decoded, &index);
if (why) return why;
decoded.request.read = parent->read;
decoded.request.resolve = parent->resolve;
decoded.request.context = parent->context;
decoded.request.workers = 4;
if (snos_host_run(session, &decoded.request, capture_buffer, capture_bytes,
                  &result, &detail) != SNOS_HOST_OK)
    return "Blockifier capture failed";
why = snos_host_check_receipts(input, &result, &index);
if (why) return why;
why = snos_host_check_diff(input, &result);
if (why) return why;
```

The receipt comparison checks ordered events and L2-to-L1 messages, L1,
L2 and data gas, status, fee and hash. The diff comparison sorts a temporary
index of the uncompressed journal, checking all storage, nonce,
deployment, replacement, declaration and compiled-hash migration changes.
Repeated and missing keys fail. This confirms agreement with the supplied
diff. The parent and child state roots require separate verification.

The capture needs both the
typed envelopes and the resulting execution records for subsequent OS
processing. Keep both arenas alive. Release the JSON document after
the comparison. The CLI stops at decoding and hash checking.

### What the parent must supply

`snos-fetch` gets the history contract probe and block metadata. A
general block can read undeclared keys and additional classes, including
in reverted or nested calls. Every such first touch needs a read from
the pinned parent. A missing opening is an error, even when a state diff
does not mention that key. A successful zero means the host established
absence. Include aliases, account nonces and class leaves needed at
finalization. The class resolver must retain validated images, matching
class hashes and compiled hashes, gas profiles and migration metadata.
The RPC state update only lists changes. It cannot serve as this reader.
The capture provides read keys and values for checking the openings,
and the write set for the transition verifier below.

### Verified account reads

[account.h](account.h) opens one existing account with sorted distinct
storage keys. The RPC limit is 256 keys. Merged offline proofs allow 1,024. Use `snos_account_fetch` for a single
parent-hash-pinned RPC call or `snos_account_open` for an already parsed
getStorageProof result. Both verify the global root, contract path, class
hash, nonce and storage paths. Each node is hashed once per proof array.
A divergent edge proves zero. A missing path or an unrequested key is
an error. The account owns its values after the JSON is freed. See
[test_account.c](test_account.c) for a live example.

For a batch, pass accounts sorted by address into `snos_parent_create`.
It checks that every proof belongs to the same parent hash and state
root. Keep the account objects alive until after `snos_parent_free`.
The index supports repeated reads from multiple workers without mutation,
allocation or I/O. Wrap `snos_parent_read` in the embedding node's
`BfRead` callback. Use a separate verified registry for `BF_COMPILED_HASH`
and `BF_DECLARED`. A zero compiled hash alone cannot decide declaration.
Never map missing evidence to a successful zero.

Preload first touches, including accounts and slots read only by failed
or nested calls. Blockifier can retry speculative reads. Use the ordered
capture for the OS, and set `SnosState.keep_raw_reads` if the provider
also needs pre-finalization keys. Use `snos_account_absent` for a deployment.
Only a valid nonmembership proof authorizes the explicit zero-valued slots.
Use empty contract leaf and storage proof arrays in this normalized proof.

### Audit every captured parent read

Use `snos_parent_check_reads` from [snos.h](snos.h) in an embedding
node's `SnosState.transition` callback to check the complete OS read
set before checking the child root. This is opt-in. A proof index built
from the write set can cover every change and still lack a read-only
account or an unchanged key.

```c
typedef struct {
    SnosParent *parent;
    SnosClassCheck check_class;
    void *registry;
    size_t bad_row;
} NodeState;

static const char *verify_candidate(void *context, const SnosInput *s,
                                    const SnosCapture *capture)
{
    NodeState *node = context;
    const char *why = snos_parent_check_reads(node->parent, s, capture,
        node->check_class, node->registry, &node->bad_row);
    if (why) return why;
    return snos_parent_check(node->parent, s, capture);
}
```

Supply the same pinned parent to the node's read callback. The audit
checks the parent hash and old root, verifies each storage key, nonce
and contract class hash against the account openings, rejects duplicate
leaves and requires both metadata rows for every touched contract.
A stored zero needs its own verified opening. On error, `bad_row` indexes
`capture->os_reads` from zero. For missing metadata it identifies a row
of the affected account. It is `SIZE_MAX` on success or for errors that
cannot be assigned to a row. Pass NULL in the last argument to omit it.

Blockifier records each touched leaf's **pre-block** value once. A
write followed by a read still reports the original value. Touches from
reverted execution survive rollback when the transaction is included.
Discarded speculative attempts do not enter the ordered capture. Use an
unmodified, successful capture. A list of supplied values alone cannot
establish that execution touched no other keys.

A declaration touch causes Blockifier to hydrate the associated compiled
class hash and omit the declaration flag from `os_reads`. The audit calls
`check_class(registry, s, class_hash, compiled_hash)` only for
`BF_COMPILED_HASH`. Return exactly 1 after verifying that mapping against
the same parent, including proof of any zero. A missing verifier rejects
those rows. `BF_DECLARED` is invalid in this stream. Authenticate the
declaration flag separately when serving execution reads.

The audit borrows the capture, needs no raw read copy and accepts 1 to
32,000,000 rows. Up to 32 rows use a stack index. Larger sets use a
temporary table of 32-bit row numbers with capacity rounded up to the
next power of two at least twice the number of rows. No RPC is issued
by the account checks.

### Verify the child state

`snos_delta_fetch(input, table, &delta)` opens the write set from a
parsed block. It obtains parent account proofs, expands deletion paths
when needed and checks the child root. `delta->parent` can serve as a
read cache for those slots. `snos_delta_free(delta)` releases the index,
openings and journal together. Compare transaction results separately.
Do not use this advertised delta as execution evidence. The network
helper admits at most 256 accounts and 16,384 changes per block. Up to
16 account queries share one HTTPS request. Responses are bound to query IDs
and verified against the specific address, keys and parent. Only accounts
requiring deletion siblings need additional requests. A large batch may hit
the response cap. Build with `-DSNOS_ACCOUNT_BATCH=1` to issue smaller
requests. Production nodes with local authenticated state can
use `snos_account_open` and `snos_parent_create` directly.

For storage and nonce updates to existing contracts, use
`snos_parent_check` as the transition callback. If the shared context
contains both the class registry and the verified parent, wrap the
callback to pass only the parent. It checks the parent hash and root,
rejects duplicate and unchanged writes, verifies the journal's old values,
applies all changes to common paths and compares the child state root.
The lower-level `snos_parent_root` also supports `SNOS_DEPLOY` rows.
Validate the deployed class against the class tree before using this path.
Use the registry to enforce that check automatically.

A deletion can leave one child under a branch. The new canonical edge then
depends on the surviving child's structure. Call `snos_deletion_keys`
with the full set of deleted slots on each account and an output array of
`SNOS_MAX_KEYS` felts. It returns a sorted, expanded key set. Zero means
failure. When the set grows, refetch that account before constructing the
parent index. Missing sibling evidence fails the transition. The original
account can be released after the replacement is verified.

The index retains authenticated proof paths for reuse. A proof can include 8,192
storage nodes for up to 256 slots or 32,768 for a larger merged opening.
The total bounds are 65,536 accounts,
262,144 changes and 524,288 contract path records across changed accounts.
These are admission ceilings. Size your process budget for all live accounts
and release them promptly. The trie traversal is bounded by 251 levels.
Use a normal worker stack with headroom for that traversal.

## Embed

Follow the [Blockifier setup](../blockifier/README.md#executing-a-fixed-candidate).
Keep one `BfSession` warm per concurrent caller. Reuse a caller-owned
`malloc` buffer between candidates. The capture itself never grows the buffer.
The session has its own VM and state memory budget.

```c
#include "host.h"

/* The caller retains storage for the lifetime of a successful result. */
SnosHostStatus capture_block(BfSession *session, const BfHost *parent,
                             const char *header_version, const BfBlock *block,
                             const Felt *history, const BfInput *txs,
                             const SnosExpected *receipts, size_t count,
                             void *storage, size_t bytes, SnosCapture *result,
                             SnosHostError *detail)
{
    SnosHostRequest req = {
        .version = header_version, .block = block, .old_hash = history,
        .read = parent->read, .resolve = parent->resolve, .context = parent->context,
        .inputs = txs, .expected = receipts, .count = count, .workers = 4
    };
    return snos_host_run(session, &req, storage, bytes, result, detail);
}
```

Supply one `SnosExpected` per transaction with its independently obtained
hash, actual fee and inclusion status. A paid revert uses `BF_REVERTED`.
Blockifier enforces transaction validity and admission. The host checks the
ordered receipt identities, fees and statuses. Compare events, messages,
state commitments and the final root independently before using a block.
Authenticate the parent, class registry, header and L1 inputs outside this API.

* On `SNOS_HOST_OK`, iterate `result->transactions` in block order. The capture
  owns each receipt's nested spans and optional failure details in the caller's
  buffer. The original transaction envelopes stay with the caller.
* `os_reads` contains hydrated initial values. Setting `keep_raw_reads = 1`
  also retains the ordered first touches before alias allocation. Leave it off
  to avoid duplicating most reads. For non-storage spaces, ignore the key.
* `writes` pairs each original address and key with its compressed aliases.
  Each pair shares one set of before and after values. The host checks that
  Blockifier visits both diffs in lockstep order and with equal values.
* Any failure clears the returned view. The scratch buffer can still contain
  private data. Never publish it. Retry `SNOS_HOST_SPACE` with a larger
  buffer within the caller's memory policy. Use `result->bytes` on successful
  runs to track the high-water mark. For `SNOS_HOST_EXECUTION`, inspect
  `detail->execution` and `detail->index` before deciding how to proceed.

## Differential check

From the repository root, using the same compiler for both libraries and the test, run

```sh
make -C blockifier build/libblockifier.a build/play.class build/account.class
cc -std=c11 -O2 -Wall -Wextra -Werror \
   -Iblockifier -Iblockifier/build/cvm/include/cairo-vm-c \
   snos/host.c snos/host_json.c snos/test_host.c blockifier/read_class.c \
   blockifier/build/libblockifier.a blockifier/build/cvm/lib/libcvm.a \
   -pthread -lcrypto -ljson-c -o blockifier/build/test-snos
(cd blockifier && ./build/test-snos)
```

The test checks all three V3 envelopes, changed hashes, gas, events,
messages, overflowing bounds and detached lifetimes. It then runs twelve synthetic Cairo invocations touching a shared key with
two paid reverts. It compares the four-worker capture with the single-worker
callback stream after destroying the session, classes and engine. It changes a
hash, fee and status separately, forces a parent fault, and tests an empty block,
an unsupported schedule, an exactly sized buffer and a one-byte shortfall.
This compares two paths in the C executor. Rust parity requires a separate oracle.
