/* Random small blocks whose transactions depend on each other: the parallel executor,
 * new and in a session that lives on, against the serial one. All that a caller can see
 * must be the same byte for byte, also where the block ends early.
 *
 *     build/test-mixed [BLOCKS [SEED]]
 *
 * test_parallel.c has blocks of one kind of transaction, and each step of the scheduler
 * alone. Here are payments between accounts that have hardly enough for their bounds,
 * scripts on a few shared slots, new classes, new accounts, messages from L1, inputs
 * that a block may not have, and blocks that get full. mutations.py plants mistakes in
 * parallel.c that nothing else in this folder notices. */
#define _POSIX_C_SOURCE 200809L
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "parallel.h"
#include "read_class.h"

#define CHECK(x) do { if (!(x)) { \
    printf("test_mixed.c:%d failed %s in block %lu of seed %lu\n",__LINE__,#x,round_,seed_); \
    exit(1); \
} } while (0)

enum { ACCOUNTS = 5, OPENED = 2, OWNERS = ACCOUNTS+OPENED, PLAYS = 3, MOST = 12, WORDS = 96 };
enum { FIRST = 0x100, TOKEN = 0x200, PLAY_AT = 0x300, NOBODY = 0x999, SEQUENCER = 0x400 };
enum { ACCOUNT = 0xacc, PLAY, OLD_PLAY, FRESH };        /* classes, and those not declared yet */
/* Lines of a script, see play.cairo. */
enum { PANIC, READ, WRITE, EVENT, MESSAGE, CALL, LIBRARY, DEPLOY, REPLACE, CLASS_AT };
/* The least that an account must have: what all its bounds cost. */
enum { L1 = 100000, L2 = 9000000, COMMITTED = 2*L1+L2 };

static unsigned long round_, seed_, dice;

static unsigned long draw(unsigned long n)
{
    dice ^= dice << 13;
    dice ^= dice >> 7;
    dice ^= dice << 17;
    return (dice >> 11)%n;
}

static Felt num(unsigned long n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

static int same(const Felt *x, const Felt *y) { return !memcmp(x,y,sizeof *x); }

/* ---- What a caller sees, with the contents behind each pointer ------------- */

typedef struct {
    unsigned char *bytes;
    size_t len, cap, receipts, reverted;
} Trace;

typedef struct {
    CvmEngine *engine;
    CvmClass *account, *play;
    BfBlock block;
    BfHost host;
    BfBouncerConfig config;
    Felt old_hash, password, play_name, transfer_name;
    Felt owner[OWNERS], key[OWNERS], funds[OWNERS];
    Trace *trace;
    unsigned long pace;         /* of the delays, 0 for none */
    unsigned long worked[BF_FEE_DECLARE_V0+1];  /* by type, without reverts */
} World;

static void save(Trace *t, const void *x, size_t n)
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
#define SAVE(x) save(t,&(x),sizeof(x))

static void receipt(void *ctx, size_t index, const BfReceipt *r)
{
    World *w = ctx;
    Trace *t = w->trace;
    size_t i;
    CHECK(index == t->receipts++);
    CHECK(r->status == BF_INCLUDED || r->status == BF_REVERTED);
    t->reverted += r->status == BF_REVERTED;
    w->worked[r->usage.kind] += r->status == BF_INCLUDED;
    SAVE(index); SAVE(r->status); SAVE(r->phase); SAVE(r->fee_status); SAVE(r->vm_error);
    SAVE(r->hash); SAVE(r->bill); SAVE(r->usage.kind);
    save(t,&r->usage.calldata,sizeof r->usage-offsetof(BfUsage,calldata));
    SAVE(r->steps); SAVE(r->syscalls); SAVE(r->primitives);
    SAVE(r->ncalls); SAVE(r->nevents); SAVE(r->nmessages); SAVE(r->nvisited);
    save(t,r->visited,r->nvisited*sizeof *r->visited);
    for (i = 0; i < r->ncalls; ++i) {
        const BfCall *c = r->calls+i;
        SAVE(c->caller); SAVE(c->contract); SAVE(c->selector); SAVE(c->class_hash);
        SAVE(c->kind); SAVE(c->gas); SAVE(c->gas_left); SAVE(c->parent); SAVE(c->steps);
        SAVE(c->phase); SAVE(c->failed); SAVE(c->delegate); SAVE(c->sierra); SAVE(c->count);
        save(t,c->result,c->count*sizeof(Felt));
    }
    for (i = 0; i < r->nevents; ++i) {
        const BfEvent *v = r->events+i;
        SAVE(v->contract); SAVE(v->call); SAVE(v->nkeys); SAVE(v->ndata);
        save(t,v->keys,v->nkeys*sizeof(Felt));
        save(t,v->data,v->ndata*sizeof(Felt));
    }
    for (i = 0; i < r->nmessages; ++i) {
        const BfMessage *m = r->messages+i;
        SAVE(m->from); SAVE(m->to); SAVE(m->call); SAVE(m->count);
        save(t,m->payload,m->count*sizeof(Felt));
    }
}

static void revert(void *ctx, size_t index, const BfFailure *f)
{
    Trace *t = ((World *)ctx)->trace;
    CHECK(index+1 == t->receipts && f && f->text && strlen(f->text) == f->length);
    SAVE(index); SAVE(f->phase); SAVE(f->status); SAVE(f->first_call);
    save(t,f->text,f->length);
}

static int leaf(World *w, int stream, BfSpace space, const Felt *a, const Felt *k,
                const Felt *before, const Felt *after)
{
    Trace *t = w->trace;
    SAVE(stream); SAVE(space); SAVE(*a);
    if (k) SAVE(*k);
    SAVE(*before); SAVE(*after);
    return 1;
}
#define STREAM(name,n) \
static int name(void *ctx, BfSpace space, const Felt *a, const Felt *k, \
                const Felt *before, const Felt *after) \
{ return leaf(ctx,n,space,a,k,before,after); }
STREAM(reads,0)
STREAM(diff,1)
STREAM(compressed,2)

/* ---- The state before the block -------------------------------------------- */

/* Other delays give other orders. The executor holds its lock during this call, so a
 * delay also makes the other workers wait at different places. */
static void delay(World *w)
{
    struct timespec t = {0,0};
    static unsigned long n;
    if (!w->pace) return;
    n = n*6364136223846793005UL+w->pace;
    if ((n >> 33)%8) return;
    t.tv_nsec = (long)((n >> 40)%30000);
    nanosleep(&t,NULL);
}

static int parent(void *ctx, BfSpace space, const Felt *a, const Felt *k, Felt *out)
{
    World *w = ctx;
    unsigned long id = a->limb[1] | a->limb[2] | a->limb[3] ? 0 : a->limb[0];
    size_t i;
    delay(w);
    *out = num(0);
    if (space == BF_CLASS_HASH) {
        if (id >= PLAY_AT && id < PLAY_AT+PLAYS) *out = num(id == PLAY_AT ? OLD_PLAY : PLAY);
        if (id == TOKEN || (id >= FIRST && id < FIRST+ACCOUNTS)) *out = num(ACCOUNT);
    } else if (space == BF_STORAGE) {
        if (id == TOKEN) for (i = 0; i < OWNERS; ++i) if (same(k,w->key+i)) *out = w->funds[i];
        if (id >= PLAY_AT && id < PLAY_AT+PLAYS && k->limb[0]%2) *out = num(id+k->limb[0]);
    } else if (space == BF_DECLARED) *out = num(id >= ACCOUNT && id < FRESH);
    else if (space == BF_COMPILED_HASH) *out = num(id >= ACCOUNT && id < FRESH ? id+0x1000 : 0);
    return 1;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    World *w = ctx;
    delay(w);
    CHECK(hash->limb[0] >= ACCOUNT && hash->limb[0] < FRESH+MOST);
    memset(out,0,sizeof *out);
    out->image = hash->limb[0] == ACCOUNT ? w->account : w->play;
    out->sierra = hash->limb[0] != OLD_PLAY;
    out->compiled_hash = num(hash->limb[0]+0x1000);
    out->code_bytes = 1000;
    out->hash_resources.steps = hash->limb[0];
    return 1;
}

/* ---- A block ---------------------------------------------------------------- */

typedef struct {
    BfInput in[MOST];
    Felt data[MOST][WORDS];
    size_t count;
    enum { MIXED, HOT, FUNDED } mood;
    unsigned long nonce[OWNERS];
    int opened[OPENED];
} Block;

typedef struct { Felt *data; size_t n; } Script;
static void put(Script *s, unsigned long x) { s->data[s->n++] = num(x); }

/* One to three lines, and calls in calls. All on four slots of three contracts. */
static void script(Script *s, int depth)
{
    size_t lines = 1+draw(3), at, inner;
    while (lines--) {
        inner = 0;
        switch (draw(depth < 2 ? 14 : 9)) {
        case 0: case 1: case 2: put(s,READ); put(s,draw(4)); break;
        case 3: case 4: case 5: put(s,WRITE); put(s,draw(4)); put(s,draw(3)); break;
        case 6: put(s,draw(2) ? EVENT : MESSAGE); put(s,draw(3)); put(s,draw(3)); break;
        case 7: put(s,CLASS_AT); put(s,PLAY_AT+draw(PLAYS)); break;
        case 8:
            if (draw(3)) { put(s,REPLACE); put(s,draw(4) ? PLAY+draw(2) : FRESH+draw(3)); }
            else { put(s,PANIC); put(s,draw(9)); }
            break;
        case 9: case 10: case 11:
            put(s,CALL); put(s,draw(12) ? PLAY_AT+draw(PLAYS) : NOBODY); inner = 1; break;
        case 12: put(s,LIBRARY); put(s,draw(4) ? PLAY+draw(2) : FRESH+draw(3)); inner = 1; break;
        default: put(s,DEPLOY); put(s,PLAY); put(s,draw(2)); put(s,1); inner = 1; break;
        }
        if (inner) {
            put(s,0);
            at = s->n;
            script(s,depth+1);
            s->data[at-1] = num(s->n-at);
        }
    }
}

/* What a call of play gets: a list, whose length comes first. */
static void argument(Script *s)
{
    size_t at;
    put(s,0);
    at = s->n;
    script(s,0);
    s->data[at-1] = num(s->n-at);
}

static void message(World *w, BfTx *t, Script *s)
{
    t->kind = BF_L1_HANDLER;
    t->sender = num(draw(3) ? PLAY_AT+draw(PLAYS) : NOBODY);
    t->selector = draw(4) ? w->play_name : w->transfer_name;
    t->nonce = num(draw(100));
    t->paid_fee_on_l1 = num(draw(40) != 0);
    argument(s);
}

static void pay(World *w, Script *s, const Felt *to, unsigned long amount)
{
    put(s,TOKEN);
    s->data[s->n++] = w->transfer_name;
    put(s,3);
    s->data[s->n++] = *to;
    put(s,amount);
    put(s,0);
}

static void from_account(World *w, Block *b, size_t i, Script *s)
{
    BfTx *t = &b->in[i].tx;
    size_t who = b->mood == MIXED ? draw(ACCOUNTS) : i%ACCOUNTS, at, calls;
    unsigned long kind = draw(12);
    for (at = 0; at < OPENED; ++at)
        if (b->opened[at] && !draw(3)) who = ACCOUNTS+at;
    t->kind = BF_INVOKE;
    t->version = 3;
    t->signature = &w->password;
    t->signature_len = draw(60) != 0;
    if (!t->signature_len) t->signature = NULL;
    t->bounds.l1 = L1;
    t->bounds.data = draw(12) ? L1 : 200+draw(400);
    t->bounds.l2 = draw(6) ? L2 : 900000+draw(1500000);
    t->max_prices.l1 = t->max_prices.l2 = t->max_prices.data = num(1);
    at = draw(OPENED);
    if (b->mood == HOT) {
        /* Everybody reads and writes the same slot. */
        put(s,1);
        put(s,PLAY_AT+1);
        s->data[s->n++] = w->play_name;
        put(s,6);
        put(s,5);
        put(s,READ); put(s,1);
        put(s,WRITE); put(s,1); put(s,draw(50));
        t->bounds.data = L1;
        t->bounds.l2 = L2;
    } else if (b->mood == FUNDED && !i) {
        /* The next account cannot commit to its fee before it has this. */
        put(s,1);
        pay(w,s,w->owner+1,COMMITTED);
        t->bounds.data = L1;
        t->bounds.l2 = L2;
    } else if (kind == 0 && !b->opened[at]) {
        who = ACCOUNTS+at;
        t->kind = BF_DEPLOY_ACCOUNT;
        t->class_hash = num(ACCOUNT);
        t->salt = num(at);
        b->opened[at] = 1;
    } else if (kind == 1) {
        t->kind = BF_DECLARE;
        t->class_hash = num(FRESH+(draw(8) ? i : 0));
        t->compiled_class_hash = num(t->class_hash.limb[0]+0x1000);
    } else {
        calls = 1+draw(2);
        put(s,calls);
        while (calls--) {
            if (draw(5) < 2) {
                Felt to = draw(8) ? w->owner[draw(OWNERS)] : num(SEQUENCER);
                pay(w,s,&to,draw(3) ? draw(4000000) : draw(COMMITTED));
            } else {
                put(s,PLAY_AT+draw(PLAYS));
                s->data[s->n++] = w->play_name;
                put(s,0);
                at = s->n;
                argument(s);
                s->data[at-1] = num(s->n-at);
            }
        }
    }
    t->sender = w->owner[who];
    t->nonce = num(b->nonce[who]);
    if (draw(60)) ++b->nonce[who];
    else ++t->nonce.limb[0];
}

static void compose(World *w, Block *b)
{
    size_t i;
    memset(b,0,sizeof *b);
    b->count = 1+draw(MOST);
    switch (draw(6)) {
    case 0: b->mood = HOT; break;
    case 1: b->mood = FUNDED; break;
    default: b->mood = MIXED; break;
    }
    for (i = 0; i < b->count; ++i) {
        Script s;
        s.data = b->data[i];
        s.n = 0;
        if (b->mood == HOT || (b->mood == FUNDED && i < 2) || draw(8)) from_account(w,b,i,&s);
        else message(w,&b->in[i].tx,&s);
        CHECK(s.n <= WORDS);
        if (s.n) b->in[i].tx.calldata = s.data;
        b->in[i].tx.calldata_len = s.n;
    }
    for (i = 0; i < OWNERS; ++i)
        w->funds[i] = num(draw(6) ? COMMITTED*(2+draw(9)) : COMMITTED+draw(6000000));
    if (b->mood == FUNDED) {
        w->funds[0] = num(9*COMMITTED);
        w->funds[1] = num(COMMITTED-1-draw(1000));
    }
    strcpy(w->block.version,draw(2) ? "0.14.4" : "0.14.5");
    bf_bouncer_defaults(&w->config);
    switch (draw(24)) {
    case 0: w->config.capacity.n_txs = 1+draw(b->count); break;
    case 1: w->config.capacity.n_events = 1+draw(8); break;
    case 2: w->config.capacity.sierra_gas = 4000000+draw(20000000); break;
    case 3: w->config.capacity.message_segment_length = 1+draw(60); break;
    }
}

/* ---- Runs ------------------------------------------------------------------- */

typedef enum { SERIAL, ONCE, WARM } Way;

static BfStatus run(World *w, BfSession *session, const Block *b, Way way, size_t workers,
                    Trace *t, BfSummary *out, BfParallelStats *stats)
{
    memset(t,0,sizeof *t);
    memset(stats,0,sizeof *stats);
    w->trace = t;
    if (way == SERIAL)
        return bf_run_candidate_with_reverts(w->engine,&w->host,&w->block,&w->old_hash,&w->config,
                                             b->in,b->count,revert,out);
    if (way == ONCE)
        return bf_run_parallel_with_reverts(w->engine,&w->host,&w->block,&w->old_hash,&w->config,
                                            b->in,b->count,workers,stats,revert,out);
    return bf_session_run(session,&w->host,&w->block,&w->old_hash,&w->config,b->in,b->count,
                          workers,stats,revert,out);
}

static void compare(World *w, BfSession *session, const Block *b, Way way, size_t workers,
                    BfStatus status, const Trace *wanted, const BfSummary *sum, unsigned long *retries)
{
    Trace t;
    BfSummary out;
    BfParallelStats stats;
    BfStatus s = run(w,session,b,way,workers,&t,&out,&stats);
    if (s != status || out.index != sum->index)
        printf("%lu workers: %d at %lu, serial %d at %lu\n",(unsigned long)workers,s,
               (unsigned long)out.index,status,(unsigned long)sum->index);
    CHECK(s == status && !memcmp(&out,sum,sizeof out));
    CHECK(t.len == wanted->len && (!t.len || !memcmp(t.bytes,wanted->bytes,t.len)));
    *retries += stats.retries;
    free(t.bytes);
}

static void blocks(World *w, unsigned long rounds)
{
    static Block b;
    static const char *const names[] = {"included","","rejected","full"};
    BfSession *session = bf_session_create(w->engine);
    unsigned long ended[4] = {0,0,0,0}, receipts = 0, reverted = 0, retries = 0, i;
    CHECK(session);
    for (round_ = 0; round_ < rounds; ++round_) {
        Trace t;
        BfSummary sum;
        BfParallelStats stats;
        BfStatus s;
        compose(w,&b);
        w->pace = 0;
        s = run(w,NULL,&b,SERIAL,1,&t,&sum,&stats);
        CHECK(s == BF_INCLUDED || s == BF_REJECTED || s == BF_FULL);
        w->pace = draw(3) ? 1+2*draw(1000000) : 0;
        compare(w,NULL,&b,ONCE,2+draw(5),s,&t,&sum,&retries);
        compare(w,session,&b,WARM,1+draw(6),s,&t,&sum,&retries);
        ++ended[s];
        receipts += t.receipts;
        reverted += t.reverted;
        free(t.bytes);
    }
    bf_session_destroy(session);
    printf("%lu random blocks are the same serial and parallel:",rounds);
    for (i = 0; i < 4; ++i) if (*names[i]) printf(" %lu %s,",ended[i],names[i]);
    printf(" %lu receipts, %lu reverts, %lu conflicts\n",receipts,reverted,retries);
    for (i = BF_FEE_INVOKE; i <= BF_FEE_L1_HANDLER; ++i) CHECK(rounds < 500 || w->worked[i] > rounds/10);
    /* Otherwise the blocks have become too tame or too wild to say anything. */
    CHECK(rounds < 500 || (ended[0] > rounds/5 && ended[2] > rounds/10 && ended[3] > rounds/200 &&
                           reverted > receipts/20 && retries > rounds/4));
}

/* ---- More than the usual limits ---------------------------------------------- */

/* Three transactions, and the one in the middle has n equal lines. It can panic then. */
static void long_block(World *w, Block *b, Felt *data, unsigned long n, unsigned long what, int fails)
{
    size_t i;
    Script s;
    memset(b,0,sizeof *b);
    b->count = 3;
    for (i = 0; i < 3; ++i) {
        BfTx *t = &b->in[i].tx;
        unsigned long k, lines = i == 1 ? n : 1;
        size_t at;
        s.data = i == 1 ? data : b->data[i];
        s.n = 0;
        put(&s,1);
        put(&s,PLAY_AT+1);
        s.data[s.n++] = w->play_name;
        put(&s,0);
        put(&s,0);
        at = s.n;
        for (k = 0; k < lines; ++k) {
            put(&s,what);
            put(&s,what == READ ? k : what == CALL ? PLAY_AT+2 : 0);
            if (what != READ) put(&s,0);
        }
        if (i == 1 && fails) { put(&s,PANIC); put(&s,7); }
        s.data[at-1] = num(s.n-at);
        s.data[at-2] = num(s.n-at+1);
        t->kind = BF_INVOKE;
        t->version = 3;
        t->sender = w->owner[i];
        t->signature = &w->password;
        t->signature_len = 1;
        t->bounds.l1 = t->bounds.data = L1;
        t->bounds.l2 = 1000000000;
        t->max_prices.l1 = t->max_prices.l2 = t->max_prices.data = num(1);
        t->calldata = s.data;
        t->calldata_len = s.n;
    }
    for (i = 0; i < OWNERS; ++i) w->funds[i] = num(2000000000);
}

/* The most of each line that a candidate takes without BfHost.large, and what comes
 * after that with and without it. The numbers are also in README.md. */
static void limits(World *w)
{
    static const struct { unsigned long what, most, far; } rows[] = {
        {EVENT, 248, 3000}, {CALL, 248, 600}, {READ, 1170, 2500}
    };
    static Block b;
    static Felt data[9100];
    BfSession *session = bf_session_create(w->engine);
    size_t i;
    CHECK(session);
    bf_bouncer_defaults(&w->config);
    strcpy(w->block.version,"0.14.4");
    w->pace = 0;
    for (i = 0; i < sizeof rows/sizeof *rows; ++i) {
        unsigned long n[3];
        size_t k;
        n[0] = rows[i].most;
        n[1] = rows[i].most+1;
        n[2] = rows[i].far;
        for (k = 0; k < 8; ++k) {
            Trace t;
            BfSummary sum;
            BfParallelStats stats;
            BfStatus s;
            unsigned long retries = 0;
            int fails = k > 5;
            round_ = i*10+k;
            long_block(w,&b,data,n[fails ? 1 : k/2],rows[i].what,fails);
            w->host.large = k%2 ? 1UL << 38 : 0;
            s = run(w,NULL,&b,SERIAL,1,&t,&sum,&stats);
            CHECK(s == (k/2 && !w->host.large ? BF_LIMIT : BF_INCLUDED));
            CHECK(sum.index == (s == BF_LIMIT ? 1UL : 3UL));
            CHECK(sum.totals.transactions == (s == BF_LIMIT ? 0UL : 3UL));
            CHECK(t.reverted == (fails && s == BF_INCLUDED));
            compare(w,NULL,&b,ONCE,3,s,&t,&sum,&retries);
            compare(w,session,&b,WARM,1,s,&t,&sum,&retries);
            compare(w,session,&b,WARM,3,s,&t,&sum,&retries);
            free(t.bytes);
            if (k == 7) {
                /* Less than one depth of calls needs. Still no verdict. */
                w->host.large = 1UL << 20;
                compare(w,session,&b,WARM,3,run(w,NULL,&b,SERIAL,1,&t,&sum,&stats),&t,&sum,&retries);
                CHECK(sum.index == 1);
                free(t.bytes);
            }
        }
    }
    w->host.large = 0;
    bf_session_destroy(session);
    puts("What needs more than the usual limits is run on a larger worker, or gives no verdict");
}

/* Blockifier refuses one class in a transaction of version 0, however deep the call to it
 * is. Its text for that is not known here, so there is no verdict. A class that nobody
 * has declared is an ordinary revert at the same place. */
static void blocked(World *w)
{
    static const Felt faulty = {{0x88092cd306f3993fUL,0xd717e7bb9a92bb24UL,
                                 0xd53f53f214b81292UL,0x1a7820094feaf82UL}};
    static Block b;
    int k, deep;
    bf_bouncer_defaults(&w->config);
    strcpy(w->block.version,"0.14.4");
    for (k = 0; k < 4; ++k) {
        Trace t;
        BfSummary sum;
        BfParallelStats stats;
        Script s;
        BfStatus status;
        deep = k/2;
        round_ = k;
        memset(&b,0,sizeof b);
        b.count = 1;
        s.data = b.data[0];
        s.n = 0;
        put(&s,deep ? 6 : 3);
        if (deep) { put(&s,CALL); put(&s,PLAY_AT+1); put(&s,3); }
        put(&s,LIBRARY);
        s.data[s.n++] = k%2 ? faulty : num(FRESH);
        put(&s,0);
        b.in[0].tx.kind = BF_L1_HANDLER;
        b.in[0].tx.sender = num(PLAY_AT);
        b.in[0].tx.selector = w->play_name;
        b.in[0].tx.paid_fee_on_l1 = num(1);
        b.in[0].tx.calldata = s.data;
        b.in[0].tx.calldata_len = s.n;
        status = run(w,NULL,&b,SERIAL,1,&t,&sum,&stats);
        CHECK(status == (k%2 ? BF_UNSUPPORTED : BF_INCLUDED));
        CHECK(t.reverted == (k%2 ? 0UL : 1UL));
        free(t.bytes);
    }
    puts("The class that version 0 may not use gives no verdict at any depth");
}

/* ---- Classes ------------------------------------------------------------------ */

/* Entry points that the two classes do not have. Play gets its play a second time, as a
 * handler of messages. The first argument, the length of the script, is there in the
 * place of the sender on L1. Account gets the validation of declarations and of new
 * accounts, as code that returns VALID. */
static CvmClass *load(const CvmEngine *engine, const char *path, int account)
{
    static const char *const valid[] = {
        "0x1104800180018000","13",      /* the frame below leaves fp in [fp+2] */
        "0x480680017fff8000","0x56414c4944",            /* [fp+3] */
        "0x480a7ffa7fff8000","0x480a7ffb7fff8000",      /* gas and system pointer */
        "0x480680017fff8000","0",       /* no panic */
        "0x4826800180028000","3",       /* the result, from fp+3 to fp+4 */
        "0x4826800180028000","4",
        "0x208b7fff7fff7ffe",
        "0x480a7ffe7fff8000","0x208b7fff7fff7ffe"
    };
    const char *why = path;
    CvmClass *image;
    FILE *in = fopen(path,"r"), *out = tmpfile();
    char line[4096], name[80];
    Felt x, play, declare, deploy;
    unsigned long kind, pc, words, hints, entries, i, shift = account ? 15 : 0;
    int rest;
    CHECK(in && out && bf_selector(&play,"play"));
    CHECK(bf_selector(&declare,"__validate_declare__") && bf_selector(&deploy,"__validate_deploy__"));
#define LINE() CHECK(fgets(line,sizeof line,in))
    LINE();
    CHECK(sscanf(line,"code %lu",&words) == 1);
    fprintf(out,"code %lu\n",words+shift);
    /* In front, because the class looks for the prices of its builtins at its end. */
    for (i = 0; i < shift; ++i) fprintf(out,"%s\n",valid[i]);
    for (i = 0; i < words; ++i) { LINE(); fputs(line,out); }
    LINE();
    CHECK(sscanf(line,"hints %lu",&hints) == 1);
    fputs(line,out);
    for (i = 0; i < hints; ++i) {
        LINE();
        CHECK(sscanf(line,"%lu%n",&pc,&rest) == 1);
        fprintf(out,"%lu%s",pc+shift,line+rest);
    }
    LINE();
    CHECK(sscanf(line,"entries %lu",&entries) == 1);
    fprintf(out,"entries %lu\n",entries+(account ? 2 : 1));
    for (i = 0; i < entries; ++i) {
        LINE();
        CHECK(sscanf(line,"%lu %79s %lu%n",&kind,name,&pc,&rest) == 3 && felt_parse(&x,name));
        fprintf(out,"%lu %s %lu%s",kind,name,pc+shift,line+rest);
        if (!account && same(&x,&play)) fprintf(out,"%d %s %lu%s",CVM_L1_HANDLER,name,pc,line+rest);
    }
#undef LINE
    if (account) for (i = 0; i < 2; ++i) {
        x = i ? deploy : declare;
        fprintf(out,"%d 0x%lx%016lx%016lx%016lx 0 0\n",CVM_EXTERNAL,
                x.limb[3],x.limb[2],x.limb[1],x.limb[0]);
    }
    fclose(in);
    rewind(out);
    image = read_class(out,engine,&why);
    fclose(out);
    if (!image) printf("%s: %s\n",path,why);
    CHECK(image);
    return image;
}

int main(int argc, char **argv)
{
    static World w;
    Felt zero = num(0), class_hash = num(ACCOUNT), salt;
    size_t i;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&w.engine));
    w.account = load(w.engine,"build/account.class",1);
    w.play = load(w.engine,"build/play.class",0);
    CHECK(bf_selector(&w.play_name,"play") && bf_selector(&w.transfer_name,"transfer"));
    CHECK(felt_parse(&w.password,"0x50415353574f5244"));
    w.old_hash = num(99);
    w.block.chain_id = num(1);
    w.block.number = 100;
    w.block.sequencer = num(SEQUENCER);
    w.block.strk = w.block.eth = num(TOKEN);
    w.block.strk_prices.l1 = w.block.strk_prices.l2 = w.block.strk_prices.data = num(1);
    w.block.eth_prices = w.block.strk_prices;
    w.block.blob = 1;
    for (i = 0; i < OWNERS; ++i) {
        w.owner[i] = num(FIRST+i);
        salt = num(i-ACCOUNTS);
        if (i >= ACCOUNTS) CHECK(bf_contract_address(w.owner+i,&zero,&salt,&class_hash,NULL,0));
        CHECK(bf_balance_key(w.key+i,w.owner+i));
    }
    w.host.context = &w;
    w.host.read = parent;
    w.host.resolve = resolve;
    w.host.receipt = receipt;
    w.host.diff = diff;
    w.host.compressed = compressed;
    w.host.os_reads = reads;
    seed_ = argc > 2 ? strtoul(argv[2],NULL,10) : 1;
    dice = seed_*0x9e3779b97f4a7c15UL | 1;
    blocks(&w,argc > 1 ? strtoul(argv[1],NULL,10) : 1500);
    if (argc < 2) {
        limits(&w);
        blocked(&w);
    }
    cvm_class_destroy(w.account);
    cvm_class_destroy(w.play);
    cvm_engine_destroy(w.engine);
    return 0;
}
