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

From the repository root, using the same compiler and flags for both libraries
and the test, run

```sh
make -C blockifier build/play.class build/account.class
cc -std=c11 -O2 -Wall -Wextra -Werror \
   -Iblockifier -Iblockifier/build/cvm/include/cairo-vm-c \
   snos/host.c snos/test_host.c blockifier/read_class.c \
   blockifier/build/libblockifier.a blockifier/build/cvm/lib/libcvm.a \
   -pthread -lcrypto -o blockifier/build/test-snos
(cd blockifier && ./build/test-snos)
```

The test runs twelve synthetic Cairo invocations touching a shared key with
two paid reverts. It compares the four-worker capture with the single-worker
callback stream after destroying the session, classes and engine. It changes a
hash, fee and status separately, forces a parent fault, and tests an empty block,
an unsupported schedule, an exactly sized buffer and a one-byte shortfall.
This compares two paths in the C executor. Rust parity requires a separate oracle.
