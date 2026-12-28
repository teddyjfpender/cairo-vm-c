/* Optimistic candidate execution with a rolling window of one transaction
 * per worker. One ordered turn covers fee transfer, admission and publish.
 * Only the short state operations and host calls hold the mutex. */
#include <pthread.h>
#include "parallel.h"
#include "parallel_internal.h"
#include "execute_internal.h"

#include <stdlib.h>

struct BfSession {
    const CvmEngine *engine;
    BfScratch scratch[BF_MAX_WORKERS];
    BfHistory hot[BF_HOT];
    int busy;
};

typedef struct Worker Worker;
typedef struct {
    const BfHost *host;
    BfClassCache *classes;
    BfRevertSink revert;
    const BfInput *inputs;
    BfState *state;
    Worker *workers;
    size_t count, width;
    pthread_mutex_t lock;
    /* Protected by lock. Only the owner of next can advance the prefix. */
    size_t next, retries;
    BfHistory *hot;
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

/* Sleeping releases the lock. Only the predecessor can advance next.
 * stop() wakes the worker on an error or serial fallback. */
static void await_turn(Worker *w)
{
    Pool *p = w->pool;
    while (!p->stopped && p->next != w->index)
        pthread_cond_wait(&w->turn,&p->lock);
}

/* Called with the lock held. At most width-1 earlier transactions are
 * outstanding. Wait only for the last one that can advance this nonce,
 * so intervening calls from other accounts can still run in parallel.
 * The prefix may advance again before we reacquire the lock. */
static void await_sender(Worker *w, const Felt *account)
{
    Pool *p = w->pool;
    size_t i;
    for (i = w->index; i > p->next; --i) {
        const BfTx *t = &p->inputs[i-1].tx;
        if (t->version && t->kind != BF_L1_HANDLER && BF_EQ(account,&t->sender)) {
            while (!p->stopped && p->next < i)
                pthread_cond_wait(&p->workers[i % p->width].turn,&p->lock);
            break;
        }
    }
}

static int read_parent(void *ctx, BfSpace space, const Felt *a, const Felt *key, Felt *v)
{
    Worker *w = ctx;
    Pool *p = w->pool;
    int ok;
    pthread_mutex_lock(&p->lock);
    /* A prediction only changes when we ask the parent. Even if we
     * wait here, ordered() still checks every read made before the stall. */
    if (!p->stopped && w->index != p->next) {
        if (space == BF_NONCE) {
            await_sender(w,a);
        } else if (p->hot) {
            unsigned long tag = bf_read_tag(space,a,key);
            BfHistory *entry = p->hot + tag % BF_HOT;
            if (entry->tag == tag && entry->left) {
                --entry->left;
                await_turn(w);
            }
        }
    }
    ok = !p->stopped && bf_overlay_read(p->state,space,a,key,v) == 1;
    pthread_mutex_unlock(&p->lock);
    return ok;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    Pool *p = ctx;
    int ok;
    pthread_mutex_lock(&p->lock);
    ok = !p->stopped && (p->classes ? bf_pinned_class(p->classes,hash,out) :
                          p->host->resolve(p->host->context,hash,out) == 1);
    pthread_mutex_unlock(&p->lock);
    return ok;
}

/* Lock held. No waiting worker may touch the shared bouncer after this. */
static void stop(Pool *p, BfStatus status)
{
    size_t i;
    p->stopped = 1;
    p->status = status;
    for (i = 0; i < p->width; ++i) pthread_cond_broadcast(&p->workers[i].turn);
}

/* Also validate early returns, e.g. an apparent nonce gap or a failure
 * inside a call that the committed prefix would never have reached. */
static BfTurn ordered(void *ctx, size_t validated)
{
    Worker *w = ctx;
    Pool *p = w->pool;
    BfTurn result = BF_RESTART;
    unsigned long tag = 0;
    pthread_mutex_lock(&p->lock);
    await_turn(w);
    if (!p->stopped) {
        w->ordered = 1;
        w->exec->weight = p->totals;
        result = bf_overlay_conflict(p->state,w->state,validated,p->hot ? &tag : NULL);
        if (tag) {
            BfHistory *entry = p->hot + tag % BF_HOT;
            entry->tag = tag;
            entry->left = BF_DELAYS;
        }
        w->stale = result == BF_RESTART;
        if (result != BF_CURRENT) ++p->retries;
    }
    pthread_mutex_unlock(&p->lock);
    return result;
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
    if (e->scratch && e->scratch->full)
        e->scratch->full(ctx,p->next,e->frames,r->ncalls,e->accesses,e->naccess);
    if (r->status == BF_REVERTED && p->revert) p->revert(ctx,p->next,bf_failure(e));
}

static void *run(void *ctx)
{
    Worker *w = ctx;
    Pool *p = w->pool;
    BfReceipt r;
    BfStatus s;
    int stopped;
    BfHashWindow window;
    window.count = 0;
    for (; w->index < p->count; w->index += p->width) {
        const BfInput *input = p->inputs + w->index;
        bf_overlay_clear(w->state);
        w->ordered = w->stale = 0;
        w->exec->before_transfer = ordered;
        s = bf_candidate_next(w->exec,input,p->count-w->index,p->width,&window,&r);
        if (!w->ordered) ordered(w,0);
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
                if (p->retries >= p->width && 2*p->retries >= p->next) {
                    stop(p,BF_INCLUDED);
                } else {
                    /* The next publisher and a later nonce reader can
                     * both be waiting for this prefix. */
                    pthread_cond_broadcast(&p->workers[p->next % p->width].turn);
                }
            }
        }
        stopped = p->stopped;
        pthread_mutex_unlock(&p->lock);
        if (stopped) break;
    }
    return NULL;
}

/* A session has a single dispatcher and one consumer per lane. The
 * dispatcher publishes a pointer into its own stack, then waits for
 * NULL before reclaiming that stack or freeing the per-block overlay.
 * Only the lane mutex protects this exchange. Never hold it during
 * execution, callbacks or while acquiring the ordered-commit lock. */
typedef struct BfLane {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    Worker *job;
    int quit;
} BfLane;

static void *serve(void *ctx)
{
    BfLane *l = ctx;
    pthread_mutex_lock(&l->lock);
    for (;;) {
        Worker *job;
        while (!l->job && !l->quit) pthread_cond_wait(&l->changed,&l->lock);
        if (l->quit) break;
        job = l->job;
        pthread_mutex_unlock(&l->lock);
        run(job);
        pthread_mutex_lock(&l->lock);
        l->job = NULL;
        pthread_cond_signal(&l->changed);
    }
    pthread_mutex_unlock(&l->lock);
    return NULL;
}

static BfLane *new_lane(void)
{
    BfLane *l = calloc(1,sizeof *l);
    if (!l) return NULL;
    if (pthread_mutex_init(&l->lock,NULL)) goto fail;
    if (pthread_cond_init(&l->changed,NULL)) goto mutex;
    if (pthread_create(&l->thread,NULL,serve,l)) goto cond;
    return l;
cond:
    pthread_cond_destroy(&l->changed);
mutex:
    pthread_mutex_destroy(&l->lock);
fail:
    free(l);
    return NULL;
}

static void submit(BfLane *l, Worker *job)
{
    pthread_mutex_lock(&l->lock);
    l->job = job;
    pthread_cond_signal(&l->changed);
    pthread_mutex_unlock(&l->lock);
}

static void complete(BfLane *l)
{
    pthread_mutex_lock(&l->lock);
    while (l->job) pthread_cond_wait(&l->changed,&l->lock);
    pthread_mutex_unlock(&l->lock);
}

static void close_lane(BfLane *l)
{
    if (!l) return;
    pthread_mutex_lock(&l->lock);
    l->quit = 1;
    pthread_cond_signal(&l->changed);
    pthread_mutex_unlock(&l->lock);
    pthread_join(l->thread,NULL);
    pthread_cond_destroy(&l->changed);
    pthread_mutex_destroy(&l->lock);
    free(l);
}

/* The retry threshold was crossed. All other workers have joined. Reuse
 * the caller's warmed executor on the ordinary serial state, keeping the
 * same bouncer, outer savepoints and absolute receipt indices. */
static void finish_serial(Pool *p)
{
    BfExecutor *e = p->workers[0].exec;
    BfReceipt r;
    BfStatus s;
    BfHashWindow window;
    window.count = 0;
    e->before_transfer = NULL;
    e->state = p->state;
    e->resolve = p->classes ? bf_pinned_class : p->host->resolve;
    e->ctx = p->classes ? p->classes : p->host->context;
    e->weight = p->totals;
    for (; p->next < p->count; ++p->next) {
        s = bf_candidate_next(e,p->inputs+p->next,p->count-p->next,1,&window,&r);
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
    Pool pool;
    Worker slots[BF_MAX_WORKERS];
    size_t i, initialized = 0, started = 1;
    memset(&pool,0,sizeof pool);
    memset(slots,0,sizeof slots);
    pool.width = stats->workers;
    pool.hot = options->hot;
    pool.count = count;
    pool.host = host;
    if (options->scratch) pool.classes = &options->classes;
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
        w->state = bf_state_take(options->scratch ? &options->scratch[i].overlay : NULL,read_parent,w);
        w->exec = bf_create_cached(BF_ABI_VERSION,engine,w->state,resolve,&pool,block,limits,
                                    options->scratch ? options->scratch+i : NULL);
        if (!w->exec) goto done;
        if (!options->scratch) w->exec->grow = engine;
        w->exec->turn = w;
        /* Start every missing thread before any job can see this block.
         * On partial startup the initialized lanes stay idle and reusable. */
        if (options->scratch && i && !options->scratch[i].lane) {
            options->scratch[i].lane = new_lane();
            if (!options->scratch[i].lane) goto done;
        }
    }
    if (!bf_state_begin(state) || !bf_bouncer_begin(limits->bouncer)) goto done;
    /* The caller owns index zero. No receipt can escape a partial startup. */
    pool.status = BF_INCLUDED;
    for (; started < pool.width; ++started) {
        Worker *w = slots+started;
        if (options->scratch) submit(options->scratch[started].lane,w);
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
        if (options->scratch) complete(options->scratch[i].lane);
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
        bf_state_release(options->scratch ? &options->scratch[i].overlay : NULL,slots[i].state);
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
                         BfSession *session, BfVisit capture)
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
    options.hot = session ? session->hot : NULL;
    return bf_run_block(engine,host,block,old_hash,config,inputs,count,out,
                        workers <= 1 ? bf_serial : parallel,&options,capture);
}

BfStatus bf_run_parallel_with_reverts(const CvmEngine *engine, const BfHost *host,
                                      const BfBlock *block, const Felt *old_hash,
                                      const BfBouncerConfig *config,
                                      const BfInput *inputs, size_t count, size_t workers,
                                      BfParallelStats *stats, BfRevertSink revert, BfSummary *out)
{
    return dispatch(engine,host,block,old_hash,config,inputs,count,workers,stats,revert,out,NULL,NULL);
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
    if (!s || s->busy) return;
    for (i = 0; i < BF_MAX_WORKERS; ++i) {
        close_lane(s->scratch[i].lane);
        bf_destroy(s->scratch[i].idle);
        bf_state_destroy(s->scratch[i].overlay);
    }
    bf_state_destroy(s->scratch[0].block);
    bf_bouncer_destroy(s->scratch[0].bouncer);
    free(s);
}

BfStatus bf_session_run(BfSession *s, const BfHost *host,
                        const BfBlock *block, const Felt *old_hash,
                        const BfBouncerConfig *config,
                        const BfInput *inputs, size_t count, size_t workers,
                        BfParallelStats *stats, BfRevertSink revert, BfSummary *out)
{
    return bf_session_run_capture(s,host,block,old_hash,config,inputs,count,workers,
                                  stats,revert,NULL,out);
}

BfStatus bf_session_run_capture(BfSession *s, const BfHost *host,
                                const BfBlock *block, const Felt *old_hash,
                                const BfBouncerConfig *config,
                                const BfInput *inputs, size_t count, size_t workers,
                                BfParallelStats *stats, BfRevertSink revert,
                                BfVisit capture, BfSummary *out)
{
    return bf_session_run_full(s,host,block,old_hash,config,inputs,count,workers,
                               stats,revert,capture,NULL,out);
}

BfStatus bf_session_run_full(BfSession *s, const BfHost *host,
                             const BfBlock *block, const Felt *old_hash,
                             const BfBouncerConfig *config,
                             const BfInput *inputs, size_t count, size_t workers,
                             BfParallelStats *stats, BfRevertSink revert,
                             BfVisit capture, BfFullSink full, BfSummary *out)
{
    BfStatus status;
    size_t i;
    if (!s || s->busy) return BF_INVALID;
    if (full && workers <= BF_MAX_WORKERS)
        for (i = 0; i < workers; ++i) s->scratch[i].full = full;
    s->busy = 1;
    status = dispatch(s->engine,host,block,old_hash,config,inputs,count,workers,
                      stats,revert,out,s,capture);
    if (full && workers <= BF_MAX_WORKERS)
        for (i = 0; i < workers; ++i) s->scratch[i].full = NULL;
    s->busy = 0;
    return status;
}
