#ifndef BF_PARALLEL_H
#define BF_PARALLEL_H
#include "candidate.h"

#define BF_MAX_WORKERS 64

/* Diagnostics only. The retry count depends on the schedule. */
typedef struct { size_t workers, retries; } BfParallelStats;

/* Same output contract as bf_run_candidate. workers includes the caller
 * and must be in [1, BF_MAX_WORKERS]. stats may be NULL. One worker uses
 * the serial path. Otherwise callbacks are serialized but may run on
 * different threads. Reads and resolves can be speculative, including
 * beyond the first bad transaction. Pin a deterministic parent and retain
 * all class images and input buffers until this function returns. */
BfStatus bf_run_parallel(const CvmEngine *engine, const BfHost *host,
                         const BfBlock *block, const Felt *old_hash,
                         const BfBouncerConfig *config,
                         const BfInput *inputs, size_t count, size_t workers,
                         BfParallelStats *stats, BfSummary *out);
BfStatus bf_run_parallel_with_reverts(const CvmEngine *engine, const BfHost *host,
                                      const BfBlock *block, const Felt *old_hash,
                                      const BfBouncerConfig *config,
                                      const BfInput *inputs, size_t count, size_t workers,
                                      BfParallelStats *stats, BfRevertSink revert, BfSummary *out);

/* Optional warm execution. One session belongs to one engine and one
 * caller at a time. Reuse VM scratch across candidates, never state or
 * admission results. Repeated successful class resolutions can be shared
 * within a candidate. Threads are retained lazily up to the peak width.
 * Destroy only between calls. Keep the engine alive until then.
 * Use the same callback and discard rules as bf_run_parallel_with_reverts. */
typedef struct BfSession BfSession;
BfSession *bf_session_create(const CvmEngine *engine);
void bf_session_destroy(BfSession *session);
BfStatus bf_session_run(BfSession *session, const BfHost *host,
                        const BfBlock *block, const Felt *old_hash,
                        const BfBouncerConfig *config,
                        const BfInput *inputs, size_t count, size_t workers,
                        BfParallelStats *stats, BfRevertSink revert, BfSummary *out);

/* As above, optionally visiting raw pre-block values of the ordered
 * execution before finalization adds alias reads. Includes write-only
 * leaves (notably preprocessing) and declaration markers. The visitor
 * uses host->context. Zero aborts the candidate. Discard all staged data
 * unless the call returns BF_INCLUDED, even after a complete visit. */
BfStatus bf_session_run_capture(BfSession *session, const BfHost *host,
                                const BfBlock *block, const Felt *old_hash,
                                const BfBouncerConfig *config,
                                const BfInput *inputs, size_t count, size_t workers,
                                BfParallelStats *stats, BfRevertSink revert,
                                BfVisit capture, BfSummary *out);

/* As above, also report the final ordered attempt to witness(host->context,
 * index, view) after each receipt and before the optional revert callback.
 * This includes failed inner calls and marks a paid revert's execute
 * accesses undone, leaving validation and transfer intact. No speculative
 * attempt is reported. Stage all outputs until the block returns BF_INCLUDED.
 * The transaction limits are bf_limits().calls, words of calldata and
 * vm.accesses, with BF_LIMIT on overflow. NULL disables witness capture. */
BfStatus bf_session_run_witness(BfSession *session, const BfHost *host,
                                const BfBlock *block, const Felt *old_hash,
                                const BfBouncerConfig *config,
                                const BfInput *inputs, size_t count, size_t workers,
                                BfParallelStats *stats, BfRevertSink revert,
                                BfVisit capture, BfSummary *out, BfWitnessSink witness);
#endif
