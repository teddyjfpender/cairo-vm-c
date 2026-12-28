# Capture an executed block in C

[host.h](host.h) turns short-lived Blockifier callbacks into one in-memory input
for an OS host. The caller supplies typed transactions and a pinned parent.
The execution needs neither a recorded PIE nor a Rust process.

The supported candidate schedule is **0.14.4**. The recorded 0.14.3 leaves
used by the replay CLI belong to a different schedule. This API rejects them.
It provides inputs for OS hints. It does not run the OS, build Patricia
proofs or a PIE, verify a header, or supply fields absent from
[BfReceipt](../blockifier/blockifier.h), including per-syscall storage
read values and inner calldata.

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
while separate state-trie work must authenticate the transition.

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
