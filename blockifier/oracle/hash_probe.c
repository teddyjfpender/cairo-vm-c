/* Diagnostic only. Link instead of work.c into the serial window example.
 * Re-hash the actual immutable block, including scalar tails, in alternating
 * order. Each schedule owns an initially empty cache across the traversal.
 * Report only times inside the two hash loops. Never score session latency
 * with this probe linked in. */
#define _POSIX_C_SOURCE 200809L
#include "parallel.h"
#include "hash_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static BfHashCache cache[2];
static size_t blocks, txs, prepared, width;
static unsigned long ns[2];

static unsigned long now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&ts)) abort();
    return (unsigned long)ts.tv_sec*1000000000UL+(unsigned long)ts.tv_nsec;
}

static void compare(const BfInput *in, size_t count, const Felt *id)
{
    BfLimits limits;
    Felt *results, *out, expected;
    size_t pass, mode, i, n;
    unsigned long start;
    if (count > (size_t)-1/sizeof *results/2) abort();
    results = malloc(2*count*sizeof *results);
    if (!results) abort();
    bf_limits(&limits);
    for (pass = 0; pass < 2; ++pass) {
        mode = (pass+blocks) & 1;
        out = results + mode*count;
        start = now();
        for (i = 0; i < count; i += n) {
            n = 0;
            if (mode && width > 1 && count-i > 1)
                n = bf_hash_candidates(cache+mode,out+i,in+i,count-i,1,limits.vm.cells,id);
            if (n) {
                prepared += n;
            } else {
                if (!bf_cached_hash(cache+mode,out+i,&in[i].tx,id)) abort();
                n = 1;
            }
        }
        ns[mode] += now()-start;
    }
    for (i = 0; i < count; ++i) {
        if (!bf_tx_hash(&expected,&in[i].tx,id) ||
            memcmp(results+i,&expected,sizeof expected) ||
            memcmp(results+count+i,&expected,sizeof expected)) abort();
    }
    free(results);
    txs += count;
}

BfStatus __real_bf_session_run_capture(BfSession *, const BfHost *, const BfBlock *,
    const Felt *, const BfBouncerConfig *, const BfInput *, size_t, size_t,
    BfParallelStats *, BfRevertSink, BfVisit, BfSummary *);
BfStatus __wrap_bf_session_run_capture(BfSession *s, const BfHost *host, const BfBlock *block,
    const Felt *old, const BfBouncerConfig *config, const BfInput *in, size_t count,
    size_t workers, BfParallelStats *stats, BfRevertSink revert, BfVisit visit, BfSummary *out)
{
    BfStatus status = __real_bf_session_run_capture(s,host,block,old,config,in,count,workers,
                                                    stats,revert,visit,out);
    if (workers != 1 || status != BF_INCLUDED || out->index != count) abort();
#ifdef CVM_POSEIDON_MANY
    width = cvm_poseidon_width();
#else
    width = 1;
#endif
    if (count) compare(in,count,&block->chain_id);
    ++blocks;
    return status;
}

__attribute__((destructor))
static void report(void)
{
    fprintf(stderr,"{\"blocks\":%lu,\"txs\":%lu,\"prepared\":%lu,\"width\":%lu,"
            "\"scalar_ns\":%lu,\"candidate_ns\":%lu}\n",
            (unsigned long)blocks,(unsigned long)txs,(unsigned long)prepared,
            (unsigned long)width,ns[0],ns[1]);
}
