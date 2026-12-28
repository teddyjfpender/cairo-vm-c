/* Optional Linux diagnostic for rust/examples/window.rs. Link with
 * --wrap for the symbols below. Keep it out of timed comparisons.
 * No inputs, outputs or limits are changed. */
#define _POSIX_C_SOURCE 200809L
#include "parallel.h"
#include "execute_internal.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    atomic_ulong calls, ns, steps, partial;
} Work;

static Work validation, execution, transfer, other;
static _Thread_local Work *phase;
static atomic_ulong matching, hashing, cpu, blocks;

static unsigned long now(clockid_t id)
{
    struct timespec ts;
    if (clock_gettime(id,&ts)) abort();
    return (unsigned long)ts.tv_sec*1000000000UL+(unsigned long)ts.tv_nsec;
}

BfStatus __real_bf_session_run_capture(BfSession *, const BfHost *, const BfBlock *,
    const Felt *, const BfBouncerConfig *, const BfInput *, size_t, size_t,
    BfParallelStats *, BfRevertSink, BfVisit, BfSummary *);
BfStatus __wrap_bf_session_run_capture(BfSession *s, const BfHost *host, const BfBlock *block,
    const Felt *old, const BfBouncerConfig *config, const BfInput *in, size_t count,
    size_t workers, BfParallelStats *stats, BfRevertSink revert, BfVisit visit, BfSummary *out)
{
    unsigned long start = now(CLOCK_PROCESS_CPUTIME_ID);
    BfStatus status = __real_bf_session_run_capture(s,host,block,old,config,in,count,workers,
                                                    stats,revert,visit,out);
    cpu += now(CLOCK_PROCESS_CPUTIME_ID)-start;
    ++blocks;
    return status;
}

int __real_bf_cached_hash(BfHashCache *, Felt *, const BfTx *, const Felt *);
int __wrap_bf_cached_hash(BfHashCache *cache, Felt *out, const BfTx *tx, const Felt *id)
{
    unsigned long start = now(CLOCK_THREAD_CPUTIME_ID);
    int ok = __real_bf_cached_hash(cache,out,tx,id);
    hashing += now(CLOCK_THREAD_CPUTIME_ID)-start;
    ++matching;
    return ok;
}

size_t __real_bf_hash_candidates(BfHashCache *, Felt *, const BfInput *, size_t, size_t,
                                  size_t, const Felt *);
size_t __wrap_bf_hash_candidates(BfHashCache *cache, Felt *out, const BfInput *first,
                                  size_t remaining, size_t stride, size_t cells, const Felt *id)
{
    unsigned long start = now(CLOCK_THREAD_CPUTIME_ID);
    size_t n = __real_bf_hash_candidates(cache,out,first,remaining,stride,cells,id);
    hashing += now(CLOCK_THREAD_CPUTIME_ID)-start;
    matching += n;
    return n;
}

BfStatus __real_bf_invoke(BfExecutor *, BfCall, const Felt *, size_t);
BfStatus __wrap_bf_invoke(BfExecutor *e, BfCall call, const Felt *args, size_t count)
{
    Work *previous = phase;
    BfStatus status;
    switch (e->receipt.phase) {
    case BF_VALIDATE: phase = &validation; break;
    case BF_EXECUTE: phase = &execution; break;
    case BF_TRANSFER: phase = &transfer; break;
    default: phase = &other;
    }
    status = __real_bf_invoke(e,call,args,count);
    phase = previous;
    return status;
}

CvmStatus __real_cvm_worker_call(CvmWorker *, const CvmRequest *, CvmReceipt *);
CvmStatus __wrap_cvm_worker_call(CvmWorker *worker, const CvmRequest *req, CvmReceipt *out)
{
    Work *w = phase ? phase : &other;
    unsigned long start = now(CLOCK_THREAD_CPUTIME_ID);
    CvmStatus status = __real_cvm_worker_call(worker,req,out);
    w->ns += now(CLOCK_THREAD_CPUTIME_ID)-start;
    ++w->calls;
    /* Only these statuses define the total resource vector. */
    if (status == CVM_RETURNED || status == CVM_PANICKED) w->steps += out->total.steps;
    else ++w->partial;
    return status;
}

static void print_work(FILE *stream, const char *key, Work *w)
{
    fprintf(stream,",\"%s\":{\"calls\":%lu,\"cpu_ns\":%lu,\"steps\":%lu,\"without_steps\":%lu}",
            key,atomic_load(&w->calls),atomic_load(&w->ns),atomic_load(&w->steps),
            atomic_load(&w->partial));
}

static void write_work(FILE *stream)
{
    fprintf(stream,"{\"blocks\":%lu,\"cpu_ns\":%lu,\"hashes\":%lu,\"hash_cpu_ns\":%lu",
            atomic_load(&blocks),atomic_load(&cpu),atomic_load(&matching),atomic_load(&hashing));
    print_work(stream,"validation",&validation);
    print_work(stream,"execution",&execution);
    print_work(stream,"transfer",&transfer);
    print_work(stream,"other",&other);
    fputs("}\n",stream);
}

#ifndef BF_WORK_FIXTURE
__attribute__((destructor))
static void report(void)
{
    write_work(stderr);
}
#endif
