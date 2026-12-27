/* Optimistic candidate execution with a rolling window of one transaction
 * per worker. One ordered turn covers fee transfer, admission and publish.
 * Only the short state operations and host calls hold the mutex. */
#include <pthread.h>
#include "parallel.h"
#include "parallel_internal.h"
#include "execute_internal.h"

#include <stdlib.h>

typedef struct Worker Worker;

/* A background thread belongs to a session, never to its current block.
 * A non-NULL job borrows the stack-allocated Worker through completion.
 * The owner is the only producer. Both parties use lock to hand off
 * the job and to signal that all access to a block has ended. */
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    pthread_t thread;
    Worker *job;
    int closing;
} Helper;

struct BfSession {
    const CvmEngine *engine;
    BfScratch scratch[BF_MAX_WORKERS];
    Helper helpers[BF_MAX_WORKERS-1];
    size_t started;
    int busy;
};

typedef struct {
    const BfHost *host;
    BfRevertSink revert;
    const BfInput *inputs;
    BfState *state;
    Worker *workers;
    size_t count, width;
    pthread_mutex_t lock;
    /* Protected by lock. Only the owner of next can advance the prefix. */
    size_t next, retries;
    BfWeight totals;
    BfStatus status;
    int stopped;
} Pool;

struct Worker {
    Pool *pool;
    BfState *state;
    BfExecutor *exec;
    size_t index;
    int ordered, stale;
    pthread_t thread;
    pthread_cond_t turn;
};

static int read_parent(void *ctx, BfSpace space, const Felt *a, const Felt *key, Felt *v)
{
    Pool *p = ctx;
    int ok;
    pthread_mutex_lock(&p->lock);
    ok = !p->stopped && bf_overlay_read(p->state,space,a,key,v) == 1;
    pthread_mutex_unlock(&p->lock);
    return ok;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    Pool *p = ctx;
    int ok;
    pthread_mutex_lock(&p->lock);
    ok = !p->stopped && p->host->resolve(p->host->context,hash,out) == 1;
    pthread_mutex_unlock(&p->lock);
    return ok;
}

/* Lock held. No waiting worker may touch the shared bouncer after this. */
static void stop(Pool *p, BfStatus status)
{
    size_t i;
    p->stopped = 1;
    p->status = status;
    for (i = 0; i < p->width; ++i) pthread_cond_signal(&p->workers[i].turn);
}

/* Also validate early returns, e.g. an apparent nonce gap or a failure
 * inside a call that the committed prefix would never have reached. */
static int ordered(void *ctx)
{
    Worker *w = ctx;
    Pool *p = w->pool;
    pthread_mutex_lock(&p->lock);
    while (!p->stopped && w->index != p->next)
        pthread_cond_wait(&w->turn,&p->lock);
    if (!p->stopped) {
        w->ordered = 1;
        w->exec->weight = p->totals;
        w->stale = !bf_overlay_current(p->state,w->state);
        if (w->stale) ++p->retries;
    }
    pthread_mutex_unlock(&p->lock);
    return w->ordered && !w->stale;
}

/* During the ordered turn, every new first touch (including the fee
 * token's sequencer balance) sees the stable prefix. The actual token
 * contract executes exactly once. The bouncer needs only this transaction's
 * diff, which the private journal supplies at the same depth as bf_execute. */
/* Only publish the final ordered attempt. The worker arena is still
 * live and the host sees the same context for both callbacks. */
static void report(Pool *p, BfExecutor *e, const BfReceipt *r)
{
    void *ctx = p->host->context;
    if (p->host->receipt) p->host->receipt(ctx,p->next,r);
    if (r->status == BF_REVERTED && p->revert) p->revert(ctx,p->next,bf_failure(e));
}

static void *run(void *ctx)
{
    Worker *w = ctx;
    Pool *p = w->pool;
    BfReceipt r;
    BfStatus s;
    int stopped;
    for (; w->index < p->count; w->index += p->width) {
        const BfInput *input = p->inputs + w->index;
        bf_overlay_clear(w->state);
        w->ordered = w->stale = 0;
        w->exec->before_transfer = ordered;
        s = bf_execute(w->exec,input,BF_CANDIDATE,&r);
        if (!w->ordered) ordered(w);
        if (!w->ordered) break; /* Earlier failure. */
        if (w->stale) {
            /* No other transactions can publish until this one finishes. */
            bf_overlay_clear(w->state);
            w->exec->before_transfer = NULL;
            s = bf_execute(w->exec,input,BF_CANDIDATE,&r);
        }
        pthread_mutex_lock(&p->lock);
        if (s != BF_INCLUDED && s != BF_REVERTED) {
            stop(p,s);
        } else if (!bf_overlay_publish(p->state,w->state)) {
            stop(p,BF_LOCAL);
        } else {
            report(p,w->exec,&r);
            p->totals = w->exec->weight;
            if (++p->next < p->count) {
                /* Once a full window of retries accounts for at least
                 * half the prefix, stop duplicating execution. */
                if (p->retries >= p->width && 2*p->retries >= p->next)
                    stop(p,BF_INCLUDED);
                else pthread_cond_signal(&p->workers[p->next % p->width].turn);
            }
        }
        stopped = p->stopped;
        pthread_mutex_unlock(&p->lock);
        if (stopped) break;
    }
    return NULL;
}

static void *serve(void *ctx)
{
    Helper *h = ctx;
    Worker *job;
    pthread_mutex_lock(&h->lock);
    for (;;) {
        while (!h->job && !h->closing) pthread_cond_wait(&h->changed,&h->lock);
        if (h->closing) break;
        job = h->job;
        pthread_mutex_unlock(&h->lock);
        run(job);
        pthread_mutex_lock(&h->lock);
        h->job = NULL;
        pthread_cond_signal(&h->changed);
    }
    pthread_mutex_unlock(&h->lock);
    return NULL;
}

/* Grow before starting transactions or publishing any receipt. On failure
 * the successfully started prefix is idle and remains reusable. */
static int reserve_helpers(BfSession *s, size_t count)
{
    Helper *h;
    while (s->started < count) {
        h = s->helpers+s->started;
        if (pthread_mutex_init(&h->lock,NULL)) return 0;
        if (pthread_cond_init(&h->changed,NULL)) {
            pthread_mutex_destroy(&h->lock);
            return 0;
        }
        if (pthread_create(&h->thread,NULL,serve,h)) {
            pthread_cond_destroy(&h->changed);
            pthread_mutex_destroy(&h->lock);
            return 0;
        }
        ++s->started;
    }
    return 1;
}

static void assign(Helper *h, Worker *w)
{
    pthread_mutex_lock(&h->lock);
    h->job = w;
    pthread_cond_signal(&h->changed);
    pthread_mutex_unlock(&h->lock);
}

static void wait_idle(Helper *h)
{
    pthread_mutex_lock(&h->lock);
    while (h->job) pthread_cond_wait(&h->changed,&h->lock);
    pthread_mutex_unlock(&h->lock);
}

static void retire(Helper *h)
{
    pthread_mutex_lock(&h->lock);
    h->closing = 1;
    pthread_cond_signal(&h->changed);
    pthread_mutex_unlock(&h->lock);
    pthread_join(h->thread,NULL);
    pthread_cond_destroy(&h->changed);
    pthread_mutex_destroy(&h->lock);
}

/* The retry threshold was crossed. All other workers have joined. Reuse
 * the caller's warmed executor on the ordinary serial state, keeping the
 * same bouncer, outer savepoints and absolute receipt indices. */
static void finish_serial(Pool *p)
{
    BfExecutor *e = p->workers[0].exec;
    BfReceipt r;
    BfStatus s;
    e->before_transfer = NULL;
    e->state = p->state;
    e->resolve = p->host->resolve;
    e->ctx = p->host->context;
    e->weight = p->totals;
    for (; p->next < p->count; ++p->next) {
        s = bf_execute(e,p->inputs+p->next,BF_CANDIDATE,&r);
        if (s != BF_INCLUDED && s != BF_REVERTED) {
            p->status = s;
            return;
        }
        report(p,e,&r);
    }
    p->totals = e->weight;
}

static BfStatus parallel(void *ctx, const CvmEngine *engine, const BfHost *host,
                         const BfBlock *block, const BfLimits *limits, BfState *state,
                         const BfInput *inputs, size_t count, size_t *index, BfWeight *totals)
{
    BfRunOptions *options = ctx;
    BfParallelStats *stats = options->stats;
    BfSession *s = options->session;
    Pool pool;
    Worker slots[BF_MAX_WORKERS];
    size_t i, initialized = 0, started = 1;
    memset(&pool,0,sizeof pool);
    memset(slots,0,sizeof slots);
    pool.width = stats->workers;
    pool.count = count;
    pool.host = host;
    pool.revert = options->revert;
    pool.state = state;
    pool.workers = slots;
    pool.inputs = inputs;
    pool.status = BF_LOCAL;
    if (pthread_mutex_init(&pool.lock,NULL)) return BF_LOCAL;
    for (i = 0; i < pool.width; ++i) {
        Worker *w = slots+i;
        if (pthread_cond_init(&w->turn,NULL)) goto done;
        ++initialized;
        w->pool = &pool;
        w->index = i;
        w->state = bf_state_create(read_parent,&pool);
        w->exec = bf_create_cached(BF_ABI_VERSION,engine,w->state,resolve,&pool,block,limits,
                                    options->scratch ? options->scratch+i : NULL);
        if (!w->exec) goto done;
        if (!options->scratch) w->exec->grow = engine;
        w->exec->turn = w;
    }
    if (s && !reserve_helpers(s,pool.width-1)) goto done;
    if (!bf_state_begin(state) || !bf_bouncer_begin(limits->bouncer)) goto done;
    /* The caller owns index zero. No receipt can escape a partial startup. */
    pool.status = BF_INCLUDED;
    for (; started < pool.width; ++started) {
        Worker *w = slots+started;
        if (s) assign(s->helpers+started-1,w);
        else if (pthread_create(&w->thread,NULL,run,w)) {
            pthread_mutex_lock(&pool.lock);
            stop(&pool,BF_LOCAL);
            pthread_mutex_unlock(&pool.lock);
            goto join;
        }
    }
    run(slots);
join:
    for (i = 1; i < started; ++i) {
        if (s) wait_idle(s->helpers+i-1);
        else pthread_join(slots[i].thread,NULL);
    }
    if (pool.status == BF_INCLUDED && pool.next < count) finish_serial(&pool);
    if (pool.status == BF_INCLUDED) {
        bf_state_commit(state);
        bf_bouncer_commit(limits->bouncer);
    } else {
        bf_state_rollback(state);
        bf_bouncer_rollback(limits->bouncer);
    }
    *totals = pool.totals;
    *index = pool.next;
    stats->retries = pool.retries;
done:
    for (i = 0; i < initialized; ++i) {
        bf_destroy(slots[i].exec);
        bf_state_destroy(slots[i].state);
        pthread_cond_destroy(&slots[i].turn);
    }
    pthread_mutex_destroy(&pool.lock);
    return pool.status;
}

BfStatus bf_run_parallel(const CvmEngine *engine, const BfHost *h,
                         const BfBlock *block, const Felt *old_hash,
                         const BfBouncerConfig *config,
                         const BfInput *inputs, size_t count, size_t workers,
                         BfParallelStats *stats, BfSummary *out)
{
    return bf_run_parallel_with_reverts(engine,h,block,old_hash,config,inputs,count,
                                        workers,stats,NULL,out);
}

static BfStatus dispatch(const CvmEngine *engine, const BfHost *host,
                         const BfBlock *block, const Felt *old_hash,
                         const BfBouncerConfig *config,
                         const BfInput *inputs, size_t count, size_t workers,
                         BfParallelStats *stats, BfRevertSink revert, BfSummary *out,
                         BfSession *session)
{
    BfRunOptions options;
    BfParallelStats local;
    size_t i;
    if (!stats) stats = &local;
    memset(stats,0,sizeof *stats);
    if (!out) return BF_INVALID;
    memset(out,0,sizeof *out);
    if (!workers || workers > BF_MAX_WORKERS || (count && !inputs) ||
        count > (size_t)-1/sizeof *inputs) return BF_INVALID;
    if (workers > count) workers = count;
    /* One account's nonce chain is inherently serial. */
    if (workers > 1) {
        for (i = 1; i < count; ++i)
            if (!BF_EQ(&inputs[0].tx.sender,&inputs[i].tx.sender)) break;
        if (i == count) workers = 1;
    }
    stats->workers = workers ? workers : 1;
    options.stats = stats;
    options.revert = revert;
    options.scratch = session ? session->scratch : NULL;
    options.session = session;
    return bf_run_block(engine,host,block,old_hash,config,inputs,count,out,
                        workers <= 1 ? bf_serial : parallel,&options);
}

BfStatus bf_run_parallel_with_reverts(const CvmEngine *engine, const BfHost *host,
                                      const BfBlock *block, const Felt *old_hash,
                                      const BfBouncerConfig *config,
                                      const BfInput *inputs, size_t count, size_t workers,
                                      BfParallelStats *stats, BfRevertSink revert, BfSummary *out)
{
    return dispatch(engine,host,block,old_hash,config,inputs,count,workers,stats,revert,out,NULL);
}

BfSession *bf_session_create(const CvmEngine *engine)
{
    BfSession *s;
    if (!engine) return NULL;
    s = calloc(1,sizeof *s);
    if (s) s->engine = engine;
    return s;
}

void bf_session_destroy(BfSession *s)
{
    size_t i;
    if (!s) return;
    for (i = 0; i < s->started; ++i) retire(s->helpers+i);
    for (i = 0; i < BF_MAX_WORKERS; ++i) bf_destroy(s->scratch[i].idle);
    free(s);
}

BfStatus bf_session_run(BfSession *s, const BfHost *host,
                        const BfBlock *block, const Felt *old_hash,
                        const BfBouncerConfig *config,
                        const BfInput *inputs, size_t count, size_t workers,
                        BfParallelStats *stats, BfRevertSink revert, BfSummary *out)
{
    BfStatus status;
    if (!s || s->busy) return BF_INVALID;
    s->busy = 1;
    status = dispatch(s->engine,host,block,old_hash,config,inputs,count,workers,
                      stats,revert,out,s);
    s->busy = 0;
    return status;
}
