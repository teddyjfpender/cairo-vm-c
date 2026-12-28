/* Test-only pthread adapter. Only the owner creates and joins helpers. */
#include <pthread.h>
#include <errno.h>
#include <stdlib.h>

static int starts, joins, fail_at;

void fail_start(int n) { starts = joins = 0; fail_at = n; }
int thread_starts(void) { return starts; }
int thread_joins(void) { return joins; }

static int start_thread(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
    if (++starts == fail_at) return EAGAIN;
    return pthread_create(t,a,fn,arg);
}

static int join_thread(pthread_t t, void **result)
{
    ++joins;
    return pthread_join(t,result);
}

/* Install this hook only while all helpers are absent. Real sessions
 * use the ordinary pthread condition variable. */
static int (*wait_hook)(pthread_cond_t *, pthread_mutex_t *);
static int test_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
    return wait_hook ? wait_hook(c,m) : pthread_cond_wait(c,m);
}

#define pthread_cond_wait test_wait
#define pthread_create start_thread
#define pthread_join join_thread
#include "parallel.c"

/* Force a spurious wakeup, then advance or cancel under the lock. */
static Worker *waiting;
static pthread_cond_t *expected;
static size_t resume;
static BfSpace space;
static BfStatus reason;
static int wakes, cancel;
static const Felt address = {{7,0,0,0}}, changed = {{41,0,0,0}};

static int wake(pthread_cond_t *c, pthread_mutex_t *m)
{
    Pool *p = waiting->pool;
    if (c != expected || m != &p->lock || ++wakes > 2) abort();
    if (wakes == 1) return 0;
    if (cancel) stop(p,reason);
    else {
        if (!bf_state_set(p->state,space,&address,NULL,&changed)) abort();
        p->next = resume;
    }
    return 0;
}

/* Slot three reads a nonce during the second window. It shares slot
 * one's condition variable until transaction four has committed. */
static void nonce_waits(void)
{
    BfInput inputs[8];
    Worker slots[4], *w = slots+3;
    Pool pool;
    Felt v;
    size_t i;
    memset(&pool,0,sizeof pool);
    memset(inputs,0,sizeof inputs);
    memset(slots,0,sizeof slots);
    pool.width = 4;
    pool.workers = slots;
    pool.inputs = inputs;
    pool.count = 8;
    pool.state = bf_state_create(NULL,NULL);
    if (!pool.state || pthread_mutex_init(&pool.lock,NULL)) abort();
    for (i = 0; i < pool.width; ++i)
        if (pthread_cond_init(&slots[i].turn,NULL)) abort();
    w->pool = &pool;
    w->index = 7;
    waiting = w;
    space = BF_NONCE;
    inputs[4].tx.kind = BF_INVOKE;
    inputs[4].tx.version = 3;
    inputs[4].tx.sender = address;
    inputs[7].tx = inputs[4].tx;
    inputs[5].tx = inputs[4].tx;
    inputs[5].tx.version = 0;
    inputs[6].tx = inputs[4].tx;
    inputs[6].tx.kind = BF_L1_HANDLER;
    /* A late wakeup has already passed the requested prefix. */
    pool.next = 4;
    resume = 6;
    expected = &slots[1].turn;
    wakes = cancel = 0;
    if (!read_parent(w,space,&address,NULL,&v) || !BF_EQ(&v,&changed) ||
        wakes != 2 || w->ordered) abort();
    /* All earlier updates from this sender have committed. */
    wakes = 0;
    if (!read_parent(w,space,&address,NULL,&v) || wakes) abort();
    /* Wait for the most recent matching account, then fall back to serial. */
    pool.next = 4;
    inputs[6].tx.kind = BF_INVOKE;
    expected = &slots[3].turn;
    cancel = 1;
    reason = BF_INCLUDED;
    v = address;
    if (read_parent(w,space,&address,NULL,&v) || wakes != 2 ||
        !pool.stopped || pool.status != BF_INCLUDED || !BF_EQ(&v,&address)) abort();
    waiting = NULL;
    expected = NULL;
    bf_state_destroy(pool.state);
    for (i = 0; i < pool.width; ++i) pthread_cond_destroy(&slots[i].turn);
    pthread_mutex_destroy(&pool.lock);
}

int test_delays(void)
{
    BfHistory hot[BF_HOT];
    unsigned long tag = bf_read_tag(BF_CLASS_HASH,&address,NULL);
    BfHistory *slot = &hot[tag % BF_HOT];
    Pool pool;
    Worker w;
    Felt v;
    memset(hot,0,sizeof hot);
    memset(&pool,0,sizeof pool);
    memset(&w,0,sizeof w);
    if (pthread_mutex_init(&pool.lock,NULL) || pthread_cond_init(&w.turn,NULL)) abort();
    pool.state = bf_state_create(NULL,NULL);
    if (!pool.state || !tag) abort();
    pool.hot = hot;
    pool.workers = waiting = &w;
    pool.width = 1;
    w.pool = &pool;
    w.index = 1;
    wait_hook = wake;
    expected = &w.turn;
    space = BF_CLASS_HASH;
    resume = 1;
    /* Same bucket, other tag. Read immediately. */
    slot->tag = tag ^ BF_HOT;
    slot->left = 1;
    if (!read_parent(&w,BF_CLASS_HASH,&address,NULL,&v) || !BF_ZERO(&v) ||
        wakes || !slot->left) abort();
    slot->tag = tag;
    if (!read_parent(&w,BF_CLASS_HASH,&address,NULL,&v) || !BF_EQ(&v,&changed) ||
        wakes != 2 || slot->left || w.ordered) abort();
    /* Expiration, the head transaction and cancellation. */
    wakes = 0;
    pool.next = 0;
    if (!read_parent(&w,BF_CLASS_HASH,&address,NULL,&v) || wakes) abort();
    slot->left = 1;
    pool.next = 1;
    if (!read_parent(&w,BF_CLASS_HASH,&address,NULL,&v) || wakes || !slot->left) abort();
    pool.next = 0;
    cancel = 1;
    reason = BF_LOCAL;
    v = address;
    if (read_parent(&w,BF_CLASS_HASH,&address,NULL,&v) || !BF_EQ(&v,&address) ||
        !pool.stopped || pool.status != BF_LOCAL || wakes != 2 || w.ordered) abort();
    nonce_waits();
    wait_hook = NULL;
    bf_state_destroy(pool.state);
    pthread_cond_destroy(&w.turn);
    pthread_mutex_destroy(&pool.lock);
    return 1;
}
