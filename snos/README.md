# SNOS-C

[Operations and release gates](OPERATIONS.md) · [Build and test](#build-and-test) · [Mainnet examples](#mainnet-examples) · [Prepare a block](#prepare-a-nonempty-block) · [C API](#embedding) · [Proof parity](#prove-and-verify) · [Results](BENCHMARKS.md)

SNOS-C prepares authenticated Starknet blocks, runs a supplied Cairo OS
with native callbacks and writes Cairo PIE 1.1. **A block number alone
cannot yet produce a PIE.** The [typed provider](DISPATCH.md) implements 102 operations,
including authenticated Patricia traversal, Cairo 1 syscall packets and verified CASM entry and return. The complete pinned OS site map and remaining mainnet
hints are outstanding. Proof parity below uses recorded inputs.

| Input | Output | Where to start |
| --- | --- | --- |
| Height and a trusted RPC endpoint | Bounded block, receipts, updates, history and global roots | [fresh.h](fresh.h) |
| 0.14.4 Invoke, Declare or DeployAccount V3 | Typed transactions and recomputed hashes | [host_json.h](host_json.h) |
| Empty 0.14.3 or 0.14.4 block with only the historical hash write | Verified parent paths, computed child commitment and Blockifier capture | [empty.h](empty.h) |
| One existing account and up to 256 keys | Verified storage values, class hash and nonce from one parent proof | [account.h](account.h) |
| Nonempty RPC batch and a pinned parent archive | Checked JSON receipts, nested calls, accesses and effects | [snos-prepare](#prepare-a-nonempty-block) |
| Nonempty 0.14.4 blocks and a verified parent | Captures and checked child roots with reusable classes | [Prepare consecutive blocks](#prepare-consecutive-blocks) |
| Verified accounts, storage changes and nonces | Recomputed child commitment, including opened deletion paths | [account.h](account.h) |
| Versioned transactions and a parent reader | Owned call tree, receipts, hydrated reads and journal | [HOST.md](HOST.md) |
| Compiled OS, segment budgets, expected boundaries and C hint callbacks | Validated run, member stream or ZIP | [os.h](os.h) |
| Trusted recorded 0.14.3 full-output, no-KZG job | Reconstructed PIE, checked against an independent digest | [Recorded jobs](#recorded-jobs) |

## Build and test

Use a 64-bit Linux host with GCC or Clang in C11 mode, Git, GNU Make, pkg-config and
Python 3.11 or later for tests. The SDK test also uses a C++17 compiler. From this directory on Ubuntu 24.04 run

```sh
sudo apt-get install build-essential pkg-config libjson-c-dev libssl-dev libcurl4-openssl-dev libisal-dev libminizip-dev libzstd-dev zstd
make -j3 native
make -j3 check-native
```

The `zstd` CLI is used for independent stream decompression in the archive tests.
`native` builds the five commands, `build/libsnos.a`, the C VM and
Blockifier. It requires neither a Rust toolchain nor a Stwo checkout.
`smoke` links a standalone C client and checks that a modified opening
is rejected before the OS host runs. The offline tests include malformed
input, field and proof mutations, caller storage exhaustion and paid reverts.

### Use from another project

Run `make -j3 check-dist` to build and verify a [relocatable SDK](PACKAGING.md)
with a checksum manifest, header and library allowlist, five commands,
and C11 and C++17 clients compiled after extraction.

`make sdk` packages the commands, headers, static libraries and pkg-config
file in `build/sdk`. Move the whole directory together. The SDK still needs
the system packages above. The C and Blockifier headers share the same
in-tree VM version. The interface is experimental and may change.

```sh
export PKG_CONFIG_PATH="$PWD/build/sdk/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
cc -std=c11 -O2 test_block.c $(pkg-config --cflags --libs snos-c) -o build/client
build/client
```

`make check-sdk` also compiles a client from outside the source directory.
Include [snos_sdk.h](snos_sdk.h) before standalone Blockifier headers for
the complete C interface, including C linkage for C++ consumers. See the
[compiled C++ example](test_sdk.cpp) for RAII ownership. Individual headers
remain available. Rebuild clients against this SDK. `SnosSite.refs` grew
from five to six operands to represent the common transaction fields.

## Mainnet examples

The following commands use a fresh, private scratch directory. The data
files are JSON-RPC batches. No recorded PIE is needed.

```sh
set -eu
umask 077
work=$(mktemp -d)
pin=0x4b041715362d5c8fce496736f0741f0783add5f1ef95fde08a69a0d2ef7ca2f
build/snos-execute execute 15627905 "$work/input.json" "$pin"
build/snos-execute check-execute 15627905 "$work/input.json" "$pin"

pin=0x2a23315e5583a61e3dff250f59c897f89e31984a2313f5a37cbffe60c1cd4f2
build/snos-fetch mainnet 20061000 "$work/v3.json" "$pin"
build/snos-decode 20061000 "$work/v3.json" "$pin"
build/snos-fetch state 20061000 "$work/state.json" "$pin" --proofs "$work/parent.json"
build/snos-fetch check-state 20061000 "$work/state.json" "$pin" --proofs "$work/parent.json"
```

The first example checks the two parent storage proofs, recomputes the child
state commitment and executes Blockifier on six authenticated parent values.
The second example validates four transaction hashes. The `state` command
checks the supplied storage and nonce changes against the parent and child
roots using parent proofs. It requires a block hash and writes the base
RPC batch. The optional `--proofs` sidecar keeps extra parent openings for
offline revalidation, including surviving siblings of deleted paths. `delta_checked`
records this check separately from `blockifier_executed`. Run
`make check-account-live` to recheck the delta and separately test
present and absent storage, STRK's class hash and nonce. See [Patricia checks](PATRICIA.md)
and [host coverage](HOST.md) for the exact assumptions.

A block hash argument checks the identifier returned by RPC. These commands
trust header contents, including the state roots. They do not independently
derive header hashes, verify consensus or authorize a source of classes.
Compare the header and roots with your trusted chain before accepting them.

## Prepare a nonempty block

The new [native command](prepare.c) executes one accepted 0.14.4 block
against a [pinned snapshot](snapshot.h). The snapshot covers the classes
and parent reads, including accesses later undone. It has a different
schema from the smaller `state --proofs` delta sidecar. Only the chained
pricing profile with existing V2 classes is supported.

```sh
# Use the height, pin and v3.json from the previous example, and a
# parent snapshot and SHA-256 supplied by your trusted state service.
export PARENT=/absolute/path/to/parent.ndjson
: "${PARENT_SHA256:?expected 64 lowercase hex digits from a trusted source}"
SNOS_STATS=1 build/snos-prepare 20061000 "$pin" "$work/v3.json" "$PARENT" "$PARENT_SHA256" 2
build/snos-prepare 20061000 "$pin" "$work/v3.json" "$PARENT" "$PARENT_SHA256" 2 --witness
build/snos-prepare 20061000 "$pin" "$work/v3.json" "$PARENT" "$PARENT_SHA256" 2 --plan
```

Replace the batch filename with `mainnet` to fetch it over HTTPS. The
command always requires a matching block hash and authenticated parent.
Obtain the snapshot digest independently of the downloaded bytes. The
native checks include class membership and V2 hashes. Sierra metering
and hint contents depend on the trusted archive. For an offline example
with the pinned fixtures, run `make check-snapshot` as described below.
The [adapter](test_snapshot.py) shows exactly how to construct the file.

**File format.** Use UTF-8 NDJSON, LF after every object, at most 1 GiB
total. Each record uses the same strict JSON parser as RPC inputs, with
a 32 MiB maximum, 64 levels and a 524,288 structural-token budget.
Duplicate fields, extra rows and an omitted final newline fail.

1. Provide a header such as
   `{"format":"snos-parent-v1","classes":7,"accounts":10,"pricing":"chained"}`.
2. Provide that many class records in ascending numeric class hash order.
   Each has `hash` (hex), `sierra` (integer 0 or 1) and `casm` (the object).
3. Supply one classes-only `starknet_getStorageProof` result for all those keys.
4. Supply that many account records in ascending address order. Each has
   `address`, nonempty sorted `keys` (hex) and `proof` (one contract's
   storage proof result). Add `"absent":true` only for proven absence.
   Include siblings needed to collapse deleted branches.

**Output.** Read one `snos-capture-v1` object from stdout only on exit 0.
The summary includes the height, block and parent hashes, roots and
counts. `verified` covers native execution, receipts, authenticated reads
and state transition under the supplied trust anchors. `pie` stays false.
Use `--witness` for ordered receipts with nested calldata, results, events,
messages, VM accesses, `os_reads` and `journal`. Felt values are hex strings.
Gas is a decimal string. Call parents use null at a root, otherwise an
earlier zero-based call index. Kind, space and phase use the linked VM
and Blockifier enums. Keep `undone` and `apply` separate. These are inputs
for a hint provider. They omit a complete syscall transcript.

Use `--plan` to request `plan.classes` and `plan.accounts`. Each account is
an array of address, slot list and deletion candidate list. Reopen the
selected paths, including necessary siblings, and pin the smaller file
before reuse. A known access plan cannot predict every future read.
Missing or mismatched data fails closed.

The optional worker count is 1–6, default 1. The command releases its
private snapshot bytes before allocating the 8 MiB decode and 64 MiB
capture arenas. Use the SDK to select other capacities or retain state
across blocks. `SNOS_STATS=1` emits JSON on stderr after success. Timings
include input acquisition, parent read, import, block preparation and
stdout flush. CPU time includes workers. Peak KiB uses Linux VmHWM, or
-1 when unavailable. Time the whole process to include teardown.

### Read parent ranges

Use the same immutable parent archive, trusted digest, pinned block and
saved batch as above. At ingestion, choose one of the following. Both
verify the entire parent, including class compilation and the proofs.
Keep the resulting pin in the producer's trusted metadata store. The
index and bundle are alternative delivery formats for the same source.

```sh
# Option 1 keeps the original NDJSON in place. Publish the sidecar only
# after successful exit in a private, new working directory.
build/snos-prepare 20061000 "$pin" "$work/v3.json" "$PARENT" "$PARENT_SHA256" 4 \
  --make-index > "$work/parent.sni"
index_pin=$(sha256sum "$work/parent.sni" | cut -d' ' -f1)
SNOS_STATS=1 build/snos-prepare --indexed "$work/parent.sni" 20061000 "$pin" \
  "$work/v3.json" "$PARENT" "$index_pin" 4 --witness > "$work/from-index.json"

# Option 2 creates a new file and prints its directory pin after sync.
bundle_pin=$(build/snos-prepare --bundle "$work/parent.snp" 20061000 "$pin" \
  "$work/v3.json" "$PARENT" "$PARENT_SHA256" 4)
SNOS_STATS=1 build/snos-prepare --packed 20061000 "$pin" "$work/v3.json" \
  "$work/parent.snp" "$bundle_pin" 4 --witness > "$work/from-bundle.json"
cmp "$work/from-index.json" "$work/from-bundle.json"
```

A consumer receives its pin from the trusted producer. `--indexed` expects
SHA-256 of **all index bytes**. `--packed` expects SHA-256 of **the bundle
directory only**. Neither consumer accepts the original parent digest in
that position. Both support `mainnet` in place of the saved batch for a
single block. Creation requires a saved batch.

Single-block reads authenticate the full class multiproof and verify
each used class or account on demand. The SHA-256 of each stored record
is checked before decompression. The raw digest, size and framing are
checked before parsing. An unused row is only checked when requested.
Access can include speculative calls. Missing data stops execution.
For a full import use the stream mode below. In the timing report,
`parent_bytes` includes the packed directory. Add `index_bytes` for the
separate sidecar. `range_reads` counts record and packed directory
callbacks. Their elapsed time is charged to import or preparation,
so `parent_read_ms` alone is not the I/O cost.

For integration see [index.h](index.h) and [bundle.h](bundle.h).
`snos_index_open` takes an index and an exact-read callback. A bundle
uses `snos_bundle_open` and the borrowed `snos_bundle_index`. Reuse
`snos_index_run` for candidates at one parent. To retain state for OS
attempts use `snos_index_stage` and [the retry sequence](OPERATIONS.md#acknowledgement-and-retries).
Use `snos_index_snapshot` to import all classes and accounts for a chain
without keeping the full raw archive in memory.

**Wire formats.** The fixed 48-byte header has eight magic bytes,
big-endian u32 class and account counts and the 32-byte original archive
digest. `SNOSIDX1` follows this with rows for the header, classes, class
proof and accounts in source order. Each row contains the big-endian u32
length including LF and the 32-byte raw digest. Class rows append the class
and compiled hashes. Account rows append the address. Felts use 32-byte
big-endian form. `SNOSBND2` uses that same table, then a stored length
and digest pair per row. These tables and header are the directory.
Payloads follow consecutively. A stored length equal to the original means
verbatim bytes, otherwise the payload is one sized Zstandard frame. The
reader also understands the earlier `SNOSBND1` raw DEFLATE encoding.
Use the library to issue and validate these files.

### Stream verified blocks

Use `--stream` for a sequence of nonempty blocks over one parent. Keep
the engine, authenticated state, class images, session and two arenas
hot. No per-block snapshot or child file is required.

```sh
# Each input line contains the pinned hash, one space and the compact
# JSON-RPC batch. This makes a one-record stream from the example above.
{
  printf '%s ' "$pin"
  tr '\r\n' '  ' < "$work/v3.json"
  printf '\n'
} > "$work/jobs"
SNOS_STATS=1 build/snos-prepare --stream 20061000 1 "$PARENT" "$PARENT_SHA256" 4 --witness \
  < "$work/jobs" > "$work/captures.ndjson" 2> "$work/timings.ndjson"
```

Replace `1` with the number of records and pipe the jobs directly from
the node. Each RPC array needs a trailing LF and is limited to 32 MiB.
Supply independent block pins. Records carry data only, never paths or
URLs. The process stops after the requested count without waiting for
EOF. Send exactly that many records. Drain stdout and stderr as you feed
stdin. A blocked consumer applies backpressure at each flush.

Each successfully checked block produces one JSON line. Each line has
the single-block schema, with the same `--witness` and `--plan` options.
The next height must extend the committed hash and state root. A buffered
hash from inside the window must match its earlier block. All heights must
fit the initial openings and keep the same class commitment. The first
stats row includes parent I/O and import. Later rows include time waiting
for their batch. On malformed or missing input the process exits nonzero
and prior complete captures remain valid. Discard partial output on write
failure. A flush alone does not guarantee durable delivery. For consumer
acknowledgement use the staged SDK below.

### Compress witness traffic

Prefix `--stream` with `--packed` or `--indexed INDEX` to import the entire
chain parent one record at a time. All its rows are authenticated before
the first capture. The range source is then closed. Use `--witness-zstd`
in place of `--witness` on a single block or stream to get one checksummed
Zstandard frame per JSON line. With the one-record example above, run

```sh
SNOS_STATS=1 build/snos-prepare --packed --stream 20061000 1 \
  "$work/parent.snp" "$bundle_pin" 4 --witness-zstd \
  < "$work/jobs" > "$work/captures.ndjson.zst" 2> "$work/packed-timings.ndjson"
zstd -dc "$work/captures.ndjson.zst" | cmp - "$work/captures.ndjson"
```

`json_bytes` measures the uncompressed line including LF. `written_bytes`
counts the bytes emitted. A Zstandard checksum detects accidental damage.
Authenticate the transport separately. Consumers must check frame completion,
success status and the expected block identity. No capture is a PIE.

For a synchronous consumer, [output.h](output.h) provides the same encoder
as the CLI. It buffers two 64 KiB slabs plus the optional codec state.
A blocked sink pauses the producer. A failed sink suppresses subsequent
writes for that attempt. Keep the pending block and retry with a clean
destination. To avoid serialization, read the borrowed `SnosPending`
directly before committing.

```c
#include <snos_sdk.h>
#include <stdio.h>

static int write_chunk(void *ctx, const unsigned char *data, size_t size) {
    return fwrite(data, 1, size, (FILE *)ctx) == size;
}

/* Pass the pending view from a chain or an index with witnesses enabled.
 * Reuse one writer across the window when the sink is unchanged. */
int write_capture(FILE *sink, const SnosPending *pending) {
    SnosOutput *writer = snos_output_new(SNOS_WITNESS_ZSTD, write_chunk, sink);
    if (!writer) return 0;
    SnosOutputStats stats;
    const char *error = snos_output_write(writer, pending, &stats);
    snos_output_free(writer);
    return !error && !fflush(sink) && !ferror(sink);
}
```

## Prepare consecutive blocks

The [chain API](registry.h) executes consecutive nonempty 0.14.4 blocks
from one authenticated parent and one set of class images. The
[working client](test_mainnet.c) covers 100 blocks, 374 V3 invokes,
95 paid reverts and four deployments. It rejects changes to the class trie.
The harness uses independently pinned historical mainnet data. Python
projects the archive into the input stream. C computes transaction hashes,
executes, checks receipts and effects, audits each hydrated read and derives
each child commitment. No recorded OS memory or trace is an execution input.

From an authorized checkout of
[cairo-vm-lean at 804f25e](https://github.com/starknet-innovation/cairo-vm-lean/tree/804f25e7be81934143bfda3439a732cf109b9023/tools/oracle/fixtures)
set the fixture directory and run from `snos/`.

```sh
export ORACLE=/absolute/path/to/cairo-vm-lean/tools/oracle/fixtures
make check-archive       # all native and archive checks, offline
make check-mainnet       # one block, full snapshot then selected openings
make check-mainnet-live  # refresh that block by RPC, retain the pinned parent
make check-window        # one and four workers, compare ordered captures
make check-witness       # include call inputs, accesses and RPC trace comparison
make check-paths         # independently walk and rehash the staged commitment facts
SNOS_STREAM_ROUNDS=4 make check-stream      # paired end-to-end CLI trials
SNOS_SNAPSHOT_ROUNDS=4 make check-snapshot  # full vs reduced, with negative tests
SNOS_CLASS_THREADS=2 make check-witness     # parallel cold import from seekable input
```

The tests check SHA-256 for all three compressed inputs before use. They
require access to the archive. The public smoke and host tests use local
synthetic inputs. See [measurements](BENCHMARKS.md) for what is timed.

For a node with its own storage, use one immutable registry per initial
parent. Pin the header, historical hash, full CASM including its hints,
Sierra metering version and pricing. Authenticate the requested account
and class paths. The class proof cannot authenticate how hints are
supplied. Release JSON after loading. Keep the engine, original accounts,
initial parent, bound registry and session alive through the last block.

```c
#include "registry.h"

/* registry is already bound. Process an ordered array of parsed blocks.
 * consume() must copy any data it needs beyond the next iteration. */
const char *prepare_window(SnosRegistry *registry, BfSession *session,
                           SnosWorkspace *scratch, const SnosInput *blocks, size_t n,
                           const char *(*consume)(const SnosPrepared *)) {
    if (!n || !blocks || !consume) return "invalid window";
    SnosChain *chain = snos_chain_new(registry, blocks);
    if (!chain) return "check the first parent";
    snos_chain_set_witness(chain, 1);
    const char *why = NULL;
    for (size_t i = 0; i < n; ++i) {
        SnosPrepared job;
        SnosReport report;
        why = snos_chain_prepare(chain, blocks+i, scratch, session, 1, &job, &report);
        if (why) break;
        why = consume(&job);
        if (why) break;
    }
    snos_chain_free(chain);
    return why;
}
```

For low memory leave witness capture disabled. When enabled,
`job.capture.witnesses[i]` owns the VM access log and one calldata span per
receipt call in the caller's arena. Respect `undone` and `apply`. A reverted
execution can have successful validation and fee transfer. These are VM
access records, not a complete Starknet syscall transcript. Check
[host coverage](HOST.md) before consuming them.

For a parent bundle use `snos_snapshot_open` and borrow
`snos_snapshot_registry(snapshot)`. Release the archive bytes after open.
For a node-native store use [snos_registry_load](loader.h) to read and
compile independent CASM records concurrently, bounded to six active
trees. Attachments and error indices follow source order. The result
needs `snos_registry_bind`. Use a single reader for minimum peak memory.

When preparing another job with the same engine, pinned class artifacts
and pricing, `snos_registry_share` selects individual images and
`snos_registry_clone` selects them all. Bind the new registry to an
authenticated parent using its own proof. If its verified class root is
identical, `snos_registry_rebase` can instead reuse the original proof
and return a bound registry. A changed class root is refused. Either
registry may be destroyed first. Keep the new parent and engine alive.

For a consumer that can fail, call `snos_chain_stage` and borrow
`snos_chain_pending`. This exposes both snapshots, the class index and
the checked job. Keep the input and both arenas alive and immutable.
Optionally bind the [typed provider](DISPATCH.md#authenticated-commitment-hints)
and call `snos_chain_run`. Retry that bind and run without re-executing
Blockifier. After successful publication call `snos_chain_commit` with the
acknowledged block hash. A wrong hash or failed latest OS attempt blocks
the commit. `snos_chain_discard` drops the child for replacement at the
same height. Only one job can be pending per chain.

Use `snos_chain_fork` between blocks to retain a checkpoint or evaluate
a competing branch. The fork shares the immutable committed state in
constant space and inherits the witness setting. A pending job prevents
forking. Either chain can advance or be freed first. Keep the original
registry and its dependencies alive until the last chain is freed. Use
separate sessions, arenas and parsed inputs for concurrent branches.
Bound your checkpoint count because each retained state keeps its own
changes live. The archive test resumes at height 20061050 after freeing
the original chain and compares the full witness and visible call digests.

For a single block use `snos_registry_state` and `snos_prepare`. For an
integrated OS callback use `snos_chain_block` **instead of** preparing that
height first. It stages the child and advances only after provider finish.
I/O and proving happen later. A consumer failure after a successful call
does not rewind the chain. Preserve the finished run until publication or
restart from a trusted parent. A failed prepare or OS call leaves the chain
unchanged. Discard every partial view. This API cannot fetch unknown keys
or missing sibling paths mid-block. Rebuild from a complete opening on a
fault.

Use [snos_access_plan](access.h) on successful captures to prefetch only
the class keys, accounts and slots used by a repeat workload. Include any
needed deletion siblings. It copies keys, never values. Missing reads still
fail. Free this plan with `snos_access_free`. Never treat it as proof of
completeness or use a missing key to imply zero.

## Embedding

Start with [snos.h](snos.h) and [test_block.c](test_block.c).
`snos_block` orchestrates a single candidate, checks the effects and derives
the six expected OS boundary words from the parsed input. It returns a
diagnostic on failure and never returns a partial run. A failed candidate
may have written scratch bytes. Only consume a successful result.

1. Initialize libcurl once. Use `snos_input_fetch_system` for the empty profile
   or `snos_input_fetch` for the normal batch. The 32 MiB input cap applies
   after HTTP decompression. Pass bytes to `snos_input_parse`, then free them.
2. Reserve two disjoint malloc arenas for envelopes and capture. Supply the
   [parent reader and resolver](HOST.md) and a state transition check for
   nonempty blocks. Use `snos_parent_check` for supported changes. A state
   diff cannot establish the initial values of
   reads in nested or reverted calls.
3. Supply a version-specific `SnosProvider`. Its prepare callback receives
   the validated capture and returns a pinned program and hint callbacks.
   Its finish callback checks host scopes and complete hint consumption.
   Both hooks are required. The port includes a [test producer](test_os.c)
   for recorded assignments. **The native mainnet implementation of those
   hints is outstanding.** Do not substitute the recorded test provider.
4. Pass the completed run to `snos_members` to consume a member stream without
   an intermediate ZIP. Alternatively call `snos_save` with a new pathname.
   It syncs the private file before linking it into place. The caller owns
   directory durability. For smaller archives use
   `snos_save_as(run, path, SNOS_COMPACT)`. Call `snos_free` and `snos_input_close` when finished.

```c
SnosRun *run = NULL;
SnosReport report;
const char *error = snos_block(input, workspace, state, provider, &run, &report);
if (error) return error;
CvmError saved = snos_save(run, destination);
snos_free(run);
return saved ? cvm_error(saved) : NULL;
```

For the standalone VM API, set `SnosPlan.capacity` to upper bounds in cells.
Segment 0 is the exact code length. Use segment 1 for the stack, segments 2–12 for the eleven
all_cairo builtins, zero capacity at 5 (ECDSA), 13 and 14 (return segments),
four cells at 15 (modular zeros) and 16 onward for host allocations.
The recorded profile also accepts a single coalesced auxiliary segment at
15. Its original segment boundaries cannot be recovered. The producer
checks final pointer extents, return pointers, builtins, full output flags
and the six public boundary words. Keep ECDSA and KZG cases out of this profile.

For repeated jobs reuse a read-only `CvmProgram` and `CvmPedersenTable`
through the plan. They must outlive each resulting run. Mutable memory and
access bits stay private per run. The trace window holds at most 1,024 rows.
An arena must never overlap the input or another live result.

## Recorded jobs

Ported from [Stwo-Zig #556](https://github.com/starknet-innovation/stwo-zig/pull/556)
at `a0edecd5d56af894b039350716bdc2fb9f5996e2` under Apache-2.0.
The C runner links the adjacent VM. The installed proof path stays in
Stwo-Zig and uses its Rust bootloader adapter, Zig CPU prover and two
verifiers. Keep the fixture checkout and any private job data trusted.

```sh
# Optional, one-time sparse checkout. For an existing checkout export STWO instead.
make fixtures
export STWO="$PWD/build/stwo"
make -j3 check CASES="15627905-15627907 15627902-15627904 15627902-15627907 15630654-15630683"
```

The binary uses Linux /proc/self/fd and a same-filesystem hard link for
no-replace publication. Use a trusted directory and immutable regular input
files. All output paths must be new. Keep jobs private and consume only on
successful exit.

```sh
set -eu
umask 077
work=$(mktemp -d)
src=$STWO/vectors/starknet/mainnet/pies/leaves/15627905-15627907.zip
echo "e7e76d57001b6b05eac0024d8b8262a85ce496c95e96c9f22f4f6e71079f22f6  $src" | sha256sum -c -
pin=364a9c3a07da12c832b25f4a77c6949692aebd0accd9d84605bf88980a73b40c
build/snos-c capture "$src" "$work/job.zip"
build/snos-c build "$work/job.zip" "$work/leaf.zip" "$pin"
python3 -m zipfile -t "$work/leaf.zip"
build/snos-c mainnet "$work/job.zip" "$work/live.zip" "$pin"
```

Capture is a one-time cost per recorded job. The second command needs only
the sparse job and trusted pin. The last command additionally queries
`https://mainnet.nodes.starknet.org/rpc/v0_10`. A bounded batch contains
the chain ID and one getBlockWithTxHashes request per height from predecessor
through last block. A getStateUpdate request for each included block checks
its block hash and old and new roots against consecutive headers. This checks
root continuity without recomputing the roots from the state diffs. The client
also checks accepted status, heights, parent links and both OS boundaries.
It rejects incomplete or duplicate IDs and sends
only public block numbers. The `recorded` mode takes a saved JSON-RPC batch
response as a final argument and performs the same comparison offline.
Neither option independently authenticates the RPC provider.

## Prove and verify

For a sparse checkout first run `git -C "$STWO" sparse-checkout disable`.
Install the CPU product from the Stwo-Zig root with Zig 0.15.2 and Rust.
Keep dependency checkouts outside the source tree.

```sh
cargo fetch --locked --manifest-path tools/stwo-cairo-vm-adapter-rs/Cargo.toml
zig build stwo-cairo-cpu -Doptimize=ReleaseFast
# The locked ruint and stwo-cairo-common need these gates on the pinned nightly.
RUSTFLAGS='-Zcrate-attr=feature(const_slice_reverse,lazy_get)' \
  cargo +nightly-2025-07-14 build --locked --release --manifest-path tools/stwo-cairo-official-verifier-rs/Cargo.toml
```

Back in this directory, run one of these in the shell with STWO, work and pin set.

```sh
make prove JOB="$work/job.zip" PINNED_DIGEST="$pin" DEST="$work/offline"
make prove-memory JOB="$work/job.zip" PINNED_DIGEST="$pin" DEST="$work/sealed"
make prove-live JOB="$work/job.zip" PINNED_DIGEST="$pin" DEST="$work/live"
```

For `prove-memory` and `prove-memory-live` the adapter reads a sealed
in-memory descriptor. The evidence omits the PIE. To supply another local
consumer directly, run `build/snos-c handoff "$work/job.zip" "$pin" -- program @PIE@`.
The placeholder must occur exactly once as an argument after the program.
The consumer and adapter need access to the parent's /proc file descriptors.
Keep the consumer synchronous. The descriptor closes once the command exits.

For disk modes the Python harness stages the PIE, binary proof, CPU report and Rust verdict
in a temporary directory. It checks the exact PIE digest and matches both proof
hashes to the generated file before moving the bundle to DEST. It never publishes
a failed verifier run as a successful example.

## Reconstruction contract

The compact job has the four unchanged JSON members and a private snos.cells
stream. It is intentionally not a valid PIE. Do not give it to the bootloader.

1. Capture validates ordered 40-byte cells, replays assigned memory in
   4,096-row windows and records first accesses. An operand read takes
   precedence over any destination alias. A call supplies its own frame
   and return address. An assertion supplies its destination, or an output
   via the inverse copy rule. Unclassified cells remain explicit.
2. Capture drops the program segment, derived stack cells and every output
   cell. It rejects any output that is not reconstructible by these rules.
   Unread explicit cells, builtin segments, extra segments, resources and
   additional data remain part of the trusted input.
3. Build decodes the program from metadata. It loads the sparse assignments,
   rejects explicit program or output cells and runs once with deduction.
   It checks the entry frame, exact steps, final registers, returned builtin
   pointers, builtin calculations, output coverage and flags.
4. The pin is SHA-256 of the concatenated raw SHA-256 digests of version.json,
   metadata.json, additional_data.json, execution_resources.json and complete
   memory.bin in that order. ZIP timestamps and compression do not affect it.
   Obtain the pin from an independent trusted source. Generating a pin from
   untrusted input is not verification.

Input is restricted to the canonical compiler serialization, eleven ordered
builtins, empty ECDSA, at most 32 million reserved cells, 100 million steps,
1 GiB of PIE memory and 32 MiB per JSON member. The installed adapter's
256 MiB archive cap is enforced before publication. Unexpected profiles can
fail closed. No general untrusted ZIP or arbitrary-program admission is intended.

## Controlling the working set

Run `build/snos-c inspect "$work/job.zip"` to estimate input cells and VM
reservation before scheduling. Inspection labels its output unverified.
For a native plan, `snos_preflight` estimates logical payload and bitmap costs.
`snos_seal_take(&run, workers, &fd, &released)` consumes the completed run
and can release private pages during encoding. Close fd after use.
`snos_seal` leaves the run intact. Both use STORE for small inputs and
parallel compression above a 96 MiB estimate. Budget for shared memory.

The recorded CLI accepts these optional settings. Invalid settings fail
before publication. The in-process API takes budgets in the plan instead.

| Setting | Values and default | Effect |
| --- | --- | --- |
| `SNOS_MAX_CELLS` | 1 to 32,000,000, default 32,000,000 | Reject larger segment reservations before creating the VM. This is a cell budget, not an RSS cap. |
| `SNOS_IO_THREADS` | 2 or 3, default 3 with at least three online CPUs | Use a separate digest worker at 3. Both modes use bounded queues. |
| `SNOS_CHECK_THREADS` | 1 to 4. Automatic uses 1, 2 or 3 depending on online cores and I/O mode. | Parallel Pedersen verification starts at 1,024 rows. Each range uses private scratch. Publication waits for all checks. |
| `SNOS_HUGEPAGES` | 0 (default) or 1 | Request Linux transparent huge pages for aligned interior regions of dense segments. Measure minor faults and RSS before opting in. |
| `SNOS_REPLAY_OVERLAP` | 0 (default) or 1 | With three I/O threads only, encode immutable full-replay prefixes during import. This adds a bounded queue and can increase CPU contention. |
| `SNOS_DEFLATE` | 0, 1 or parallel. Disk defaults to 0. Handoff defaults to automatic selection. | Level 1 favors size. Parallel uses bounded independent compression workers. |

For a colocated consumer, `snos_members` avoids archive compression, fsync
and a later unzip. A sink can receive earlier chunks before an error.
Do not publish or prove the stream until the call returns `CVM_OK`.
The bundled Stwo adapter consumes a ZIP. Integrating a direct sink with
that adapter is separate work.

## Repeat measurements

```sh
ROUNDS=4 make io-bench CASES="15627905-15627907 15630654-15630683"
ROUNDS=4 make benchmark CASES="15627905-15627907 15630654-15630683"
```

The isolated test oracle uses cairo-vm 3.2.0 and checks its dependency
versions and checksums against the installed adapter lock. It uses
cairo_run_pie with secure execution and the all_cairo layout. It writes the
regenerated PIE using Rust's standard writer. The C replay command starts
from the same full ZIP and checks assigned memory. C build starts further
along, from a captured sparse job. The harness rotates order, starts fresh
processes, checks each output, and reports wall time, peak RSS in KiB, stage
clocks and output bytes. Process wall time includes synchronization. File
comparison runs after the clock. Capture, RPC, Rust SNOS preparation, proof
generation and verification are outside these replay measurements. See
[measurements and qualification](BENCHMARKS.md) and [pre-port results](RESULTS.md).

The scoped GitHub workflow runs fixture and sanitizer checks on code changes.
For a push touching the tool or workflow, the commit markers `[snos-mainnet]`,
`[snos-io]`, `[snos-bench]` and `[snos-proof]` request live checks, I/O timing, replay timing
and three-block proof parity respectively. Only the proof marker runs the
expensive CPU build. The evidence artifact excludes the witness and PIE.
