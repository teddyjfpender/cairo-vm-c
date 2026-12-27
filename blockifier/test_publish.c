/* Publication of overlays into the ordered state, against two references. The first
 * is a model of plain arrays: the value, the pre-block value and the touch of each
 * leaf, with a full copy per savepoint. It knows no hash table, no journal and no
 * index. The second is a state that runs the same transactions one after the other,
 * for the order of the streams. */
#include "parallel_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr,"test_publish.c:%d: seed %lu: %s\n",__LINE__,seed,#e); exit(1); \
} } while (0)

enum { CONTRACTS = 7, SLOTS = 6, CLASSES = 7, PER = SLOTS+2,
       LEAVES = CONTRACTS*PER + 2*CLASSES, DEPTH = 5, WINDOW = 3, OPS = 14 };
typedef unsigned long Word;
typedef struct { BfSpace space; Felt address, key; } Leaf;
typedef struct {
    Felt value[LEAVES], initial[LEAVES], saved[DEPTH][LEAVES];
    int seen[LEAVES], touched[LEAVES];
    size_t order[LEAVES], count, depth;
} Model;
/* leaf < 0 opens (-1), keeps (-2) or undoes (-3) a savepoint. */
typedef struct { int leaf, write; Felt mix; } Op;
typedef struct {
    BfState *state;
    Model model;
    Op ops[2][OPS];
    size_t validated;
    int live;
} Job;
typedef struct { size_t leaf; Felt before, after; } Item;
typedef struct { Item item[2*LEAVES]; size_t count; int stop; } Stream;

static const Felt zero = {{0,0,0,0}};
static Leaf leaves[LEAVES];
static Felt base[LEAVES];
static Word seed, state;
static long faults = -1;
static struct {
    Word grown, twice, restart, retry, current, partial, undone, fresh, seeded, pinned;
} tally;

static Word draw(Word n)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (state >> 11) % n;
}

static Felt wide(void)
{
    Felt x;
    int i;
    for (i = 0; i < 4; ++i) {
        (void)draw(2);
        x.limb[i] = state;
    }
    x.limb[3] >>= 5;
    return x;
}

static int same(const Felt *a, const Felt *b) { return !memcmp(a,b,sizeof *a); }
static const Felt *key_of(size_t i) { return leaves[i].space == BF_STORAGE ? &leaves[i].key : NULL; }

static size_t find(BfSpace space, const Felt *address, const Felt *key)
{
    size_t i;
    for (i = 0; i < LEAVES; ++i)
        if (leaves[i].space == space && same(&leaves[i].address,address) &&
            (space == BF_STORAGE ? key && same(&leaves[i].key,key) : !key)) return i;
    CHECK(!"a leaf that no transaction named");
    return 0;
}

/* Names that differ in one limb only, the highest included. */
static Felt name(Word i)
{
    Felt x;
    x = zero;
    x.limb[0] = 0x100;
    if (i) x.limb[(i-1)%4] += i < 5 ? 1 : 7;
    return x;
}

static void universe(void)
{
    size_t i, j, n = 0;
    for (i = 0; i < CONTRACTS; ++i) for (j = 0; j < PER; ++j) {
        leaves[n].space = j < SLOTS ? BF_STORAGE : j == SLOTS ? BF_NONCE : BF_CLASS_HASH;
        leaves[n].address = name(i);
        leaves[n++].key = j < SLOTS ? name(j) : zero;
    }
    for (i = 0; i < CLASSES; ++i) for (j = 0; j < 2; ++j) {
        leaves[n].space = j ? BF_DECLARED : BF_COMPILED_HASH;
        leaves[n].address = name(i);
        leaves[n++].key = zero;
    }
    CHECK(n == LEAVES);
}

/* The host. It can fail after a number of reads. */
static int host(void *ctx, BfSpace space, const Felt *address, const Felt *key, Felt *out)
{
    CHECK(ctx == base);
    if (!faults) return 0;
    if (faults > 0) --faults;
    *out = base[find(space,address,key)];
    return 1;
}

static int through(void *ctx, BfSpace space, const Felt *address, const Felt *key, Felt *out)
{
    return bf_overlay_read(ctx,space,address,key,out);
}

/* The first sight of a leaf. The savepoints that are open had this value too. */
static void see(Model *m, size_t i, const Felt *value, int touch)
{
    size_t d;
    if (!m->seen[i]) {
        m->seen[i] = 1;
        m->initial[i] = m->value[i] = *value;
        for (d = 0; d < m->depth; ++d) m->saved[d][i] = *value;
        m->order[m->count++] = i;
    }
    if (touch) m->touched[i] = 1;
}

static void open_frame(Model *m)
{
    CHECK(m->depth < DEPTH);
    memcpy(m->saved[m->depth++],m->value,sizeof m->value);
}

static void close_frame(Model *m, int keep)
{
    size_t i;
    CHECK(m->depth--);
    if (!keep) for (i = 0; i < LEAVES; ++i)
        m->value[i] = m->saved[m->depth][i];
}

static int collect(void *ctx, BfSpace space, const Felt *address, const Felt *key,
                   const Felt *before, const Felt *after)
{
    Stream *s = ctx;
    size_t i, leaf = find(space,address,key);
    if (s->stop && !--s->stop) return 0;
    for (i = 0; i < s->count; ++i) CHECK(s->item[i].leaf != leaf);
    s->item[i].leaf = leaf;
    s->item[i].before = *before;
    s->item[i].after = *after;
    ++s->count;
    return 1;
}

static int equal_streams(const Stream *a, const Stream *b)
{
    size_t i;
    if (a->count != b->count) return 0;
    for (i = 0; i < a->count; ++i)
        if (a->item[i].leaf != b->item[i].leaf || !same(&a->item[i].before,&b->item[i].before) ||
            !same(&a->item[i].after,&b->item[i].after)) return 0;
    return 1;
}

/* A leaf that the model has not seen still has the value of the host. */
static const Felt *current(const Model *m, size_t i) { return m->seen[i] ? m->value+i : base+i; }

/* All that the state gives out, at each open boundary. */
static void compare(BfState *s, const Model *m, BfState *serial)
{
    Stream a, b;
    BfCounts want, got;
    size_t i, j, d, n;
    CHECK(bf_state_depth(s) == m->depth && bf_overlay_size(s) == m->count);
    for (i = 0; i < LEAVES; ++i) {
        Felt v;
        CHECK(bf_overlay_read(s,leaves[i].space,&leaves[i].address,key_of(i),&v));
        CHECK(same(&v,current(m,i)));
    }
    CHECK(bf_overlay_size(s) == m->count);
    memset(&a,0,sizeof a);
    CHECK(bf_state_reads(s,collect,&a));
    for (i = n = 0; i < m->count; ++i) {
        j = m->order[i];
        if (!m->touched[j]) continue;
        CHECK(n < a.count && a.item[n].leaf == j);
        CHECK(same(&a.item[n].before,m->initial+j) && same(&a.item[n].after,m->initial+j));
        ++n;
    }
    CHECK(n == a.count);
    if (serial) {
        memset(&b,0,sizeof b);
        CHECK(bf_state_reads(serial,collect,&b) && equal_streams(&a,&b));
    }
    for (d = 0; d <= m->depth; ++d) {
        int contract[CONTRACTS];
        memset(contract,0,sizeof contract);
        memset(&want,0,sizeof want);
        memset(&a,0,sizeof a);
        CHECK(bf_state_diff(s,d,collect,&a));
        for (i = n = 0; i < LEAVES; ++i) {
            const Felt *before = d ? m->saved[d-1]+i : m->initial+i;
            if (!m->seen[i]) continue;
            if (same(before,m->value+i)) continue;
            for (j = 0; j < a.count && a.item[j].leaf != i; ++j) {}
            CHECK(j < a.count && same(&a.item[j].before,before));
            CHECK(same(&a.item[j].after,m->value+i));
            ++n;
            switch (leaves[i].space) {
            case BF_STORAGE: ++want.storage_updates; want.allocated += same(before,&zero); break;
            case BF_NONCE: ++want.nonce_updates; break;
            case BF_CLASS_HASH: ++want.class_updates; break;
            case BF_COMPILED_HASH: ++want.compiled_updates; break;
            default: ++want.declared;
            }
            if (i < CONTRACTS*PER && !contract[i/PER]++) ++want.modified_contracts;
        }
        CHECK(n == a.count && bf_state_counts(s,d,&got) && !memcmp(&got,&want,sizeof got));
        if (serial) {
            memset(&b,0,sizeof b);
            CHECK(bf_state_diff(serial,d,collect,&b) && equal_streams(&a,&b));
        }
    }
}

/* What one transaction does. Values follow from what it reads, so that an attempt on
 * a stale read is wrong, and a change can sit in a single limb. */
static void plan(Job *job)
{
    static const int width[] = {1, 2, 4};
    int phase, i, depth, w = width[draw(3)];
    Word own = draw(CONTRACTS);
    for (phase = 0; phase < 2; ++phase) for (depth = i = 0; i < OPS; ++i) {
        Op *op = &job->ops[phase][i];
        Word kind = draw(12);
        memset(op,0,sizeof *op);
        if (kind == 0 && depth < 2) { op->leaf = -1; ++depth; }
        else if (kind <= 2 && depth) { op->leaf = kind == 1 ? -2 : -3; --depth; }
        else {
            /* Validation stays mostly with one contract, execution goes everywhere. */
            op->leaf = (int)(phase || !draw(8) ? draw((Word)(LEAVES*w/4)) : own*PER+draw(PER));
            if (phase && !draw(3)) op->leaf = (int)(draw(CONTRACTS)*PER+draw(2)); /* contended */
            op->write = kind > 6;
            if (draw(3)) op->mix.limb[draw(4)] = 1+draw(7);
            else op->mix = wide();
        }
    }
    for (i = 0; i < 2; ++i) {
        int open = 0, j;
        for (j = 0; j < OPS; ++j)
            open += job->ops[i][j].leaf == -1 ? 1 : job->ops[i][j].leaf < 0 ? -1 : 0;
        while (open) for (j = OPS; j--;) if (job->ops[i][j].leaf == -1 && open) {
            memset(&job->ops[i][j],0,sizeof(Op)); /* a read of leaf 0 */
            --open;
            break;
        }
    }
}

static void phase(BfState *s, Model *m, const Op *ops, const Model *under)
{
    int i, limb;
    for (i = 0; i < OPS; ++i) {
        const Op *op = ops+i;
        size_t n = (size_t)op->leaf;
        Felt v, w;
        if (op->leaf == -1) {
            CHECK(bf_state_begin(s));
            if (m) open_frame(m);
        } else if (op->leaf < 0) {
            CHECK(op->leaf == -2 ? bf_state_commit(s) : bf_state_rollback(s));
            if (m) close_frame(m,op->leaf == -2);
            tally.undone += op->leaf == -3;
        } else {
            CHECK(bf_state_get(s,leaves[n].space,&leaves[n].address,key_of(n),&v));
            if (m) {
                see(m,n,current(under,n),1);
                CHECK(same(&v,m->value+n));
            }
            if (!op->write) continue;
            for (limb = 0; limb < 4; ++limb) w.limb[limb] = v.limb[limb] ^ op->mix.limb[limb];
            w.limb[3] &= (1UL<<59)-1;
            if (leaves[n].space == BF_DECLARED) {
                w = zero;
                w.limb[0] = !v.limb[0];
            }
            CHECK(bf_state_set(s,leaves[n].space,&leaves[n].address,key_of(n),&w));
            if (m) m->value[n] = w;
        }
    }
}

/* A fresh attempt: one savepoint for the transaction and one for its execution. */
static void attempt(Job *job, const Model *parent)
{
    bf_overlay_clear(job->state);
    memset(&job->model,0,sizeof job->model);
    CHECK(bf_state_begin(job->state));
    open_frame(&job->model);
    phase(job->state,&job->model,job->ops[0],parent);
    job->validated = bf_overlay_size(job->state);
    CHECK(job->validated == job->model.count);
    CHECK(bf_state_begin(job->state));
    open_frame(&job->model);
    phase(job->state,&job->model,job->ops[1],parent);
}

/* Compare the reads of the overlay with the state now. The first stale one decides. */
static BfTurn judge(const Job *job, const Model *parent, size_t validated, Word *tag)
{
    size_t i;
    for (i = 0; i < job->model.count; ++i) {
        size_t n = job->model.order[i];
        if (same(job->model.initial+n,current(parent,n))) continue;
        *tag = bf_read_tag(leaves[n].space,&leaves[n].address,key_of(n));
        return validated && i >= validated ? BF_RETRY_EXECUTE : BF_RESTART;
    }
    return BF_CURRENT;
}

static void settle(Job *job, BfState *parent, const Model *m)
{
    Word want = 0, got = 0;
    size_t before = bf_overlay_size(parent), i, n;
    BfTurn turn = judge(job,m,job->validated,&want);
    int written = 0;
    CHECK(bf_overlay_conflict(parent,job->state,job->validated,&got) == turn && got == want);
    CHECK(bf_overlay_check(parent,job->state,job->validated) == turn);
    CHECK(bf_overlay_current(parent,job->state) == (turn == BF_CURRENT));
    CHECK(bf_overlay_size(parent) == before);
    if (turn == BF_CURRENT) { ++tally.current; return; }
    if (turn == BF_RESTART) {
        ++tally.restart;
        attempt(job,m);
    } else {
        ++tally.retry;
        for (i = job->validated; i < job->model.count; ++i) {
            n = job->model.order[i];
            written |= !same(job->model.value+n,job->model.initial+n);
        }
        if (written) {
            CHECK(!bf_overlay_discard_suffix(job->state,job->validated));
            ++tally.pinned;
        }
        CHECK(!bf_overlay_discard_suffix(job->state,job->model.count+1));
        CHECK(bf_state_rollback(job->state));
        close_frame(&job->model,0);
        CHECK(bf_overlay_discard_suffix(job->state,job->validated));
        while (job->model.count > job->validated) {
            n = job->model.order[--job->model.count];
            job->model.seen[n] = job->model.touched[n] = 0;
        }
        CHECK(bf_overlay_size(job->state) == job->validated);
        CHECK(bf_state_begin(job->state));
        open_frame(&job->model);
        phase(job->state,&job->model,job->ops[1],m);
    }
    CHECK(bf_overlay_conflict(parent,job->state,job->validated,NULL) == BF_CURRENT);
}

static void publish(Job *job, BfState *parent, Model *m, BfState *serial)
{
    Stream reads;
    size_t i, n, before = m->count;
    settle(job,parent,m);
    CHECK(bf_state_commit(job->state) && bf_state_commit(job->state));
    close_frame(&job->model,1);
    close_frame(&job->model,1);
    memset(&reads,0,sizeof reads);
    CHECK(bf_state_reads(job->state,collect,&reads) && reads.count == job->model.count);
    CHECK(bf_state_begin(parent) && bf_state_begin(serial));
    open_frame(m);
    CHECK(bf_overlay_publish(parent,job->state));
    for (i = 0; i < job->model.count; ++i) {
        n = job->model.order[i];
        CHECK(reads.item[i].leaf == n && same(&reads.item[i].before,job->model.initial+n));
        see(m,n,base+n,1);
        m->value[n] = job->model.value[n];
    }
    tally.grown += before <= 24 && m->count > 24;
    tally.twice += before <= 48 && m->count > 48;
    phase(serial,NULL,job->ops[0],NULL);
    CHECK(bf_state_begin(serial));
    phase(serial,NULL,job->ops[1],NULL);
    CHECK(bf_state_commit(serial));
    compare(parent,m,serial);
    n = draw(5) != 0; /* An aborted transaction leaves its reads. */
    CHECK(n ? bf_state_commit(parent) && bf_state_commit(serial) :
              bf_state_rollback(parent) && bf_state_rollback(serial));
    close_frame(m,(int)n);
    compare(parent,m,serial);
    job->live = 0;
}

/* The reads for the OS add the class hash and nonce of each contract, and the
 * compiled hash of each declared class. The host can fail at any of them. */
static void hydrate(Model *m, long budget)
{
    size_t i, limit = m->count;
    for (i = 0; i < limit; ++i) {
        size_t n = m->order[i], k[2], j, count = 0;
        if (!m->touched[n]) continue;
        if (leaves[n].space == BF_DECLARED) k[count++] = n-1;
        else if (leaves[n].space != BF_COMPILED_HASH) {
            k[count++] = n/PER*PER+SLOTS+1;
            k[count++] = n/PER*PER+SLOTS;
        }
        for (j = 0; j < count; ++j) {
            if (!m->seen[k[j]] && budget >= 0 && !budget--) return;
            see(m,k[j],base+k[j],1);
        }
    }
}

static void witness(BfState *s, Model *m, BfState *serial)
{
    Stream a, b;
    Model full;
    size_t i, j, n = 0;
    long budget;
    int failed;
    full = *m;
    hydrate(&full,-1);
    do {
        budget = (long)draw(6);
        failed = (size_t)budget < full.count-m->count;
        memset(&a,0,sizeof a);
        faults = budget;
        CHECK(bf_state_os_reads(s,collect,&a) == !failed);
        faults = -1;
        hydrate(m,budget);
        CHECK(bf_overlay_size(s) == m->count);
        if (failed) CHECK(!a.count);
        tally.partial += (Word)(failed && budget);
        compare(s,m,NULL);
    } while (failed);
    CHECK(!memcmp(&full,m,sizeof full));
    for (i = 0; i < m->count; ++i) {
        j = m->order[i];
        if (!m->touched[j] || leaves[j].space == BF_DECLARED) continue;
        CHECK(n < a.count && a.item[n].leaf == j && same(&a.item[n].before,base+j));
        ++n;
    }
    CHECK(n == a.count);
    memset(&b,0,sizeof b);
    CHECK(bf_state_os_reads(serial,collect,&b) && equal_streams(&a,&b));
    if (n) {
        memset(&b,0,sizeof b);
        b.stop = 1+(int)draw(n);
        CHECK(!bf_state_os_reads(s,collect,&b));
    }
    compare(s,m,serial);
}

int main(int argc, char **argv)
{
    static Job jobs[WINDOW];
    static Model m;
    BfState *idle = NULL, *other = NULL, *parent, *serial;
    Word rounds = argc > 1 ? strtoul(argv[1],NULL,10) : 1500;
    size_t i, k, t;
    universe();
    for (i = 0; i < WINDOW; ++i) CHECK(jobs[i].state = bf_state_create(through,NULL));
    for (seed = 1; seed <= rounds; ++seed) {
        size_t outer, count = 4+draw(24);
        state = seed*0x9e3779b97f4a7c15UL|1;
        for (i = 0; i < 8; ++i) (void)draw(2);
        for (i = 0; i < LEAVES; ++i) {
            base[i] = draw(4) ? wide() : zero;
            if (leaves[i].space == BF_DECLARED) {
                base[i] = zero;
                base[i].limb[0] = draw(2);
            }
        }
        memset(&m,0,sizeof m);
        CHECK(parent = bf_state_take(&idle,host,base));
        CHECK(serial = bf_state_take(&other,host,base));
        for (i = 0; i < LEAVES; ++i) if (!draw(9)) {
            CHECK(bf_state_seed(parent,leaves[i].space,&leaves[i].address,key_of(i),base+i));
            CHECK(bf_state_seed(serial,leaves[i].space,&leaves[i].address,key_of(i),base+i));
            see(&m,i,base+i,0);
            ++tally.seeded;
        }
        for (i = 0; i < WINDOW; ++i) {
            jobs[i].live = 0;
            bf_overlay_clear(jobs[i].state);
            bf_state_release(&jobs[i].state,jobs[i].state);
            CHECK(jobs[i].state = bf_state_take(&jobs[i].state,through,parent));
        }
        CHECK(bf_state_begin(parent) && bf_state_begin(serial));
        open_frame(&m);
        for (t = 0; t < count; ++t) {
            /* Every free place starts at once. Jobs then wait for a random time,
             * while others and the savepoints of the parent change what they read. */
            for (i = 0; i < WINDOW; ++i) if (!jobs[i].live && draw(3)) {
                plan(jobs+i);
                attempt(jobs+i,&m);
                jobs[i].live = 1;
                ++tally.fresh;
            }
            k = draw(WINDOW);
            if (jobs[k].live) publish(jobs+k,parent,&m,serial);
            i = draw(8);
            if (!i && m.depth < DEPTH-1) {
                CHECK(bf_state_begin(parent) && bf_state_begin(serial));
                open_frame(&m);
            } else if (i < 3 && m.depth > 1) {
                CHECK(i == 1 ? bf_state_commit(parent) && bf_state_commit(serial) :
                               bf_state_rollback(parent) && bf_state_rollback(serial));
                close_frame(&m,i == 1);
                compare(parent,&m,serial);
            }
            if (!draw(12)) witness(parent,&m,serial);
        }
        witness(parent,&m,serial);
        /* Back out in reverse. Every value returns, in all limbs. The reads stay. */
        for (outer = m.depth; outer--;) {
            CHECK(bf_state_rollback(parent) && bf_state_rollback(serial));
            close_frame(&m,0);
            compare(parent,&m,serial);
        }
        CHECK(!m.depth && !memcmp(m.value,m.initial,sizeof m.value));
        CHECK(!bf_state_rollback(parent) && !bf_state_commit(parent));
        bf_state_release(&idle,parent);
        bf_state_release(&other,serial);
        parent = NULL;
    }
    for (i = 0; i < WINDOW; ++i) bf_state_destroy(jobs[i].state);
    bf_state_destroy(idle);
    bf_state_destroy(other);
    printf("Publication matched the model: %lu overlays, %lu current, %lu restarts, %lu retries "
           "(%lu refused with a write), %lu undone frames, %lu seeds, %lu failed OS reads, "
           "%lu + %lu growths\n",tally.fresh,tally.current,tally.restart,tally.retry,tally.pinned,
           tally.undone,tally.seeded,tally.partial,tally.grown,tally.twice);
    if (rounds >= 1000) CHECK(tally.restart > 1000 && tally.retry > 1000 && tally.pinned > 500 &&
                              tally.partial > 500 && tally.grown > 500 && tally.twice > 100);
    return 0;
}
