#ifndef BF_CANDIDATE_H
#define BF_CANDIDATE_H
#include "blockifier.h"

/* One isolated block on a pinned parent. All callbacks are synchronous.
 * Stage their outputs and discard them on any error, including a fault
 * while materializing the OS reads after the final transaction. */
typedef struct {
    BfRead read;
    BfResolve resolve;
    BfSink receipt;
    BfVisit diff, compressed, os_reads;
    void *context;
    /* A transaction that needs more than the usual limits runs once more, on a separate
     * worker with the largest ones, which is destroyed after it. This is how many bytes
     * of address space that worker may take, 5 to 11 GB for each depth of calls. There is
     * at most one at a time. With zero there is none, and the block ends with BF_LIMIT,
     * which is no verdict. It can end so in any case: have another executor ready. */
    size_t large;
} BfHost;

typedef struct {
    size_t index;
    BfBouncerWeights weights;
    BfWeight totals;
} BfSummary;

/* Always enable the bouncer. NULL config uses the upstream defaults.
 * The optional hash is required precisely for block numbers >= 10.
 * index identifies the first failed transaction or count at block close.
 * BF_UNSUPPORTED at index 0 before any callback is a version of the block
 * without candidate rules, which bf_version_fault names. */
BfStatus bf_run_candidate(const CvmEngine *engine, const BfHost *host,
                          const BfBlock *block, const Felt *old_hash,
                          const BfBouncerConfig *config,
                          const BfInput *inputs, size_t count, BfSummary *out);

BfStatus bf_run_candidate_with_reverts(const CvmEngine *engine, const BfHost *host,
                                       const BfBlock *block, const Felt *old_hash,
                                       const BfBouncerConfig *config,
                                       const BfInput *inputs, size_t count,
                                       BfRevertSink revert, BfSummary *out);
#endif
