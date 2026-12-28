/* Admission and hashing against references that store nothing.
 *
 * The bouncer marks what the block has paid for and adds margins. The reference keeps
 * the list of admitted transactions and counts every set again from it, each time.
 * The hash cache is compared with the same function without a cache. */
#include "parallel_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr,"test_admission.c:%d: seed %lu: %s\n",__LINE__,seed,#e); exit(1); \
} } while (0)

typedef unsigned long Word;
enum { CONTRACTS = 5, SLOTS = 4, PER = SLOTS+2, CLASSES = 6,
       LEAVES = CONTRACTS*PER+CLASSES, CELLS = CONTRACTS*SLOTS, VISITS = 6, CALLS = 4,
       EVENTS = 3, BLOCK = 40 };
/* What one transaction touches. Leaves are contracts first, then compiled hashes. */
typedef struct {
    int changed[LEAVES], visited[CELLS], class_used[CLASSES];
} Item;
typedef struct {
    Item item[BLOCK];
    size_t count;
    BfBouncerWeights used;
} Reference;

static const Felt zero = {{0,0,0,0}};
static Word seed, state;
static struct { Word included, full, rejected, local, again, back, shared, moved, kept, stale; } tally;
static struct {
    BfClass image[CLASSES];
    int migrates[CLASSES], broken;
} host;
/* Gas per builtin in both kinds of gas, from the constants of 0.14.4 and 0.14.5. */
static const Word sierra_price[CVM_MUL_MOD+1] = {0,0,70,56,583,4050,491,4085,136189,0,10561,230,604};

static Word draw(Word n)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (state >> 11) % n;
}

static Felt number(Word n)
{
    Felt x;
    x = zero;
    x.limb[0] = n;
    return x;
}

/* Names that differ in one limb only. */
static Felt name(Word i)
{
    Felt x;
    x = number(0x100);
    if (i) x.limb[(i-1)%4] += i;
    return x;
}

static size_t class_index(const Felt *hash)
{
    size_t i;
    Felt x;
    for (i = 0; i < CLASSES; ++i) {
        x = name(i);
        if (!memcmp(&x,hash,sizeof x)) return i;
    }
    CHECK(!"a class that no call named");
    return 0;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    size_t i = class_index(hash);
    CHECK(ctx == &host);
    if (host.broken == 1) return 0;
    *out = host.image[i];
    if (host.broken == 2) out->hash_resources.steps = 0;
    if (host.broken == 3) { out->migrate = 1; out->compiled_hash_v2 = out->compiled_hash; }
    if (host.broken == 4) out->hash_resources.builtins[CVM_OUTPUT] = 1;
    return 1;
}

static void add(BfVmUsage *a, const BfVmUsage *b, Word times)
{
    size_t i;
    a->steps += times*b->steps;
    a->holes += times*b->holes;
    a->blake += times*b->blake;
    for (i = 0; i <= CVM_MUL_MOD; ++i) a->builtins[i] += times*b->builtins[i];
}

static Word builtins(const BfVmUsage *u, const BfBouncerConfig *c)
{
    Word sum = u->blake*(c ? c->capacity.proving_gas/c->blake_instances : 3334);
    size_t i;
    for (i = CVM_RANGE128; i <= CVM_MUL_MOD; ++i) if (i != CVM_ARENA)
        sum += u->builtins[i]*(c ? c->capacity.proving_gas/c->instances[i] : sierra_price[i]);
    return sum;
}

static Word steps(const BfVmUsage *u)
{
    return 100*u->steps + 10*u->holes + 1000*u->builtins[CVM_ARENA];
}

/* Whether an earlier transaction of the block has it. */
enum { CONTRACT, LEAF, VISIT, CLASS };
static int has(const Item *x, int what, size_t i)
{
    size_t j;
    if (what == LEAF)
        return x->changed[i] || (i >= CONTRACTS*PER && x->class_used[i-CONTRACTS*PER] &&
                                 host.migrates[i-CONTRACTS*PER]);
    if (what == VISIT) return x->visited[i];
    if (what == CLASS) return x->class_used[i];
    for (j = 0; j < PER; ++j) if (x->changed[i*PER+j]) return 1;
    return 0;
}

static int charged(const Reference *b, const Item *x, int what, size_t i, int margin)
{
    size_t n;
    if (!has(x,what,i)) return 0;
    if (margin) for (n = 0; n < b->count; ++n) if (has(b->item+n,what,i)) return 0;
    return 1;
}

/* The weights of one transaction from its sets. With margin set, without all that the
 * block has already paid for. */
static BfBouncerWeights weigh(const Reference *b, const Item *x, const BfReceipt *r,
                              const BfBouncerConfig *c, const BfSchedule *rules, int blob, int margin)
{
    BfBouncerWeights w;
    BfVmUsage os, vm, primitives, classes, visit;
    size_t i;
    Word trips = 0, words;
    memset(&w,0,sizeof w);
    memset(&classes,0,sizeof classes);
    memset(&visit,0,sizeof visit);
    visit.steps = 24*16;
    visit.builtins[CVM_PEDERSEN] = 24;
    for (i = 0; i < CONTRACTS; ++i) w.state_diff_size += 2*(Word)charged(b,x,CONTRACT,i,margin);
    for (i = 0; i < LEAVES; ++i) if (charged(b,x,LEAF,i,margin)) {
        size_t kind = i < CONTRACTS*PER ? i%PER : PER;
        if (kind < SLOTS) { w.state_diff_size += 2; ++trips; }
        else if (kind == SLOTS+1) ++w.state_diff_size;     /* class hash */
        else if (kind == PER) w.state_diff_size += 2;       /* compiled hash */
    }
    for (i = 0; i < CELLS; ++i) trips += (Word)charged(b,x,VISIT,i,margin);
    for (i = 0; i < CLASSES; ++i) if (charged(b,x,CLASS,i,margin)) {
        add(&classes,&host.image[i].hash_resources,1);
        if (host.migrates[i]) add(&classes,&host.image[i].migration_resources,1);
    }
    CHECK(bf_fee_os_at(rules,&r->usage,blob,&os) == BF_FEE_OK);
    add(&os,&visit,trips);
    vm = r->usage.vm;
    primitives = r->primitives;
    add(&vm,&os,1);
    add(&primitives,&os,1);
    w.sierra_gas = r->usage.sierra+steps(&vm)+builtins(&vm,NULL);
    words = builtins(&primitives,NULL);
    w.proving_gas = w.sierra_gas > words ? w.sierra_gas-words : 0;
    w.proving_gas += builtins(&primitives,c)+steps(&classes)+builtins(&classes,c);
    w.sierra_gas += steps(&classes)+builtins(&classes,NULL);
    w.n_txs = 1;
    w.receipt_l2_gas = r->bill.gas.l2;
    for (i = 0; i < r->nevents; ++i) w.n_events += r->calls[r->events[i].call].phase != BF_TRANSFER;
    words = 3*r->usage.messages+r->usage.payload_words;
    w.l1_gas = 20000*r->usage.messages + 375*4*r->usage.messages +
               256*(2*r->usage.messages+r->usage.payload_words);
    if (r->usage.kind == BF_FEE_L1_HANDLER) {
        words += 5+r->usage.calldata;
        w.l1_gas += 5000 + 375*5 + 256*(3+r->usage.calldata);
    }
    w.message_segment_length = words;
    w.l1_gas += 512*words;
    return w;
}

static int within(BfBouncerWeights *sum, const BfBouncerWeights *x, const BfBouncerWeights *max)
{
    Word *a = (Word *)sum;
    const Word *b = (const Word *)x, *m = (const Word *)max;
    size_t i;
    int ok = 1;
    for (i = 0; i < sizeof *sum/sizeof *a; ++i) {
        a[i] += b[i];
        ok &= a[i] <= m[i];
    }
    return ok;
}

static void usage(BfVmUsage *u, Word size)
{
    size_t i;
    memset(u,0,sizeof *u);
    u->steps = draw(1000*size);
    u->holes = draw(20*size);
    u->blake = draw(3)*draw(size);
    for (i = CVM_RANGE128; i <= CVM_MUL_MOD; ++i) if (!draw(3)) u->builtins[i] = draw(4*size);
}

static void admission(BfBouncer **slot, BfState **marks)
{
    static const char *const versions[] = {"0.14.4","0.14.5"};
    const BfSchedule *rules = bf_schedule(versions[seed%2]);
    BfBouncerConfig config;
    BfBouncer *b;
    BfState *s = bf_state_take(marks,NULL,NULL);
    Reference now, before;
    size_t i, n, rounds;
    Word serial = 1000, *cap = (Word *)&config.capacity;
    bf_bouncer_defaults(&config);
    /* One lane is tight. The proving prices follow from that capacity. */
    switch (draw(6)) {
    case 0: config.capacity.state_diff_size = 10+draw(60); break;
    case 1: config.capacity.sierra_gas = 2000000+draw(30000000); break;
    case 2: config.capacity.proving_gas = 20000000+draw(200000000); break;
    case 3: config.capacity.n_events = 1+draw(12); break;
    case 4: config.capacity.l1_gas = 30000+draw(300000); break;
    default: i = 5+2*draw(2); cap[i] = i == 5 ? 1+draw(12) : 500000+draw(4000000);
    }
    CHECK(s && (b = bf_bouncer_take(slot,&config)));
    memset(&now,0,sizeof now);
    memset(&host,0,sizeof host);
    for (i = 0; i < CLASSES; ++i) {
        Felt hash = name(i);
        BfClass *image = host.image+i;
        usage(&image->hash_resources,3);
        ++image->hash_resources.steps;
        image->compiled_hash = number(700+i);
        host.migrates[i] = image->migrate = !draw(3);
        if (image->migrate) {
            usage(&image->migration_resources,2);
            ++image->migration_resources.steps;
            image->compiled_hash_v2 = number(800+i);
        }
        CHECK(bf_state_seed(s,BF_COMPILED_HASH,&hash,NULL,&image->compiled_hash));
    }
    CHECK(bf_state_begin(s) && bf_bouncer_begin(b));
    before = now;
    rounds = 10+draw(BLOCK-10);
    for (n = 0; n < rounds; ++n) {
        BfReceipt r;
        BfCall calls[CALLS];
        BfEvent events[EVENTS];
        BfVisited visits[VISITS];
        BfBouncerWeights full, margin, a, want, got;
        BfStatus status, expected;
        Item item;
        int blob = (int)draw(2);
        memset(&r,0,sizeof r);
        memset(&item,0,sizeof item);
        memset(calls,0,sizeof calls);
        memset(events,0,sizeof events);
        CHECK(bf_state_begin(s));
        for (i = draw(5); i--;) {
            size_t leaf = draw(LEAVES), contract = leaf/PER;
            int cell = leaf < CONTRACTS*PER;
            BfSpace space = !cell ? BF_COMPILED_HASH : leaf%PER < SLOTS ? BF_STORAGE :
                            leaf%PER == SLOTS ? BF_NONCE : BF_CLASS_HASH;
            Felt address, key = name(leaf%PER), old, value = number(++serial);
            address = name(cell ? contract : leaf-CONTRACTS*PER);
            CHECK(bf_state_get(s,space,&address,space == BF_STORAGE ? &key : NULL,&old));
            CHECK(bf_state_set(s,space,&address,space == BF_STORAGE ? &key : NULL,&value));
            if (item.changed[leaf]) continue;
            /* A write that the same transaction takes back is no change. */
            if (!draw(4)) CHECK(bf_state_set(s,space,&address,space == BF_STORAGE ? &key : NULL,&old));
            else item.changed[leaf] = 1;
        }
        r.nvisited = draw(VISITS+1);
        r.visited = visits;
        for (i = 0; i < r.nvisited; ++i) {
            size_t cell = draw(CELLS);
            visits[i].address = name(cell/SLOTS);
            visits[i].key = name(cell%SLOTS);
            item.visited[cell] = 1;
        }
        r.status = draw(4) ? BF_INCLUDED : BF_REVERTED;
        r.ncalls = 1+draw(CALLS);
        r.calls = calls;
        for (i = 0; i < r.ncalls; ++i) {
            size_t c = draw(CLASSES);
            calls[i].class_hash = name(c);
            calls[i].phase = i+1 == r.ncalls ? BF_TRANSFER : i ? BF_EXECUTE : BF_VALIDATE;
            if (r.status != BF_REVERTED || calls[i].phase != BF_EXECUTE) item.class_used[c] = 1;
        }
        r.nevents = draw(EVENTS+1);
        r.events = events;
        for (i = 0; i < r.nevents; ++i) events[i].call = draw(r.ncalls);
        r.usage.kind = (int)draw(4);
        r.usage.calldata = draw(30);
        r.usage.messages = draw(3);
        r.usage.payload_words = r.usage.messages ? draw(9) : 0;
        r.usage.modified_contracts = draw(4);
        r.usage.storage_updates = draw(9);
        r.usage.sierra = draw(2) ? draw(3000000) : 0;
        r.bill.gas.l2 = draw(2000000);
        usage(&r.usage.vm,20);
        usage(&r.primitives,20);

        full = weigh(&now,&item,&r,&config,rules,blob,0);
        margin = weigh(&now,&item,&r,&config,rules,blob,1);
        tally.shared += (Word)(memcmp(&full,&margin,sizeof full) != 0);
        memset(&a,0,sizeof a);
        want = now.used;
        expected = !within(&a,&full,&config.capacity) ? BF_REJECTED :
                   !within(&want,&margin,&config.capacity) ? BF_FULL : BF_INCLUDED;
        /* First the same receipt with a fault. Nothing of it may remain. */
        if (!draw(3)) {
            BfReceipt bad;
            BfEvent wrong;
            bad = r;
            host.broken = 0;
            switch (draw(6)) {
            case 0: memset(&wrong,0,sizeof wrong); wrong.call = r.ncalls;
                    bad.events = &wrong; bad.nevents = 1; break;
            case 1: bad.usage.vm.builtins[CVM_OUTPUT] = 1; break;
            case 2: bad.usage.sierra = ULONG_MAX; break;
            default: host.broken = 1+(int)draw(4);
            }
            CHECK(bf_bouncer_try(b,s,2,rules,&bad,blob,resolve,&host) == BF_LOCAL);
            host.broken = 0;
            got = bf_bouncer_weights(b);
            CHECK(!memcmp(&got,&now.used,sizeof got));
            CHECK(bf_bouncer_try(b,s,2,NULL,&r,blob,resolve,&host) == BF_UNSUPPORTED);
            CHECK(bf_bouncer_try(b,s,2,bf_schedule("0.14.3"),&r,blob,resolve,&host) == BF_UNSUPPORTED);
            CHECK(bf_bouncer_try(b,s,1,rules,&r,blob,resolve,&host) == BF_INVALID);
            ++tally.local;
        }
        status = bf_bouncer_try(b,s,2,rules,&r,blob,resolve,&host);
        if (status != expected) fprintf(stderr,"transaction %lu: status %d, not %d\n",
                                        (Word)n,status,expected);
        CHECK(status == expected);
        if (status == BF_INCLUDED) {
            now.used = want;
            now.item[now.count++] = item;
            ++tally.included;
        } else if (status == BF_FULL) ++tally.full; else ++tally.rejected;
        got = bf_bouncer_weights(b);
        CHECK(!memcmp(&got,&now.used,sizeof got));
        if (status != BF_INCLUDED) {
            CHECK(bf_bouncer_try(b,s,2,rules,&r,blob,resolve,&host) == expected);
            ++tally.again;
        }
        CHECK(status == BF_INCLUDED ? bf_state_commit(s) : bf_state_rollback(s));
        if (!draw(16)) {
            /* The outer boundary. Its rollback also gives back the paid items. */
            int keep = (int)draw(2);
            CHECK(keep ? bf_bouncer_commit(b) && bf_state_commit(s) :
                         bf_bouncer_rollback(b) && bf_state_rollback(s));
            if (keep) before = now;
            else now = before;
            got = bf_bouncer_weights(b);
            CHECK(!memcmp(&got,&now.used,sizeof got));
            CHECK(bf_bouncer_begin(b) && bf_state_begin(s));
            tally.back += (Word)!keep;
        }
    }
    {
        /* Each migration of an admitted transaction once, and all of them or none. */
        BfCounts a, c;
        int queued[CLASSES], good = 1;
        Felt old[CLASSES], hash, v;
        for (i = 0; i < CLASSES; ++i) {
            queued[i] = 0;
            for (n = 0; n < now.count; ++n) queued[i] |= host.migrates[i] && now.item[n].class_used[i];
            hash = name(i);
            CHECK(bf_state_get(s,BF_COMPILED_HASH,&hash,NULL,old+i));
            if (queued[i]) good &= !memcmp(old+i,&host.image[i].compiled_hash,sizeof zero);
        }
        CHECK(bf_state_counts(s,0,&a));
        CHECK(bf_bouncer_finalize(b,s) == good);
        CHECK(bf_state_counts(s,0,&c) && (good || !memcmp(&a,&c,sizeof a)));
        for (i = 0; i < CLASSES; ++i) {
            hash = name(i);
            CHECK(bf_state_get(s,BF_COMPILED_HASH,&hash,NULL,&v));
            CHECK(!memcmp(&v,good && queued[i] ? &host.image[i].compiled_hash_v2 : old+i,sizeof v));
            if (queued[i]) ++*(good ? &tally.moved : &tally.kept);
        }
    }
    CHECK(bf_bouncer_commit(b) && bf_state_commit(s));
    bf_bouncer_release(slot,b);
    bf_state_release(marks,s);
}

/* One cache for all blocks, chains and policies, as a warm session has it. */
enum { WORDS = 6, ARRAYS = 5, POOL = 6 };
static void hashes(const CvmEngine *engine, Word rounds)
{
    static BfHashCache cache, copy;
    static Felt data[POOL][ARRAYS][WORDS];
    BfTx pool[POOL];
    Felt chain[2], sender, out, want, key, key2;
    Word i, invalid = 0, repeated = 0;
    size_t j, k;
    chain[0] = number(0x534e5f4d41494eUL);
    chain[1] = number(0x5345504f4c4941UL);
    memset(&cache,0,sizeof cache);
    cache.engine = engine;
    memset(pool,0,sizeof pool);
    state = 0x41c64e6dUL;
    for (j = 0; j < POOL; ++j) {
        BfTx *t = pool+j;
        for (k = 0; k < ARRAYS; ++k) for (i = 0; i < WORDS; ++i) data[j][k][i] = number(draw(3));
        t->kind = BF_INVOKE;
        t->version = 3;
        t->sender = name(j%3);
        t->calldata = data[j][0];
        t->signature = data[j][1];
        t->paymaster_data = data[j][2];
        t->account_deployment_data = data[j][3];
        t->proof_facts = data[j][4];
        t->calldata_len = WORDS;
        t->max_prices.l1 = t->max_prices.l2 = t->max_prices.data = number(5);
        t->bounds.l1 = t->bounds.l2 = t->bounds.data = 7;
    }
    for (seed = 1; seed <= rounds; ++seed) {
        BfTx *t = pool+draw(POOL), saved;
        Felt *price[3], word;
        Word *bound[3];
        int valid, spoil = -1;
        size_t at = draw(WORDS);
        price[0] = &t->max_prices.l1; price[1] = &t->max_prices.l2; price[2] = &t->max_prices.data;
        bound[0] = &t->bounds.l1; bound[1] = &t->bounds.l2; bound[2] = &t->bounds.data;
        k = (size_t)(t-pool);
        switch (draw(9)) {
        /* One part of the fee policy. The vector keeps its length and all else. */
        case 0: t->tip = draw(3); break;
        case 1: j = draw(t->l1_only ? 1 : 3); *bound[j] = 5+draw(3); break;
        case 2: j = draw(t->l1_only ? 1 : 3); price[j]->limb[draw(2)] = draw(3); break;
        case 3: /* Between the two encodings, with the same first three words. */
            if (t->version != 3) break;
            t->l1_only ^= 1;
            t->bounds.l2 = t->bounds.data = 0;
            t->max_prices.l2 = t->max_prices.data = zero;
            break;
        /* The caller's buffer changes under the same pointer. */
        case 4: data[k][draw(ARRAYS)][at].limb[draw(4)] ^= 1; break;
        case 5:
            t->calldata_len = t->kind == BF_DECLARE ? 0 : draw(WORDS+1);
            t->paymaster_data_len = draw(3);
            break;
        case 6: t->nonce = number(draw(4)); t->sender = name(draw(5)); break;
        case 7: t->proof_facts_len = t->kind == BF_INVOKE && t->version == 3 ? draw(3) : 0; break;
        default: /* Another kind of transaction with the same operands. */
            t->proof_facts_len = 0;
            t->kind = draw(2) ? BF_INVOKE : BF_DECLARE;
            t->calldata_len = t->kind == BF_DECLARE ? 0 : WORDS;
            t->class_hash = t->compiled_class_hash = t->kind == BF_DECLARE ? name(1) : zero;
            t->nonce_da_mode = draw(2);
        }
        saved = *t;
        word = data[k][0][at];
        if (!draw(4)) {
            spoil = (int)draw(7);
            switch (spoil) {
            case 0: t->tip = 1; t->l1_only = 2; break;
            case 1: t->max_prices.l1.limb[2] = 1; break;
            case 2: t->max_fee = number(1); break;
            case 3: t->version = 4; break;
            case 4: t->nonce.limb[3] = ULONG_MAX; break;
            case 5: t->paymaster_data = NULL; t->paymaster_data_len = 1; break;
            default: data[k][0][at].limb[3] = ULONG_MAX; t->calldata_len = WORDS;
            }
        }
        want = out = number(99);
        valid = bf_tx_hash(&want,t,chain+seed%2);
        CHECK(spoil < 0 ? valid : !valid);
        if (!valid) copy = cache;
        CHECK(bf_cached_hash(&cache,&out,t,chain+seed%2) == valid);
        CHECK(!memcmp(&out,&want,sizeof out));
        if (!valid) {
            CHECK(!memcmp(&copy,&cache,sizeof copy) && out.limb[0] == 99);
            ++invalid;
        }
        *t = saved;
        data[k][0][at] = word;
        CHECK(bf_tx_hash(&want,t,chain+seed%2) && bf_cached_hash(&cache,&out,t,chain+seed%2));
        CHECK(!memcmp(&out,&want,sizeof out));
        repeated += cache.cost_len == (t->l1_only ? 3U : 4U);
        /* Two accounts of one slot in the table of balance keys. */
        sender = name(draw(5));
        if (draw(2)) sender.limb[0] ^= 128;
        CHECK(bf_balance_key(&key,&sender) && bf_cached_key(&cache,&key2,&sender));
        CHECK(!memcmp(&key,&key2,sizeof key));
    }
    CHECK(invalid > rounds/8 && repeated > rounds/2);
    printf("%lu cached hashes equal the uncached ones, %lu malformed inputs left no trace\n",
           2*rounds,invalid);
}

/* A block's rules and the bouncer's own table of prices must not come apart. */
static void prices(void)
{
    static const char *const versions[] = {"0.14.4","0.14.5"};
    BfBouncerConfig config;
    BfVmUsage one, os[2];
    BfUsage u;
    Word sierra, proving;
    size_t i;
    bf_bouncer_defaults(&config);
    for (i = CVM_RANGE128; i <= CVM_MUL_MOD; ++i) if (i != CVM_ARENA) {
        memset(&one,0,sizeof one);
        one.builtins[i] = 1;
        CHECK(bf_class_gas(&config,&one,&sierra,&proving) && sierra == sierra_price[i]);
    }
    memset(&u,0,sizeof u);
    for (i = 0; i < 2; ++i) CHECK(bf_fee_os_at(bf_schedule(versions[i]),&u,0,os+i) == BF_FEE_OK);
    CHECK(os[0].steps == 4779 && os[1].steps == 4788);
}

int main(int argc, char **argv)
{
    Word rounds = argc > 1 ? strtoul(argv[1],NULL,10) : 3000;
    BfBouncer *slot = NULL;
    BfState *marks = NULL;
    CvmEngine *engine;
    size_t i;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine));
    prices();
    for (seed = 1; seed <= rounds; ++seed) {
        state = seed*0x9e3779b97f4a7c15UL|1;
        for (i = 0; i < 8; ++i) (void)draw(2);
        admission(&slot,&marks);
    }
    bf_bouncer_destroy(slot);
    bf_state_destroy(marks);
    printf("Admission matched the reference: %lu included, %lu full, %lu rejected, %lu faults, "
           "%lu with shared parts, %lu outer rollbacks, %lu classes moved, %lu refused\n",
           tally.included,tally.full,tally.rejected,tally.local,tally.shared,tally.back,
           tally.moved,tally.kept);
    if (rounds >= 1000) CHECK(tally.included > 5000 && tally.full > 5000 && tally.rejected > 1000 &&
        tally.local > 5000 && tally.shared > 5000 && tally.back > 500 && tally.moved > 500 && tally.kept > 100);
    hashes(engine,4*rounds);
    cvm_engine_destroy(engine);
    return 0;
}
