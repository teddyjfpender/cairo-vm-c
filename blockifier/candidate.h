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
} BfHost;

typedef struct {
    size_t index;
    BfBouncerWeights weights;
    BfWeight totals;
} BfSummary;

/* Always enable the bouncer. NULL config uses the upstream defaults.
 * Keep every input and its referenced arrays alive and immutable,
 * including from callbacks, until return. Hashes may be prepared ahead.
 * The optional hash is required precisely for block numbers >= 10.
 * index identifies the first failed transaction or count at block close. */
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
