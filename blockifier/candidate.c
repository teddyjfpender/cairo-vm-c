#include <string.h>
#include "candidate.h"

BfStatus bf_run_candidate(const CvmEngine *engine, const BfHost *h,
                          const BfBlock *block, const Felt *old_hash,
                          const BfBouncerConfig *config,
                          const BfInput *inputs, size_t count, BfSummary *out)
{
    BfState *state;
    BfBouncerConfig defaults;
    BfLimits limits;
    BfExecutor *exec;
    BfStatus status;
    if (!out) return BF_INVALID;
    memset(out,0,sizeof *out);
    if (!engine || !h || !h->read || !h->resolve || !block || (count && !inputs) ||
        (block->number >= 10) != (old_hash != NULL) ||
        (old_hash && !felt_valid(old_hash))) return BF_INVALID;
    if (!config) {
        bf_bouncer_defaults(&defaults);
        config = &defaults;
    }
    bf_limits(&limits);
    limits.bouncer = bf_bouncer_create(config);
    if (!limits.bouncer) return BF_LOCAL;
    state = bf_state_create(h->read,h->context);
    exec = NULL;
    status = BF_LOCAL;
    if (!state || !bf_state_preprocess(state,block->number,old_hash)) goto done;
    exec = bf_create(BF_ABI_VERSION,engine,state,h->resolve,h->context,block,&limits);
    if (!exec) goto done;
    status = bf_candidate(exec,inputs,count,h->receipt,h->context,&out->index);
    if (status != BF_INCLUDED) goto done;
    status = BF_LOCAL;
    if (!bf_bouncer_finalize(limits.bouncer,state)) goto done;
    if (h->os_reads && !bf_state_os_reads(state,h->os_reads,h->context)) goto done;
    if (h->diff && !bf_state_diff(state,0,h->diff,h->context)) goto done;
    if (h->compressed && !bf_state_compressed_diff(state,h->compressed,h->context)) goto done;
    out->weights = bf_bouncer_weights(limits.bouncer);
    out->totals = bf_weight(exec);
    status = BF_INCLUDED;
done:
    bf_destroy(exec);
    bf_state_destroy(state);
    bf_bouncer_destroy(limits.bouncer);
    return status;
}
