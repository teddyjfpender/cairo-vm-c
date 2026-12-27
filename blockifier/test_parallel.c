/* Serial/parallel differential tests with the same Cairo classes as
 * test_calls.c, plus an exhaustive check of the overlay validator. */
#define _POSIX_C_SOURCE 200809L
#include "parallel.h"
#include "parallel_internal.h"
#include "read_class.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"test_parallel.c:%d: %s\n",__LINE__,#x); exit(1); \
} } while (0)

enum { ACCOUNTS = 16, ACCOUNT = 100, TOKEN = 200, PLAY = 300, SEQUENCER = 400 };
#define FUNDS 1000000000000000UL

static Felt number(unsigned long n)
{
    Felt f = {{0,0,0,0}};
    f.limb[0] = n;
    return f;
}

static int same(const Felt *x, const Felt *y) { return !memcmp(x,y,sizeof *x); }

/* A chronological byte stream of all outputs, with pointer contents
 * instead of addresses. The benchmark disables this copy on both sides. */
typedef struct {
    unsigned char *bytes;
    size_t len, cap, receipts, exports, reverted, diagnostics;
    unsigned long fees, paid;
} Trace;
typedef struct {
    CvmEngine *engine;
    BfSession *session;
    CvmClass *account, *play;
    BfBlock block;
    BfHost host;
    BfBouncerConfig config;
    Felt selector, password, old_hash, balance[ACCOUNTS], sequencer_key;
    unsigned long bad_slot, resolves;
    int bad_class, bad_export, timing;
    Trace *trace;
    const BfInput *inputs;
} World;

static void append(Trace *t, const void *x, size_t n)
{
    if (!n) return;
    if (t->len+n > t->cap) {
        t->cap = 2*(t->len+n);
        t->bytes = realloc(t->bytes,t->cap);
        CHECK(t->bytes);
    }
    memcpy(t->bytes+t->len,x,n);
    t->len += n;
}

#define SAVE(x) append(t,&(x),sizeof(x))
#define WORDS(p,n) append(t,(p),(n)*sizeof(Felt))

static void receipt(void *ctx, size_t index, const BfReceipt *r)
{
    World *w = ctx;
    Trace *t = w->trace;
    size_t i;
    CHECK(index == t->receipts++);
    if (w->inputs) {
        Felt hash;
        CHECK(bf_tx_hash(&hash,&w->inputs[index].tx,&w->block.chain_id) && same(&hash,&r->hash));
    }
    CHECK(r->status == BF_INCLUDED || r->status == BF_REVERTED);
    CHECK(r->ncalls && r->calls[r->ncalls-1].phase == BF_TRANSFER);
    t->fees += r->bill.fee.limb[0];
    t->reverted += r->status == BF_REVERTED;
    if (w->timing) return;
    SAVE(index); SAVE(r->status); SAVE(r->phase); SAVE(r->fee_status); SAVE(r->vm_error);
    SAVE(r->hash); SAVE(r->bill); SAVE(r->usage.kind);
    /* The rest of usage is all unsigned longs. Skip padding after kind. */
    append(t,&r->usage.calldata,sizeof(r->usage)-offsetof(BfUsage,calldata));
    SAVE(r->steps); SAVE(r->syscalls); SAVE(r->primitives);
    SAVE(r->nvisited); append(t,r->visited,r->nvisited*sizeof *r->visited);
    SAVE(r->ncalls); SAVE(r->nevents); SAVE(r->nmessages);
    for (i = 0; i < r->ncalls; ++i) {
        const BfCall *c = r->calls+i;
        SAVE(c->caller); SAVE(c->contract); SAVE(c->selector); SAVE(c->class_hash);
        SAVE(c->kind); SAVE(c->gas); SAVE(c->gas_left); SAVE(c->parent); SAVE(c->steps);
        SAVE(c->phase); SAVE(c->failed); SAVE(c->delegate); SAVE(c->sierra);
        SAVE(c->count); WORDS(c->result,c->count);
    }
    for (i = 0; i < r->nevents; ++i) {
        const BfEvent *v = r->events+i;
        SAVE(v->contract); SAVE(v->call); SAVE(v->nkeys); SAVE(v->ndata);
        WORDS(v->keys,v->nkeys); WORDS(v->data,v->ndata);
    }
    for (i = 0; i < r->nmessages; ++i) {
        const BfMessage *m = r->messages+i;
        SAVE(m->from); SAVE(m->to); SAVE(m->call); SAVE(m->count);
        WORDS(m->payload,m->count);
    }
}

static void revert(void *ctx, size_t index, const BfFailure *f)
{
    World *w = ctx;
    Trace *t = w->trace;
    CHECK(index+1 == t->receipts && ++t->diagnostics == t->reverted);
    CHECK(f && f->status == CVM_PANICKED);
    CHECK(f->text && f->length && strlen(f->text) == f->length);
    SAVE(index); SAVE(f->phase); SAVE(f->status); SAVE(f->first_call); SAVE(f->length);
    append(t,f->text,f->length);
}

static int leaf(World *w, int stream, BfSpace space, const Felt *a, const Felt *k,
                const Felt *before, const Felt *after)
{
    Trace *t = w->trace;
    if (w->bad_export) return 0;
    ++t->exports;
    if (stream == 1 && space == BF_STORAGE && same(a,&w->block.strk) &&
        same(k,&w->sequencer_key)) t->paid = after->limb[0];
    if (!w->timing) {
        SAVE(stream); SAVE(space); SAVE(*a); if (k) SAVE(*k);
        SAVE(*before); SAVE(*after);
    }
    return 1;
}

#define EXPORT(name,n) \
static int name(void *ctx, BfSpace space, const Felt *a, const Felt *k, \
                const Felt *before, const Felt *after) \
{ return leaf(ctx,n,space,a,k,before,after); }
EXPORT(reads,0)
EXPORT(diff,1)
EXPORT(compressed,2)

static int parent(void *ctx, BfSpace space, const Felt *a, const Felt *k, Felt *out)
{
    World *w = ctx;
    unsigned long id = a->limb[0];
    size_t i;
    *out = number(0);
    if (space == BF_STORAGE) {
        if (id == PLAY && w->bad_slot && k->limb[0] == w->bad_slot) return 0;
        if (id == TOKEN)
            for (i = 0; i < ACCOUNTS; ++i)
                if (same(k,w->balance+i)) *out = number(FUNDS);
    } else if (space == BF_CLASS_HASH) {
        if (id == PLAY) *out = number(PLAY);
        if (id == TOKEN || (id >= ACCOUNT && id < ACCOUNT+ACCOUNTS))
            *out = number(ACCOUNT);
    } else if (space == BF_COMPILED_HASH) *out = number(id+1);
    return 1;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    World *w = ctx;
    ++w->resolves;
    if (w->bad_class && hash->limb[0] == PLAY) return 0;
    CHECK(hash->limb[0] == ACCOUNT || hash->limb[0] == PLAY);
    memset(out,0,sizeof *out);
    out->image = hash->limb[0] == ACCOUNT ? w->account : w->play;
    out->sierra = 1;
    out->compiled_hash = *hash;
    /* Fixed test costs. Exercise charging and de-duplication. */
    out->hash_resources.steps = hash->limb[0];
    return 1;
}

static CvmClass *load(CvmEngine *engine, const char *path)
{
    const char *why;
    FILE *f = fopen(path,"r");
    CvmClass *image;
    CHECK(f);
    image = read_class(f,engine,&why);
    fclose(f);
    CHECK(image);
    return image;
}

static void setup(World *w)
{
    size_t i;
    BfBlock *b = &w->block;
    memset(w,0,sizeof *w);
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&w->engine));
    w->account = load(w->engine,"build/account.class");
    w->play = load(w->engine,"build/play.class");
    bf_bouncer_defaults(&w->config);
    b->strk = b->eth = number(TOKEN);
    b->sequencer = number(SEQUENCER);
    b->strk_prices.l1 = b->strk_prices.data = b->strk_prices.l2 = number(1);
    b->eth_prices = b->strk_prices;
    b->chain_id = number(1);
    b->blob = 1;
    b->number = 100;
    strcpy(b->version,"0.14.4");
    w->old_hash = number(99);
    CHECK(bf_selector(&w->selector,"play"));
    CHECK(felt_parse(&w->password,"0x50415353574f5244"));
    CHECK(bf_balance_key(&w->sequencer_key,&b->sequencer));
    for (i = 0; i < ACCOUNTS; ++i) {
        Felt owner = number(ACCOUNT+i);
        CHECK(bf_balance_key(w->balance+i,&owner));
    }
    w->host.context = w;
    w->host.read = parent;
    w->host.resolve = resolve;
    w->host.receipt = receipt;
    w->host.diff = diff;
    w->host.compressed = compressed;
    w->host.os_reads = reads;
}

enum { SINGLE, INDEPENDENT, SHARED, HEAVY, PAIRS };
typedef Felt Args[32];
static void prepare(World *w, BfInput *inputs, Args *args, size_t count, int mode)
{
    /* Adjacent and interleaved nonce chains. */
    static const unsigned pairs[] = {0,0,1,2,3,1,2,3,4,4,5,5};
    size_t i, next[ACCOUNTS];
    memset(next,0,sizeof next);
    memset(inputs,0,count*sizeof *inputs);
    for (i = 0; i < count; ++i) {
        BfTx *tx = &inputs[i].tx;
        size_t owner = mode == SINGLE ? 0 : mode == SHARED ? i/2%3 : i%ACCOUNTS;
        size_t key = mode == SHARED ? 155 : 155+i;
        Felt *v = args[i];
        size_t n = 5;
        if (mode == PAIRS) owner = pairs[i % (sizeof pairs/sizeof *pairs)];
        v[0] = number(1); v[1] = number(PLAY); v[2] = w->selector;
#define PUT(x) v[n++] = number(x)
        PUT(1); PUT(key);                         /* read */
        PUT(2); PUT(key); PUT(771+i);             /* write */
        PUT(3); PUT(2); PUT(1);                   /* event */
        PUT(4); PUT(0xe7); PUT(2);                /* message */
        if (mode == HEAVY) {
            PUT(20); PUT(192); PUT(4); PUT(2); PUT(2); /* builtin loop */
        }
        if (i%5 == 4) { PUT(0); PUT(55); }        /* paid panic */
#undef PUT
        v[3] = number(n-4); v[4] = number(n-5);
        tx->kind = BF_INVOKE;
        tx->version = 3;
        tx->sender = number(ACCOUNT+owner);
        tx->nonce = number(next[owner]++);
        tx->signature = &w->password;
        tx->signature_len = 1;
        tx->calldata = v;
        tx->calldata_len = n;
        tx->bounds.l1 = tx->bounds.data = 1000000;
        tx->bounds.l2 = 900000000;
        tx->max_prices = w->block.strk_prices;
    }
}

static BfStatus run(World *w, BfInput *inputs, size_t count, size_t workers,
                    Trace *trace, BfParallelStats *stats, BfSummary *summary)
{
    BfRevertSink sink = w->timing ? NULL : revert;
    w->trace = trace;
    if (workers && w->session)
        return bf_session_run(w->session,&w->host,&w->block,&w->old_hash,&w->config,
                              inputs,count,workers,stats,sink,summary);
    if (workers)
        return bf_run_parallel_with_reverts(w->engine,&w->host,&w->block,&w->old_hash,
                                            &w->config,inputs,count,workers,stats,sink,summary);
    return bf_run_candidate_with_reverts(w->engine,&w->host,&w->block,&w->old_hash,
                                         &w->config,inputs,count,sink,summary);
}

static BfParallelStats compare(World *w, BfInput *inputs, size_t n, size_t workers,
                               BfStatus status, size_t index)
{
    Trace a, b;
    BfSummary x, y;
    BfParallelStats stats;
    BfStatus s;
    memset(&a,0,sizeof a);
    memset(&b,0,sizeof b);
    w->resolves = 0;
    s = run(w,inputs,n,0,&a,NULL,&x);
    if (s != status || x.index != index)
        fprintf(stderr,"serial status %d index %lu\n",s,(unsigned long)x.index);
    CHECK(s == status && x.index == index);
    /* The 24-transaction fixtures only need two immutable images.
     * Count the uncached serial calls as well as the session callbacks. */
    if (w->session && n == 24 && status == BF_INCLUDED)
        CHECK(w->resolves == 140);
    w->resolves = 0;
    CHECK(run(w,inputs,n,workers,&b,&stats,&y) == status);
    if (w->session && n == 24 && status == BF_INCLUDED)
        CHECK(w->resolves == 2);
    CHECK(!memcmp(&x,&y,sizeof x));
    CHECK(a.len == b.len && (!a.len || !memcmp(a.bytes,b.bytes,a.len)));
    CHECK(a.receipts == index && b.receipts == index);
    CHECK(a.diagnostics == a.reverted && b.diagnostics == b.reverted);
    if (status == BF_INCLUDED) {
        CHECK(a.reverted == n/5 && a.paid == a.fees && (!n || a.paid));
        CHECK(a.exports && a.exports == b.exports);
    } else CHECK(!a.exports && !b.exports);
    free(a.bytes);
    free(b.bytes);
    return stats;
}

/* Four workers may issue stale reads. A successful capture must be the
 * serial stream and must precede alias allocation and final callbacks. */
static int capture(void *ctx, BfSpace space, const Felt *a, const Felt *k,
                   const Felt *before, const Felt *after)
{
    World *w = ctx;
    CHECK(w->trace->receipts == 12);
    CHECK(same(before,after));
    CHECK(space != BF_STORAGE || a->limb[0] != 2);
    return leaf(w,4,space,a,k,before,after);
}

static void captures(World *w)
{
    BfInput inputs[12];
    Args args[12];
    Trace a, b, fail;
    BfSummary summary;
    size_t width;
    memset(&a,0,sizeof a);
    memset(&b,0,sizeof b);
    prepare(w,inputs,args,12,SHARED);
    for (width = 1; width <= 4; width *= 4) {
        w->trace = width == 1 ? &a : &b;
        CHECK(bf_session_run_capture(w->session,&w->host,&w->block,&w->old_hash,
                                     &w->config,inputs,12,width,NULL,revert,capture,
                                     &summary) == BF_INCLUDED);
    }
    CHECK(a.len && a.len == b.len && !memcmp(a.bytes,b.bytes,a.len));
    free(a.bytes);
    free(b.bytes);
    memset(&fail,0,sizeof fail);
    w->trace = &fail;
    w->bad_export = 1;
    CHECK(bf_session_run_capture(w->session,&w->host,&w->block,&w->old_hash,
                                 &w->config,inputs,12,4,NULL,revert,capture,
                                 &summary) == BF_LOCAL);
    CHECK(summary.index == 12 && !fail.exports);
    w->bad_export = 0;
    free(fail.bytes);
}

/* Identical low limbs with different high limbs must collide without
 * aliasing. Failed resolution leaves no hit and does not evict the
 * previous positive entry. Each candidate starts with an empty cache. */
static void class_slots(World *w)
{
    BfClassCache cache;
    BfClass c;
    Felt a = number(PLAY), b = a;
    b.limb[3] = 1;
    cache.used = 0;
    cache.host = &w->host;
    w->resolves = 0;
    CHECK(bf_pinned_class(&cache,&a,&c) && same(&a,&c.compiled_hash));
    w->bad_class = 1;
    CHECK(!bf_pinned_class(&cache,&b,&c));
    CHECK(!bf_pinned_class(&cache,&b,&c));
    CHECK(bf_pinned_class(&cache,&a,&c) && same(&a,&c.compiled_hash));
    CHECK(w->resolves == 3);
    w->bad_class = 0;
    CHECK(bf_pinned_class(&cache,&b,&c) && same(&b,&c.compiled_hash));
    CHECK(bf_pinned_class(&cache,&b,&c) && same(&b,&c.compiled_hash));
    CHECK(bf_pinned_class(&cache,&a,&c) && same(&a,&c.compiled_hash));
    CHECK(w->resolves == 5);
}

static void candidates(World *w)
{
    BfInput inputs[24];
    Args args[24];
    BfParallelStats stats;
    BfSummary summary;
    Trace trace;
    size_t width;
    CHECK(bf_run_parallel(NULL,NULL,NULL,NULL,NULL,NULL,0,0,NULL,&summary) == BF_INVALID);
    CHECK(run(w,NULL,0,BF_MAX_WORKERS+1,&trace,NULL,&summary) == BF_INVALID);
    CHECK(run(w,inputs,(size_t)-1,2,&trace,NULL,&summary) == BF_INVALID);
    compare(w,NULL,0,4,BF_INCLUDED,0);
    prepare(w,inputs,args,24,SINGLE);
    stats = compare(w,inputs,24,4,BF_INCLUDED,24);
    CHECK(stats.workers == 1 && !stats.retries);
    prepare(w,inputs,args,24,INDEPENDENT);
    for (width = 1; width <= 4; ++width) {
        stats = compare(w,inputs,24,width,BF_INCLUDED,24);
        CHECK(stats.workers == width && !stats.retries);
    }
    stats = compare(w,inputs,2,8,BF_INCLUDED,2);
    CHECK(stats.workers == 2);
    w->bad_slot = 161;
    compare(w,inputs,24,4,BF_LOCAL,6);
    inputs[4].tx.nonce = number(1);
    compare(w,inputs,24,4,BF_REJECTED,4); /* Later host fault cannot win. */
    inputs[4].tx.nonce = number(0);
    w->bad_slot = 0;
    w->bad_class = 1;
    compare(w,inputs,24,4,BF_LOCAL,0);
    w->bad_class = 0;
    w->bad_export = 1;
    compare(w,inputs,24,4,BF_LOCAL,24);
    w->bad_export = 0;
    /* Only the nonce and fee balance depend on the previous transaction
     * of a pair. Neither should cause a speculative restart. */
    prepare(w,inputs,args,24,PAIRS);
    for (width = 2; width <= 5; ++width) {
        stats = compare(w,inputs,24,width,BF_INCLUDED,24);
        CHECK(stats.workers == width && !stats.retries);
    }
    inputs[1].tx.nonce = number(0);
    compare(w,inputs,24,4,BF_REJECTED,1);
    prepare(w,inputs,args,24,SHARED);
    for (width = 2; width <= 5; ++width)
        compare(w,inputs,24,width,BF_INCLUDED,24);
    w->config.capacity.n_txs = 7;
    compare(w,inputs,24,4,BF_FULL,7);
    bf_bouncer_defaults(&w->config);
    inputs[5].tx.nonce = number(0);
    compare(w,inputs,24,4,BF_REJECTED,5);
}

/* The same block with nothing kept: a new executor, worker and hash cache for each
 * transaction, no session and no pinned class. The first failure ends it. */
static BfStatus plain(World *w, const BfInput *inputs, size_t count, Trace *trace, BfSummary *out)
{
    BfState *s = bf_state_create(parent,w);
    BfBouncer *b = bf_bouncer_create(&w->config);
    BfLimits l;
    BfStatus status = BF_INCLUDED;
    size_t i;
    memset(out,0,sizeof *out);
    w->trace = trace;
    CHECK(s && b && bf_state_preprocess(s,w->block.number,&w->old_hash));
    bf_limits(&l);
    l.bouncer = b;
    CHECK(bf_state_begin(s) && bf_bouncer_begin(b));
    for (i = 0; i < count; ++i) {
        BfReceipt r;
        BfWeight one;
        BfExecutor *e = bf_create(BF_ABI_VERSION,w->engine,s,resolve,w,&w->block,&l);
        CHECK(e);
        status = bf_execute(e,inputs+i,BF_CANDIDATE,&r);
        if (status == BF_INCLUDED || status == BF_REVERTED) {
            receipt(w,i,&r);
            if (status == BF_REVERTED) revert(w,i,bf_failure(e));
            one = bf_weight(e);
            out->totals.transactions += one.transactions;
            out->totals.events += one.events;
            out->totals.message_words += one.message_words;
            out->totals.steps += one.steps;
            out->totals.gas.l1 += one.gas.l1;
            out->totals.gas.l2 += one.gas.l2;
            out->totals.gas.data += one.gas.data;
            status = BF_INCLUDED;
        }
        bf_destroy(e);
        if (status != BF_INCLUDED) break;
    }
    out->index = i;
    if (status == BF_INCLUDED) {
        CHECK(bf_state_commit(s) && bf_bouncer_commit(b) && bf_bouncer_finalize(b,s));
        CHECK(bf_state_os_reads(s,reads,w) && bf_state_diff(s,0,diff,w));
        CHECK(bf_state_compressed_diff(s,compressed,w));
        out->weights = bf_bouncer_weights(b);
    } else memset(&out->totals,0,sizeof out->totals);
    bf_state_destroy(s);
    bf_bouncer_destroy(b);
    return status;
}

/* One warm session over many small blocks. From one to the next the version and the
 * prices change, fee policies share some resources and are replaced in place, and an
 * input can be malformed. Each block must end as the one above that keeps nothing. */
static void uncached(World *w)
{
    static const char *const versions[] = {"0.14.4","0.14.5"};
    enum { N = 6 };
    BfInput inputs[N];
    Args args[N];
    BfBlock saved = w->block;
    BfSummary x, y;
    BfParallelStats stats;
    Trace a, b;
    unsigned long d = 88172645463325252UL, ended[8] = {0}, forks = 0, unknown = 0;
    size_t round, i;
    int last = 0;
#define DRAW(n) (d ^= d<<13, d ^= d>>7, d ^= d<<17, (d>>11)%(n))
    memset(args,0,sizeof args);
    for (round = 0; round < 600; ++round) {
        size_t n = 1+DRAW(N), at = DRAW(n), workers = 1+DRAW(4);
        Felt odd = number(5);
        BfStatus s, t;
        int fork = (int)DRAW(2), good = 1;
        BfTx *tx;
        prepare(w,inputs,args,n,DRAW(2) ? SHARED : INDEPENDENT);
        w->inputs = inputs;
        strcpy(w->block.version,versions[fork]);
        w->block.strk_prices.l1 = number(1+DRAW(3));
        w->block.strk_prices.l2 = number(1+DRAW(3));
        w->block.strk_prices.data = number(1+DRAW(3));
        w->block.blob = (int)DRAW(2);
        for (i = 0; i < n; ++i) {
            tx = &inputs[i].tx;
            tx->tip = DRAW(3);
            tx->max_prices.l1 = number(3+DRAW(2));
            tx->max_prices.l2 = number(3+DRAW(2));
            tx->max_prices.data = number(3+DRAW(2));
            tx->bounds.data = 1000000+DRAW(2);
            args[i][6] = number(155+DRAW(4)); /* what the call reads */
        }
        tx = &inputs[at].tx;
        switch (DRAW(14)) {
        case 0: tx->version = 4; good = 0; break;
        case 1: args[at][6].limb[3] = ULONG_MAX; good = 0; break;
        case 2: tx->nonce = number(9); good = 0; break;
        case 3: tx->max_prices.l2 = number(0); good = 0; break;
        case 4: tx->bounds.l2 = 7; good = 0; break;
        case 5: tx->signature = NULL; good = 0; break;
        case 6: tx->signature = &odd; good = 0; break; /* validation panics */
        }
        bf_bouncer_defaults(&w->config);
        if (!DRAW(6)) w->config.capacity.n_txs = 1+DRAW(N);
        memset(&a,0,sizeof a);
        memset(&b,0,sizeof b);
        s = plain(w,inputs,n,&a,&x);
        t = run(w,inputs,n,workers,&b,&stats,&y);
        if (s != t || x.index != y.index)
            fprintf(stderr,"block %lu: plain %d at %lu, warm %d at %lu\n",(unsigned long)round,
                    s,(unsigned long)x.index,t,(unsigned long)y.index);
        CHECK(s == t && x.index == y.index && (good || s != BF_INCLUDED));
        CHECK(!memcmp(&x,&y,sizeof x) && a.len == b.len && (!a.len || !memcmp(a.bytes,b.bytes,a.len)));
        free(a.bytes);
        free(b.bytes);
        CHECK(s < 8);
        ++ended[s];
        forks += (unsigned long)(fork != last);
        last = fork;
        if (s == BF_INCLUDED) {
            /* The same block under the other version costs another amount. */
            strcpy(w->block.version,versions[!fork]);
            memset(&b,0,sizeof b);
            CHECK(run(w,inputs,n,workers,&b,&stats,&y) == BF_INCLUDED);
            CHECK(fork ? y.weights.sierra_gas < x.weights.sierra_gas :
                         y.weights.sierra_gas > x.weights.sierra_gas);
            free(b.bytes);
        }
        /* Between two good blocks, one whose version has no rules. */
        strcpy(w->block.version,DRAW(2) ? "0.14.6" : "0.14.3");
        memset(&b,0,sizeof b);
        w->resolves = 0;
        CHECK(run(w,inputs,n,workers,&b,&stats,&y) == BF_UNSUPPORTED);
        CHECK(!y.index && !y.weights.n_txs && !b.receipts && !b.exports && !w->resolves);
        ++unknown;
    }
#undef DRAW
    w->inputs = NULL;
    w->block = saved;
    bf_bouncer_defaults(&w->config);
    printf("%lu blocks of a warm session equal uncached ones: %lu included, %lu rejected, %lu full, "
           "%lu changes of version, %lu versions without rules\n",(unsigned long)round,
           ended[BF_INCLUDED],ended[BF_REJECTED],ended[BF_FULL],forks,unknown);
    CHECK(ended[BF_INCLUDED] > 100 && ended[BF_REJECTED] > 100 && ended[BF_FULL] > 10 && forks > 100);
}

/* Exhaust all shuffles of two prefix commits and two first touches, each
 * in order. A commit assigns either bit to each leaf. One touch is a blind
 * write, the other a reverted read. Use high limbs to expose partial-key
 * or partial-value comparisons. */
static int empty(void *ctx, BfSpace space, const Felt *a, const Felt *k, Felt *out)
{
    (void)ctx; (void)space; (void)a; (void)k;
    *out = number(0);
    return 1;
}

static int sample(void *ctx, BfSpace space, const Felt *a, const Felt *k, Felt *v)
{
    return bf_overlay_read(ctx,space,a,k,v);
}

/* Force publication at exactly the point between execute and fee transfer.
 * Unlike a race between threads this must take the suffix path every time. */
typedef struct {
    BfState *parent, *local;
    Felt key, address, updated;
    unsigned turns;
} Change;

static BfTurn change_after_execute(void *ctx, size_t validated)
{
    Change *c = ctx;
    BfTurn turn;
    CHECK(++c->turns == 1 && validated && validated < bf_overlay_size(c->local));
    CHECK(bf_state_set(c->parent,BF_STORAGE,&c->address,&c->key,&c->updated));
    turn = bf_overlay_check(c->parent,c->local,validated);
    CHECK(turn == BF_RETRY_EXECUTE);
    return turn;
}

static void suffix_retry(World *w, size_t index)
{
    Trace a, b;
    Change c;
    BfExecutor *e;
    BfLimits limits;
    BfInput inputs[5];
    Args args[5];
    BfReceipt r;
    BfStatus status;
    unsigned retry;
    memset(&a,0,sizeof a);
    memset(&b,0,sizeof b);
    prepare(w,inputs,args,5,INDEPENDENT);
    bf_limits(&limits);
    for (retry = 0; retry < 2; ++retry) {
        c.parent = bf_state_create(parent,w);
        c.local = bf_state_create(sample,c.parent);
        c.key = number(155+index);
        c.address = number(PLAY);
        c.updated = number(702);
        c.turns = 0;
        w->trace = retry ? &b : &a;
        e = bf_create(BF_ABI_VERSION,w->engine,c.local,resolve,w,&w->block,&limits);
        CHECK(e && c.parent && c.local);
        if (retry) {
            e->before_transfer = change_after_execute;
            e->turn = &c;
        } else CHECK(bf_state_set(c.parent,BF_STORAGE,&c.address,&c.key,&c.updated));
        status = bf_execute(e,inputs+index,BF_CANDIDATE,&r);
        CHECK(status == (index == 4 ? BF_REVERTED : BF_INCLUDED));
        CHECK(c.turns == retry && bf_overlay_current(c.parent,c.local));
        receipt(w,0,&r);
        if (status == BF_REVERTED) revert(w,0,bf_failure(e));
        else CHECK(!bf_failure(e));
        CHECK(bf_state_reads(c.local,reads,w) && bf_state_diff(c.local,0,diff,w));
        bf_destroy(e);
        bf_state_destroy(c.local);
        bf_state_destroy(c.parent);
    }
    CHECK(a.len == b.len && !memcmp(a.bytes,b.bytes,a.len));
    free(a.bytes);
    free(b.bytes);
}

/* Exercise reverse deletion after multiple table expansions, including
 * overwritten validation cells and reads from reverted nested calls. */
static void discard_suffix(void)
{
    BfState *local = bf_state_create(empty,NULL);
    Felt key, a = number(33), v = number(8), other = number(9), got;
    size_t i;
    CHECK(local && bf_state_begin(local));
    for (i = 0; i < 47; ++i) {
        key = number(i);
        CHECK(bf_state_set(local,BF_STORAGE,&a,&key,&v));
    }
    CHECK(bf_state_begin(local));
    for (i = 0; i < 1024; ++i) {
        key = number(i);
        CHECK(bf_state_set(local,BF_STORAGE,&a,&key,&other));
    }
    CHECK(!bf_overlay_discard_suffix(local,47));
    CHECK(bf_state_rollback(local));
    CHECK(bf_overlay_size(local) == 1024 && bf_overlay_discard_suffix(local,47));
    CHECK(bf_overlay_size(local) == 47 && !bf_overlay_discard_suffix(local,48));
    for (i = 0; i < 47; ++i) {
        key = number(i);
        CHECK(bf_state_get(local,BF_STORAGE,&a,&key,&got) && same(&v,&got));
    }
    CHECK(bf_overlay_size(local) == 47);
    CHECK(bf_state_rollback(local));
    CHECK(bf_overlay_discard_suffix(local,0));
    bf_state_destroy(local);
}

static Felt bit(BfSpace space, unsigned set)
{
    Felt f = number(0);
    f.limb[space == BF_DECLARED ? 0 : 3] = set;
    return f;
}

static void schedules(void)
{
    BfState *p = bf_state_create(empty,NULL), *s = bf_state_create(sample,p);
    BfSpace space[2];
    const Felt *keys[2];
    Felt a[2], k[2], value;
    unsigned x, y, first, last, i, j, step, seen, now, z;
    CHECK(p && s);
    for (x = 0; x <= BF_DECLARED; ++x) for (y = 0; y <= BF_DECLARED; ++y) {
        space[0] = (BfSpace)x;
        space[1] = (BfSpace)y;
        a[0] = a[1] = number(12);
        k[0] = k[1] = number(5);
        keys[0] = x == BF_STORAGE ? k : NULL;
        keys[1] = y == BF_STORAGE ? k+1 : NULL;
        if (x == y) {
            if (x == BF_STORAGE) k[1].limb[3] = 77;
            else a[1].limb[3] = 77;
        }
        for (first = 0; first < 4; ++first) for (last = 0; last < 4; ++last)
        for (i = 0; i < 3; ++i) for (j = i+1; j < 4; ++j) {
            unsigned commits = 0;
            bf_overlay_clear(p);
            bf_overlay_clear(s);
            now = seen = 0;
            for (step = 0; step < 4; ++step) {
                if (step == i) {
                    seen |= now & 1;
                    value = bit(space[0],1);
                    CHECK(bf_state_set(s,space[0],a,keys[0],&value));
                } else if (step == j) {
                    seen |= now & 2;
                    CHECK(bf_state_begin(s));
                    CHECK(bf_state_get(s,space[1],a+1,keys[1],&value));
                    CHECK(bf_state_rollback(s));
                } else {
                    now = commits++ ? last : first;
                    for (z = 0; z < 2; ++z) {
                        value = bit(space[z],(now>>z)&1);
                        CHECK(bf_state_set(p,space[z],a+z,keys[z],&value));
                    }
                }
            }
            CHECK(bf_overlay_current(p,s) == (seen == last));
            CHECK(bf_overlay_check(p,s,1) == (seen == last ? BF_CURRENT :
                  ((seen ^ last) & 1) ? BF_RESTART : BF_RETRY_EXECUTE));
            CHECK(bf_overlay_check(p,s,2) == (seen == last ? BF_CURRENT : BF_RESTART));
            if (seen == last) {
                Felt want = bit(space[0],1);
                CHECK(bf_overlay_publish(p,s));
                CHECK(bf_state_get(p,space[0],a,keys[0],&value) && same(&want,&value));
            }
        }
    }
    bf_state_destroy(s);
    bf_state_destroy(p);
}


static int tally(void *ctx, BfSpace space, const Felt *a, const Felt *key,
                 const Felt *before, const Felt *after)
{
    size_t *n = ctx;
    (void)space; (void)a; (void)key; (void)before; (void)after;
    ++*n;
    return 1;
}

/* Pairs differ only in a high limb. Both key and before-image must
 * survive table relocation, including after rollback. */
static Felt growth_key(size_t i)
{
    Felt k = number(i/2);
    k.limb[2] = i%2;
    return k;
}

static int growth_read(void *ctx, BfSpace space, const Felt *a, const Felt *key, Felt *v)
{
    (void)ctx;
    (void)a;
    CHECK(space == BF_STORAGE && key);
    *v = *key;
    v->limb[1] = 1;
    return 1;
}

static int ordered_leaf(void *ctx, BfSpace space, const Felt *a, const Felt *key,
                        const Felt *before, const Felt *after)
{
    size_t *n = ctx;
    Felt initial, expected, address = number(33);
    CHECK(space == BF_STORAGE && same(a,&address));
    CHECK(growth_read(NULL,space,a,key,&initial) && same(before,&initial));
    expected = growth_key(same(after,&initial) ? *n : 1023-2*(*n));
    CHECK(same(key,&expected));
    CHECK(same(after,&initial) || same(after,&address));
    ++*n;
    return 1;
}

/* Publish through repeated table growth. The witness is in read order,
 * the journal is in write order, and only writes are rolled back. */
static void publish_growth(void)
{
    BfState *p = bf_state_create(growth_read,NULL), *s = bf_state_create(sample,p);
    Felt a = number(33), key, before, initial;
    size_t i, n = 0;
    CHECK(p && s && bf_state_begin(p) && bf_state_begin(s));
    for (i = 0; i < 1024; ++i) {
        key = growth_key(i);
        CHECK(growth_read(NULL,BF_STORAGE,&a,&key,&initial));
        CHECK(bf_state_get(s,BF_STORAGE,&a,&key,&before) && same(&before,&initial));
    }
    for (i = 1024; i; i -= 2) {
        key = growth_key(i-1);
        CHECK(bf_state_set(s,BF_STORAGE,&a,&key,&a));
    }
    CHECK(bf_state_commit(s) && bf_overlay_publish(p,s));
    CHECK(bf_state_reads(p,ordered_leaf,&n) && n == 1024);
    n = 0;
    CHECK(bf_state_diff(p,1,ordered_leaf,&n) && n == 512);
    CHECK(bf_state_rollback(p));
    n = 0;
    CHECK(bf_state_diff(p,0,tally,&n) && !n);
    CHECK(bf_state_reads(p,ordered_leaf,&n) && n == 1024);
    for (i = 0; i < 1024; ++i) {
        key = growth_key(i);
        CHECK(growth_read(NULL,BF_STORAGE,&a,&key,&initial));
        CHECK(bf_state_get(p,BF_STORAGE,&a,&key,&before) && same(&before,&initial));
    }
    bf_state_destroy(s);
    bf_state_destroy(p);
}

/* A rejected overlay must not contribute even a single read to the OS.
 * Exercise both the bulk and sparse table resets after many resizes. */
static void isolated(void)
{
    BfState *p = bf_state_create(empty,NULL), *s = bf_state_create(sample,p);
    Felt a = number(10), v = number(1), key, old;
    size_t i, j, count = 0;
    CHECK(p && s);
    for (i = 0; i < 64; ++i) {
        size_t n = i ? 12 : 2048;
        for (j = 0; j < n; ++j) {
            key = number(j);
            CHECK(bf_state_get(s,BF_STORAGE,&a,&key,&old));
            CHECK(old.limb[0] == (j == 0 && i));
            CHECK(bf_state_set(s,BF_STORAGE,&a,&key,&v));
        }
        key = number(0);
        CHECK(bf_state_set(p,BF_STORAGE,&a,&key,&v));
        CHECK(bf_overlay_current(p,s) == (i != 0));
        bf_overlay_clear(s);
    }
    CHECK(bf_state_reads(p,tally,&count) && count == 1);
    /* A preloaded leaf becomes a witness only on ordered publication.
     * Rolling back the local write does not erase its dependency. */
    key = number(4096);
    CHECK(bf_state_seed(p,BF_STORAGE,&a,&key,&v));
    CHECK(bf_state_begin(s));
    CHECK(bf_state_set(s,BF_STORAGE,&a,&key,&a));
    CHECK(bf_state_rollback(s));
    CHECK(bf_overlay_current(p,s));
    count = 0;
    CHECK(bf_state_reads(p,tally,&count) && count == 1);
    CHECK(bf_overlay_publish(p,s));
    count = 0;
    CHECK(bf_state_reads(p,tally,&count) && count == 2);
    CHECK(bf_state_get(p,BF_STORAGE,&a,&key,&old) && same(&old,&v));
    bf_state_destroy(s);
    bf_state_destroy(p);
}

static unsigned long now_ns(void)
{
    struct timespec t;
    CHECK(clock_gettime(CLOCK_MONOTONIC,&t) == 0);
    return (unsigned long)t.tv_sec*1000000000UL+(unsigned long)t.tv_nsec;
}

static int by_time(const void *a, const void *b)
{
    unsigned long x = *(const unsigned long *)a, y = *(const unsigned long *)b;
    return (x > y) - (x < y);
}

static void bench(World *w, int mode, const char *name)
{
    enum { N = 96, ROUNDS = 7 };
    BfInput inputs[N];
    Args args[N];
    BfSummary summary[2];
    unsigned long elapsed[2][ROUNDS], start, dt;
    size_t round, x, side;
    Trace t;
    BfParallelStats stats;
    prepare(w,inputs,args,N,mode);
    compare(w,inputs,N,4,BF_INCLUDED,N);
    w->timing = 1;
    for (round = 0; round < ROUNDS; ++round) {
        for (x = 0; x < 2; ++x) {
            side = (round+x)%2;
            memset(&t,0,sizeof t);
            start = now_ns();
            CHECK(run(w,inputs,N,side ? 4 : 0,&t,&stats,summary+side) == BF_INCLUDED);
            dt = now_ns()-start;
            elapsed[side][round] = dt;
            CHECK(t.receipts == N && t.paid == t.fees);
        }
        CHECK(!memcmp(summary,summary+1,sizeof *summary));
    }
    w->timing = 0;
    for (x = 0; x < 2; ++x) qsort(elapsed[x],ROUNDS,sizeof(unsigned long),by_time);
    printf("%s, %d tx, median %d runs, serial %.2f ms, %lu workers %.2f ms, %.2fx\n",
           name,N,ROUNDS,elapsed[0][ROUNDS/2]/1e6,(unsigned long)stats.workers,
           elapsed[1][ROUNDS/2]/1e6,(double)elapsed[0][ROUNDS/2]/elapsed[1][ROUNDS/2]);
}

#ifdef BF_TEST_THREADS
void fail_start(int n);
int test_delays(void);
int thread_starts(void);
int thread_joins(void);

static void partial_start(World *w)
{
    BfInput inputs[8];
    Args args[8];
    Trace t;
    BfSummary out;
    int n;
    prepare(w,inputs,args,8,INDEPENDENT);
    for (n = 1; n <= 3; ++n) {
        memset(&t,0,sizeof t);
        w->session = bf_session_create(w->engine);
        CHECK(w->session);
        fail_start(n);
        CHECK(run(w,inputs,8,4,&t,NULL,&out) == BF_LOCAL);
        CHECK(!out.index && !t.receipts && !t.exports && !t.len);
        CHECK(thread_starts() == n && !thread_joins());
        compare(w,inputs,8,4,BF_INCLUDED,8);
        compare(w,inputs,8,1,BF_INCLUDED,8);
        compare(w,inputs,8,2,BF_INCLUDED,8);
        compare(w,inputs,8,4,BF_INCLUDED,8);
        CHECK(thread_starts() == 4 && !thread_joins());
        bf_session_destroy(w->session);
        CHECK(thread_joins() == 3);
        w->session = NULL;
    }
    fail_start(0);
    puts("Session helpers survived every partial start and joined exactly once");
}
#endif
/* A session may change its parent, resource policy and width after a
 * failed attempt. Retaining storage must leave all logical state empty. */
static void warm_tables(void)
{
    BfState *idle = NULL, *s, *parent = bf_state_create(NULL,NULL);
    BfBouncer *saved = NULL, *b;
    BfBouncerConfig config;
    Felt a = number(33), key = number(128), v = number(24), out;
    size_t i, visits = 0;
    CHECK(parent && bf_state_set(parent,BF_STORAGE,&a,&key,&v));
    s = bf_state_take(&idle,sample,parent);
    CHECK(s && !idle && bf_state_begin(s));
    CHECK(bf_state_get(s,BF_STORAGE,&a,&key,&out) && same(&out,&v));
    CHECK(bf_state_set(s,BF_STORAGE,&a,&key,&a));
    CHECK(bf_state_allocate_aliases(s));
    /* Leave an open savepoint, simulating failure during block setup. */
    bf_state_release(&idle,s);
    CHECK(idle == s && !bf_state_depth(idle));
    CHECK(bf_state_take(&idle,empty,NULL) == s && !idle);
    CHECK(bf_state_reads(s,tally,&visits) && !visits);
    CHECK(bf_state_diff(s,0,tally,&visits) && !visits);
    CHECK(bf_state_get(s,BF_STORAGE,&a,&key,&out) && same(&out,&bf_zero));

    bf_bouncer_defaults(&config);
    b = bf_bouncer_take(&saved,&config);
    CHECK(b && !saved && bf_bouncer_finalize(b,s));
    bf_bouncer_release(&saved,b);
    CHECK(saved == b);
    config.blake_instances = 0;
    CHECK(!bf_bouncer_take(&saved,&config) && saved == b);
    bf_bouncer_defaults(&config);
    CHECK(bf_bouncer_take(&saved,&config) == b && !saved);
    CHECK(bf_bouncer_begin(b) && bf_bouncer_rollback(b));
    bf_bouncer_destroy(b);

    /* Oversize states are accepted but must not pin memory in the slot. */
    for (i = 0; i < 8193; ++i) {
        key = number(i);
        CHECK(bf_state_set(s,BF_STORAGE,&a,&key,&v));
    }
    bf_state_release(&idle,s);
    CHECK(!idle);
    bf_state_destroy(parent);
}

/* Warm storage must survive teardown, but the next owner must not see
 * the preceding request's receipt, pointers or accounting. */
static void reuse(World *w)
{
    BfLimits l;
    BfScratch slot = {0};
    BfState *state = bf_state_create(empty,NULL);
    BfExecutor *e;
    Felt *arena;
    BfCall *calls;
    bf_limits(&l);
    e = bf_create_cached(BF_ABI_VERSION,w->engine,state,resolve,w,&w->block,&l,&slot);
    CHECK(e && !slot.idle);
    arena = e->arena;
    calls = e->calls;
    e->used = e->weight.transactions = 77;
    e->failure.text = e->failure_text;
    e->turn = e;
    bf_destroy(e);
    CHECK(slot.idle == e && !e->turn && !e->ctx && !e->state && !e->scratch);
    ++l.words;
    CHECK(!bf_create_cached(BF_ABI_VERSION,w->engine,state,resolve,w,&w->block,&l,&slot));
    --l.words;
    l.vm.flags ^= CVM_WORKER_CHECKED;
    CHECK(!bf_create_cached(BF_ABI_VERSION,w->engine,state,resolve,w,&w->block,&l,&slot));
    l.vm.flags ^= CVM_WORKER_CHECKED;
    CHECK(slot.idle == e);
    CHECK(e == bf_create_cached(BF_ABI_VERSION,w->engine,state,resolve,w,&w->block,&l,&slot));
    CHECK(!slot.idle && e->arena == arena && e->calls == calls);
    CHECK(!e->failure.text && !e->used && !e->weight.transactions && !e->turn);
    bf_destroy(e);
    bf_destroy(slot.idle);
    bf_state_destroy(state);
}

int main(int argc, char **argv)
{
    World w;
    publish_growth();
    isolated();
    schedules();
    setup(&w);
#ifdef BF_TEST_THREADS
    CHECK(test_delays());
    partial_start(&w);
#endif
    suffix_retry(&w,0);
    suffix_retry(&w,4);
    discard_suffix();
    warm_tables();
    reuse(&w);
    class_slots(&w);
    candidates(&w);
    CHECK(!bf_session_create(NULL));
    w.session = bf_session_create(w.engine);
    CHECK(w.session);
    captures(&w);
    /* Replay with VM scratch retained across successes, faults, capacity
     * stops, changed inputs, a one-sender fallback and worker count changes. */
    candidates(&w);
    {
        BfInput inputs[8];
        Args args[8];
        size_t i;
        /* No idle or active slot may retain the previous job on a
         * width change, failure, or transition through an empty block. */
        for (i = 0; i < 32; ++i) {
            size_t n = i%9;
            prepare(&w,inputs,args,n,i%2 ? SHARED : INDEPENDENT);
            compare(&w,inputs,n,1+(i*3)%5,BF_INCLUDED,n);
        }
    }
    uncached(&w);
    bf_session_destroy(w.session);
    w.session = NULL;
    puts("Parallel candidates matched serial outputs and 2400 overlay schedules passed");
    if (argc == 2 && !strcmp(argv[1],"--bench")) {
        bench(&w,INDEPENDENT,"Independent");
        bench(&w,HEAVY,"Independent plus builtin loop");
        bench(&w,SHARED,"Shared key and dependent nonces");
        bench(&w,SINGLE,"One sender");
    }
    cvm_class_destroy(w.play);
    cvm_class_destroy(w.account);
    cvm_engine_destroy(w.engine);
    return 0;
}
