#include <string.h>
#include "parallel_internal.h"
#include "execute_internal.h"
#include "fee_internal.h"

/* The immutable class description is shared by validation, execution,
 * transfer and admission. Declaration and class-hash state reads still
 * pass through each transaction's journal. Never retain a reader miss. */
int bf_pinned_class(void *ctx, const Felt *hash, BfClass *out)
{
    BfClassCache *cache = ctx;
    unsigned i = (unsigned)(hash->limb[0] ^ hash->limb[2]) % BF_CLASS_SLOTS;
    if ((cache->used & (1U << i)) && BF_EQ(hash,cache->keys+i)) {
        *out = cache->values[i];
        return 1;
    }
    if (cache->host->resolve(cache->host->context,hash,out) != 1) return 0;
    cache->keys[i] = *hash;
    cache->values[i] = *out;
    cache->used |= 1U << i;
    return 1;
}

BfStatus bf_run_block(const CvmEngine *engine, const BfHost *h,
                      const BfBlock *block, const Felt *old_hash,
                      const BfBouncerConfig *config,
                      const BfInput *inputs, size_t count, BfSummary *out,
                      BfRun run, BfRunOptions *ctx, BfVisit capture)
{
    BfState *state;
    BfScratch *scratch = ctx->scratch;
    BfBouncerConfig defaults;
    BfLimits limits;
    BfWeight totals;
    BfStatus status;
    if (!out) return BF_INVALID;
    memset(out,0,sizeof *out);
    if (!engine || !h || !h->read || !h->resolve || !block || (count && !inputs) ||
        count > (size_t)-1/sizeof *inputs || (block->number >= 10) != (old_hash != NULL) ||
        (old_hash && !felt_valid(old_hash))) return BF_INVALID;
    if (!bf_block_schedule(block,0)) return BF_UNSUPPORTED;
    if (!config) {
        bf_bouncer_defaults(&defaults);
        config = &defaults;
    }
    bf_limits(&limits);
    /* Replacing a session worker on a call with many arrays also drops
     * its Pedersen and EC caches. Start halfway to the 512-segment retry
     * and double the byte ceiling to preserve the same call depth. */
    if (scratch) {
        limits.vm.cache_pairs = 2048;
        limits.vm.segments = 256;
        limits.vm.bytes = 1UL << 33;
    }
    limits.bouncer = bf_bouncer_take(scratch ? &scratch->bouncer : NULL,config);
    if (!limits.bouncer) return BF_LOCAL;
    state = bf_state_take(scratch ? &scratch->block : NULL,h->read,h->context);
    status = BF_LOCAL;
    if (!state || !bf_state_preprocess(state,block->number,old_hash)) goto done;
    ctx->classes.host = h;
    ctx->classes.used = 0;
    status = run(ctx,engine,h,block,&limits,state,inputs,count,&out->index,&totals);
    if (status != BF_INCLUDED) goto done;
    status = BF_LOCAL;
    /* Only the ordered state, before alias allocation and OS hydration.
     * A speculative or rejected suffix must never enter a proof capture. */
    if (capture && !bf_state_reads(state,capture,h->context)) goto done;
    if (!bf_bouncer_finalize(limits.bouncer,state)) goto done;
    if (h->os_reads && !bf_state_os_reads(state,h->os_reads,h->context)) goto done;
    if (h->diff && !bf_state_diff(state,0,h->diff,h->context)) goto done;
    if (h->compressed && !bf_state_compressed_diff(state,h->compressed,h->context)) goto done;
    out->weights = bf_bouncer_weights(limits.bouncer);
    out->totals = totals;
    status = BF_INCLUDED;
done:
    bf_state_release(scratch ? &scratch->block : NULL,state);
    bf_bouncer_release(scratch ? &scratch->bouncer : NULL,limits.bouncer);
    return status;
}

BfStatus bf_serial(void *ctx, const CvmEngine *engine, const BfHost *h,
                       const BfBlock *block, const BfLimits *limits, BfState *state,
                       const BfInput *inputs, size_t count, size_t *index, BfWeight *totals)
{
    BfExecutor *exec;
    BfStatus status;
    BfRunOptions *options = ctx;
    BfRevertSink revert = options->revert;
    exec = bf_create_cached(BF_ABI_VERSION,engine,state,
                            options->scratch ? bf_pinned_class : h->resolve,
                            options->scratch ? &options->classes : h->context,
                            block,limits,options->scratch);
    if (!exec) return BF_LOCAL;
    if (!options->scratch) exec->grow = engine;
    exec->large = h->large;
    status = bf_candidate_with_reverts(exec,inputs,count,h->receipt,revert,h->context,index);
    *totals = bf_weight(exec);
    bf_destroy(exec);
    return status;
}

BfStatus bf_run_candidate(const CvmEngine *engine, const BfHost *h,
                          const BfBlock *block, const Felt *old_hash,
                          const BfBouncerConfig *config,
                          const BfInput *inputs, size_t count, BfSummary *out)
{
    return bf_run_candidate_with_reverts(engine,h,block,old_hash,config,inputs,count,NULL,out);
}

BfStatus bf_run_candidate_with_reverts(const CvmEngine *engine, const BfHost *host,
                                       const BfBlock *block, const Felt *old_hash,
                                       const BfBouncerConfig *config,
                                       const BfInput *inputs, size_t count,
                                       BfRevertSink revert, BfSummary *out)
{
    BfRunOptions options;
    options.stats = NULL;
    options.revert = revert;
    options.scratch = NULL;
    return bf_run_block(engine,host,block,old_hash,config,inputs,count,out,bf_serial,&options,NULL);
}
