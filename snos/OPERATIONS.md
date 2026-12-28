# Integrating and qualifying SNOS-C

**Use the native witness path in shadow mode. Keep the existing production
SNOS and compare results before admitting any new path to the prover.**
The product boundary is a checked execution capture for supported inputs.
A fresh mainnet block cannot yet be turned into a production PIE here.

The [original port](https://github.com/starknet-innovation/stwo-zig/pull/556)
lives alongside [Blockifier-C](../blockifier/README.md) in
[PR 42](https://github.com/teddyjfpender/cairo-vm-c/pull/42). Build all
three libraries from the same reviewed tree. The public C structs have no
cross-revision ABI guarantee. Recompile clients when updating the SDK.

## Choose the boundary

| Job | Suggested interface | What a successful call establishes |
| --- | --- | --- |
| Check an advertised delta | `snos-fetch state` | A change set is consistent with authenticated parent and child state. It does not establish transaction execution. |
| Execute an empty supported block | `snos-execute execute` | The historical write and alias counter are authenticated, Blockifier runs and the child commitment matches. |
| Execute transactions and prepare hints | `snos-prepare` or [index.h](index.h) | Supported V3 replay, ordered effects, authenticated reads, receipt checks and a recomputed child commitment. JSON says `"pie":false`. |
| Run consecutive blocks | [registry.h](registry.h) or `snos-prepare --stream` | Each accepted child extends the prior checked state. All necessary openings must be present at import and the class commitment must remain unchanged. |
| Execute a supplied OS | [dispatch.h](dispatch.h) and [os.h](os.h) | The supplied program executed within its budgets and passed boundary checks. The integrator is responsible for an exact trusted program, complete map and hint semantics. |
| Reconstruct a recorded job | `snos-c build` or `handoff` | A fixed-profile archive was regenerated and matched a trusted member digest. Only a separate proof run establishes verifier acceptance. |

Nonempty qualification covers **0.14.4 chained pricing with existing V2
classes**. The 100-block window exercises 374 invokes including 95 reverts
and four deployments within execution. Decoding a transaction type does
not imply support for every transition it can induce. The recorded
fixtures cover a different, 0.14.3 full-output profile without KZG.

## Trust and lifecycle

1. Authenticate the network, height, block hash, header chain, parent
   hash, historical hash and state roots through your own node. The CLI
   checks internal consistency and the supplied pin. It does not
   independently establish consensus or finality.
2. At ingestion pin the complete immutable [parent archive](README.md#prepare-a-nonempty-block),
   including hints, Sierra metering metadata and pricing. A compiled-class
   commitment alone does not bind all of this data. Issue indexes and
   bundles once from the audited input. Store the archive SHA-256,
   derivative pin, encoding, parent identity and build revision together
   in trusted storage. Never infer an expected pin from a downloader's
   response or substitute one kind of digest for another.
3. For isolated work use a [range reader](README.md#read-parent-ranges).
   The full class multiproof and every used record are checked, including
   speculative reads. No assertion is made about unfetched payload bytes.
   Use `snos_index_snapshot` for a full import before running a window.
   Keep the range source immutable. Cap object size and requests at the
   service boundary. Serial range callbacks can run on a worker.
4. Maintain one engine, an exclusive session per live job and separate
   decode and capture arenas. Bound the number of simultaneous jobs by
   measured peak resident memory, CPU quota, I/O and prover queue depth.
   The CLI reserves 8 MiB and 64 MiB arenas. These are not an RSS bound.
   Count decompression scratch, class objects, retained proofs, VM cells,
   shared memory and downstream consumption too. Use the in-process API
   for explicit budgets. Set deadlines and backpressure outside callbacks.
5. Stage and inspect a block before acknowledgement. Treat captures,
   proofs and parent rows as private data. Keep only aggregate timings,
   counts, versions and outcome codes in general logs. Run in a private
   directory with `umask 077`. Use a new destination for every disk write.

### Acknowledgement and retries

For a chain, enable `snos_chain_set_witness(chain,1)` before staging.
Call `snos_chain_stage`, then `snos_chain_pending`. Use the returned view
to serialize or run a provider. Persist the accepted height, block hash,
parent hash, roots and durable output identifier together in the node's
own journal. Only then call `snos_chain_commit` with the exact staged
hash. A failed latest OS attempt prevents commit. Retrying it requires a
fresh dispatcher binding. For cancellation, call `snos_chain_discard`.
A fork shares the last committed state. Create it before staging. No
fork or pending pointer survives process restart.

For a single parent, `snos_index_stage` and `snos_index_pending` retain
both states. Use `snos_dispatch_bind_index` for maps with commitment or
contract hints and `snos_index_run_os` for each attempt. A missing image
or unsupported handler is an error. These calls never fetch data or run
Blockifier again. When done, `snos_index_discard` releases the child.
The reader stays bound to the original parent. For the next parent,
open its own authenticated index and use `snos_index_share_classes` to
reuse only images with identical class keys, compiled hashes, raw lengths
and complete record digests. This also works with the borrowed index from
`snos_bundle_index`. Free the bundle, never its borrowed reader.

Never overwrite the workspace, free the input or mutate the pending
view between stage and discard or commit. Keep dispatchers, borrowed
tables and compiled programs alive through their documented lifetimes.
For a durable consumer use an idempotency key including network, block
hash, profile, program and map pins. A retry can deliver the same record
again.

| Symptom | Action |
| --- | --- |
| Bad digest, header, receipt, proof, root or output | Quarantine the input. Recheck independent anchors and implementation versions. Do not retry with weaker validation. |
| Missing state or class | Obtain the missing authenticated openings, including deletion siblings. Use [parent extension](PATRICIA.md#extending-a-partial-parent) or issue a new archive. Retry from the last committed parent. |
| Workspace exhausted | Retry with larger, disjoint arenas within the service budget. Check the return code and `SnosReport` before reading any output. |
| Broken sink, truncated frame, disk full or timeout | Drop the incomplete record. Reset the sink before retrying. A successful write callback or stdout flush alone does not mean durable delivery. |
| Late sync or pin-output failure | A complete new file may already exist after the link. Check its contents against independent anchors and reconcile the journal before reuse. Do not overwrite blindly. |
| Reorg or restart | Resume from the latest matching committed parent or reload its verified snapshot. Invalidate descendants of the replaced block. |
| Unknown fork, unresolved site or unsupported syscall | Keep the native path disabled for this job. Use the reference implementation and record a minimal reproducible case. |

## Build and release checks

Run from `snos/` on a clean 64-bit Linux checkout with the
[listed dependencies](README.md#build-and-test). Use separate checkouts for
different compiler flags, as the underlying VM and Blockifier have shared
build directories. Keep the exact Git SHA and dependency versions with
the [SDK manifest](PACKAGING.md). A checksum is not a signature.

```sh
set -eu
umask 077
make -j3 check-native check-dist
# With the authorized three-file archive, locally and without RPC
: "${ORACLE:?set ORACLE to the pinned fixtures directory}"
SNOS_CLASS_THREADS=3 make -j3 check-archive ORACLE="$ORACLE"
make check-paths ORACLE="$ORACLE"
# The following fetch requires GitHub. Use a new STWO path.
export STWO="$PWD/build/stwo"
make fixtures
make -j3 check CASES="15627905-15627907 15627902-15627904 15627902-15627907 15630654-15630683"
```

Run the [proof recipe](README.md#prove-and-verify) against the pinned
toolchain. Compare the expanded members, compact input digest and proof
bytes with the original. Check both verifiers and a deliberately truncated
proof. Keep receipts outside the worker. The [latest measurements](BENCHMARKS.md)
separate archive creation, cold import, execution, serialization and replay.

## Work needed for production mainnet PIEs

1. **Pin the actual program and every site.** Start in [DISPATCH.md](DISPATCH.md)
   and [dispatch.h](dispatch.h). Obtain the deployed artifact, compiler
   version, constants and reference processor for each fork. Generate the
   typed PC list with reference offsets, AP tracking, scope order and a
   coverage manifest. Reject even one missing, reordered or unknown hint.
   Independently compare the complete site inventory with Rust.
2. **Close the execution gap.** Extend [host.c](host.c), [dispatch.c](dispatch.c)
   and [os.c](os.c) for ordered nested syscall responses, exact class facts,
   bytecode trees, remaining class hints, legacy execution, segment
   allocation and relocation, state updates and any required DA modes.
   Add both a Rust differential fixture and a rejection case per handler.
3. **Connect real node state.** Wire missing-path acquisition, changing
   class commitments, declarations, replacements and fork schedules to
   independently authenticated storage. Exercise reorgs, cancellation and
   resource exhaustion. Measure cold fetch and persistence separately.
4. **Gate fresh output and cost.** Begin with identical parent data and
   accepted blocks on each engine. Exclude recorded assignments and
   post-state values as execution inputs. Require matching public output,
   resource accounting, memory and trace comparisons, plus independently
   verified proofs on small and large jobs. Then compare elapsed time
   through durable publication, CPU seconds, p50/p95/p99, peak RSS, read
   and write bytes, and total cost at fixed load. Report proving time
   separately. A speedup in one stage cannot establish the 25× target.
