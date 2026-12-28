/* Block-level admission and class hash estimates for Starknet 0.14.4 and 0.14.5. */
#include "parallel_internal.h"
#include "fee_internal.h"
#include <stdlib.h>
#include <string.h>

typedef unsigned long Word;
typedef struct {
    Felt class_hash, v1, v2;
} Migration;

struct BfBouncer {
    BfBouncerWeights limit, used, snapshot;
    BfVmUsage prices;
    BfState *marks;
    Migration *pending;
    size_t length, capacity, saved;
    int outer, busy, finalized;
};

static const Felt zero = {{0, 0, 0, 0}};
static const BfVmUsage sierra_prices = {
    0, 0, 3334, {0, 0, 70, 56, 583, 4050, 491, 4085, 136189, 0, 10561, 230, 604}
};

static int same(const Felt *a, const Felt *b)
{
    return !memcmp(a->limb, b->limb, sizeof(a->limb));
}

static int add(Word *a, Word x)
{
    if (x > ULONG_MAX - *a) return 0;
    *a += x;
    return 1;
}

static int scale(Word *a, Word x, Word price)
{
    return (!price || x <= ULONG_MAX / price) && add(a, x * price);
}

static int accumulate(BfVmUsage *a, const BfVmUsage *b)
{
    int i;
    if (!add(&a->steps, b->steps) || !add(&a->holes, b->holes) ||
        !add(&a->blake, b->blake)) return 0;
    for (i = 0; i <= CVM_MUL_MOD; i++)
        if (!add(&a->builtins[i], b->builtins[i])) return 0;
    return 1;
}

/* Apply exactly the same sequence of hash inputs to the V1 (Poseidon)
 * and V2 (Blake) OS resource estimators. No hashes are executed here. */
static int hash_group(BfPricing pricing, BfVmUsage *v1, BfVmUsage *v2, Word small, Word large)
{
    Word n = small, words = 0, steps, checks;
    if (!add(&n, large) || !scale(&words, small, 2) || !scale(&words, large, 8))
        return 0;
    if (!scale(&v1->steps, n / 10, 55) ||
        !add(&v1->steps, ((n % 10) / 2) * 18 + (n % 2) * 3 + 21) ||
        !add(&v1->builtins[CVM_POSEIDON], n / 2 + 1)) return 0;
    if (pricing == BF_CHAINED_OS) {
        /* A full final block still belongs to the tail. There can be at
         * most large + 1 short runs, each containing at least one word.
         * Maximize incomplete chains subject to those counts. */
        Word runs = small <= large ? small : large + 1;
        Word prefix, padding;
        if (!words) return add(&v2->steps, 114);
        prefix = (words - 1) / 16;
        padding = 15 - (words - 1) % 16;
        steps = 107 + padding + (prefix == 0);
        if (!scale(&steps, small, 8) || !scale(&steps, large, 32) ||
            !scale(&steps, prefix, 6)) return 0;
        if (runs == 1 && !(small % 16)) {
            if (!scale(&steps, small / 16, 4)) return 0;
        } else if (!scale(&steps, runs, 5) ||
                   !scale(&steps, (small - runs) / 16, 4)) return 0;
        return add(&v2->steps, steps) && add(&v2->blake, prefix + 1) &&
               add(&v2->builtins[CVM_RANGE128], n) &&
               add(&v2->builtins[CVM_RANGE128], 3);
    }
    if (!words) return add(&v2->steps, 167);
    steps = words % 16 ? 192 : 216;
    checks = n;
    if (!scale(&steps, small, 18) || !scale(&steps, large, 50) ||
        !add(&checks, 3)) return 0;
    return add(&v2->steps, steps - (words / 16) * 26) &&
           add(&v2->builtins[CVM_RANGE128], checks) &&
           add(&v2->blake, words / 16 + (words % 16 != 0));
}

int bf_casm_resources(const Felt *code, size_t words, const CvmEntry *entries,
                      size_t count, const size_t *segments, size_t nsegments,
                      BfVmUsage *hash, BfVmUsage *migration)
{
    return bf_casm_resources_for(BF_PUBLIC_OS, code, words, entries, count,
                                 segments, nsegments, hash, migration);
}

int bf_casm_resources_for(BfPricing pricing,
                      const Felt *code, size_t words, const CvmEntry *entries,
                      size_t count, const size_t *segments, size_t nsegments,
                      BfVmUsage *hash, BfVmUsage *migration)
{
    BfVmUsage v1, v2;
    size_t i, j, pos = 0;
    Word groups[3] = {0, 0, 0};
    if (pricing != BF_PUBLIC_OS && pricing != BF_CHAINED_OS) return 0;
    if (!hash || !migration || hash == migration || !code || !words ||
        (count && !entries) || (nsegments && !segments) ||
        words > (size_t)-1 / sizeof(*code) ||
        count > (size_t)-1 / sizeof(*entries) ||
        nsegments > (size_t)-1 / sizeof(*segments)) return 0;
    memset(&v1, 0, sizeof(v1));
    memset(&v2, 0, sizeof(v2));
    v1.steps = v2.steps = 54 + 3 * 21 + 4 + (nsegments ? 15 : 0);
    if (pricing == BF_CHAINED_OS) v2.steps = 150 + (nsegments ? 23 : 0);
    for (i = 0; i < count; i++) {
        const CvmEntry *e = &entries[i];
        if (e->kind < CVM_EXTERNAL || e->kind > CVM_L1_HANDLER ||
            e->pc >= words || e->count > CVM_ENTRY_BUILTINS ||
            !felt_valid(&e->selector) ||
            !add(&v1.steps, 30) || !add(&v2.steps, pricing == BF_CHAINED_OS ? 36 : 34) ||
            !hash_group(pricing, &v1, &v2, 0, e->count)) return 0;
        groups[e->kind - 1]++;
    }
    for (i = 0; i < 3; i++)
        if (!hash_group(pricing, &v1, &v2, groups[i], 2 * groups[i])) return 0;
    for (i = 0; i < (nsegments ? nsegments : 1); i++) {
        size_t len = nsegments ? segments[i] : words;
        Word small = 0;
        if (len > words - pos) return 0;
        for (j = 0; j < len; j++) {
            const Felt *f = &code[pos++];
            if (!felt_valid(f)) return 0;
            if (!(f->limb[3] | f->limb[2] | f->limb[1] | (f->limb[0] >> 63)))
                small++;
        }
        if (nsegments && (!add(&v1.steps, 18) || !add(&v2.steps, 30))) return 0;
        if (!hash_group(pricing, &v1, &v2, small, len - small)) return 0;
    }
    if (pos != words ||
        (nsegments && !hash_group(pricing, &v1, &v2, nsegments, nsegments)) ||
        !hash_group(pricing, &v1, &v2, 0, 5) || !accumulate(&v1, &v2)) return 0;
    *hash = v2;
    *migration = v1;
    return 1;
}

int bf_cairo0_resources(size_t words, size_t entries, size_t builtins,
                        BfVmUsage *hash)
{
    BfVmUsage v;
    Word n = 1;
    memset(&v, 0, sizeof(v));
    if (!hash || !add(&n, words) || !add(&n, builtins) ||
        !scale(&n, entries, 2) || !scale(&v.steps, n, 8)) return 0;
    v.builtins[CVM_PEDERSEN] = n;
    *hash = v;
    return 1;
}

void bf_bouncer_defaults(BfBouncerConfig *config)
{
    static const BfBouncerConfig defaults = {
        {2500000, 3700, 10000, 4000, 5000000000UL, 600, 5000000000UL, 5800000000UL},
        {0, 0, 66666666, 33519553, 10500000, 2000000, 600000,
         130000, 10000, 0, 3000, 3000000, 3000000}, 1800000
    };
    if (config) *config = defaults;
}

static int proving_prices(const BfBouncerConfig *config, BfVmUsage *prices)
{
    int i;
    if (!config || !config->blake_instances) return 0;
    memset(prices, 0, sizeof(*prices));
    prices->blake = config->capacity.proving_gas / config->blake_instances;
    for (i = CVM_RANGE128; i <= CVM_MUL_MOD; i++) {
        if (i == CVM_ARENA) continue;
        if (!config->instances[i]) return 0;
        prices->builtins[i] = config->capacity.proving_gas / config->instances[i];
    }
    return 1;
}

BfBouncer *bf_bouncer_create(const BfBouncerConfig *config)
{
    return bf_bouncer_take(NULL, config);
}

BfBouncer *bf_bouncer_take(BfBouncer **slot, const BfBouncerConfig *config)
{
    BfBouncer *b;
    BfVmUsage prices;
    if (!proving_prices(config, &prices)) return NULL;
    if (slot && *slot) {
        b = *slot;
        *slot = NULL;
    } else {
        b = calloc(1, sizeof(*b));
        if (!b) return NULL;
    }
    if (!b->marks) b->marks = bf_state_create(NULL, NULL);
    if (!b->marks) {
        bf_bouncer_destroy(b);
        return NULL;
    }
    b->limit = config->capacity;
    b->prices = prices;
    return b;
}

void bf_bouncer_destroy(BfBouncer *b)
{
    if (!b || b->busy) return;
    bf_state_destroy(b->marks);
    free(b->pending);
    free(b);
}

void bf_bouncer_release(BfBouncer **slot, BfBouncer *b)
{
    if (!b) return;
    if (!slot || b->capacity > 1024) {
        bf_bouncer_destroy(b);
        return;
    }
    /* Marks and migration queue belong to a single candidate even on a
     * partial failure. Prices and limits are replaced on every checkout. */
    {
        BfState *marks = b->marks;
        b->marks = NULL;
        bf_state_release(&b->marks, marks);
    }
    memset(&b->used, 0, sizeof b->used);
    memset(&b->snapshot, 0, sizeof b->snapshot);
    b->length = b->saved = 0;
    b->outer = b->finalized = 0;
    *slot = b;
}

BfBouncerWeights bf_bouncer_weights(const BfBouncer *b)
{
    BfBouncerWeights empty;
    memset(&empty, 0, sizeof(empty));
    return b ? b->used : empty;
}

int bf_bouncer_begin(BfBouncer *b)
{
    if (!b || b->busy || b->outer || b->finalized || !bf_state_begin(b->marks))
        return 0;
    b->snapshot = b->used;
    b->saved = b->length;
    b->outer = 1;
    return 1;
}

int bf_bouncer_rollback(BfBouncer *b)
{
    if (!b || b->busy || !b->outer || !bf_state_rollback(b->marks)) return 0;
    b->used = b->snapshot;
    b->length = b->saved;
    b->outer = b->finalized = 0;
    return 1;
}

int bf_bouncer_commit(BfBouncer *b)
{
    if (!b || b->busy || !b->outer || !bf_state_commit(b->marks)) return 0;
    b->outer = 0;
    return 1;
}

int bf_bouncer_finalize(BfBouncer *b, BfState *state)
{
    size_t i;
    if (!b || b->busy || b->finalized || !bf_state_begin(state)) return 0;
    b->busy = 1;
    if (!bf_state_allocate_aliases(state)) {
        bf_state_rollback(state);
        b->busy = 0;
        return 0;
    }
    for (i = 0; i < b->length; i++) {
        Migration *m = &b->pending[i];
        Felt previous;
        if (!bf_state_get(state, BF_COMPILED_HASH, &m->class_hash, NULL, &previous) ||
            !same(&previous, &m->v1) ||
            !bf_state_set(state, BF_COMPILED_HASH, &m->class_hash, NULL, &m->v2)) {
            bf_state_rollback(state);
            b->busy = 0;
            return 0;
        }
    }
    b->busy = 0;
    b->finalized = bf_state_commit(state);
    return b->finalized;
}

static int queue(BfBouncer *b, const Felt *key, const BfClass *image)
{
    Migration *m;
    if (b->length == b->capacity) {
        size_t cap;
        if (b->capacity > (size_t)-1 / (2 * sizeof(*m))) return 0;
        cap = b->capacity ? b->capacity * 2 : 16;
        m = realloc(b->pending, cap * sizeof(*m));
        if (!m) return 0;
        b->pending = m;
        b->capacity = cap;
    }
    m = &b->pending[b->length++];
    m->class_hash = *key;
    m->v1 = image->compiled_hash;
    m->v2 = image->compiled_hash_v2;
    return 1;
}

/* Mark each key once per transaction and once per block, in a single
 * pass. A second state journal tracks membership separately from execution.
 * Each limb stores the most recent (1-based) transaction number. */
typedef struct {
    Word diff, traversals;
    BfVmUsage classes;
} Margins;

typedef struct {
    BfBouncer *b;
    Word tx;
    int shared;
    Margins full, extra;
} Trial;

enum { ERROR, REPEAT, NEW_TX, NEW_BLOCK };

static int mark(Trial *t, BfSpace space, const Felt *a, const Felt *k, int limb)
{
    Word previous;
    if (!bf_state_stamp(t->b->marks, space, a, k, limb, t->tx, &previous)) return ERROR;
    if (previous == t->tx) return REPEAT;
    if (!previous) return NEW_BLOCK;
    t->shared = 1;
    return NEW_TX;
}

static int note(Trial *t, int kind, Word words, Word traversals)
{
    if (kind == ERROR) return 0;
    if (kind == REPEAT) return 1;
    return add(&t->full.diff, words) && add(&t->full.traversals, traversals) &&
           (kind != NEW_BLOCK || (add(&t->extra.diff, words) &&
                                  add(&t->extra.traversals, traversals)));
}

static int change(void *ctx, BfSpace space, const Felt *address,
                  const Felt *key, const Felt *before, const Felt *after)
{
    Trial *t = ctx;
    (void)before;
    (void)after;
    if (space == BF_DECLARED) return 1;
    /* Contract modification and nonce share one two-word record. */
    if (space != BF_COMPILED_HASH &&
        !note(t, mark(t, BF_NONCE, address, NULL, 0), 2, 0)) return 0;
    if (space == BF_NONCE) return 1;
    return note(t, mark(t, space, address, key, 0),
                space == BF_CLASS_HASH ? 1 : 2, space == BF_STORAGE);
}

static int add_class(Trial *t, const Felt *key, BfResolve resolve, void *ctx)
{
    BfClass image;
    BfVmUsage cost;
    int kind = mark(t, BF_COMPILED_HASH, key, NULL, 1);
    if (kind == ERROR) return 0;
    if (kind == REPEAT) return 1;
    memset(&image, 0, sizeof(image));
    if (!resolve || resolve(ctx, key, &image) != 1 || !image.hash_resources.steps)
        return 0;
    cost = image.hash_resources;
    if (image.migrate) {
        if (!image.migration_resources.steps || !felt_valid(&image.compiled_hash) ||
            !felt_valid(&image.compiled_hash_v2) || same(&zero, &image.compiled_hash) ||
            same(&zero, &image.compiled_hash_v2) ||
            same(&image.compiled_hash, &image.compiled_hash_v2) ||
            !accumulate(&cost, &image.migration_resources)) return 0;
        if (kind == NEW_BLOCK && !queue(t->b, key, &image)) return 0;
        if (!note(t, mark(t, BF_COMPILED_HASH, key, NULL, 0), 2, 0)) return 0;
    }
    return accumulate(&t->full.classes, &cost) &&
           (kind != NEW_BLOCK || accumulate(&t->extra.classes, &cost));
}

static int gas(Word *out, const BfVmUsage *r, const BfVmUsage *prices, int steps)
{
    int i;
    if (r->builtins[CVM_NONE] || r->builtins[CVM_OUTPUT]) return 0;
    if (steps && (!scale(out, r->steps, 100) || !scale(out, r->holes, 10) ||
                  !scale(out, r->builtins[CVM_ARENA], 1000))) return 0;
    if (!scale(out, r->blake, prices->blake)) return 0;
    for (i = CVM_RANGE128; i <= CVM_MUL_MOD; i++)
        if (!scale(out, r->builtins[i], prices->builtins[i])) return 0;
    return 1;
}

int bf_class_gas(const BfBouncerConfig *config, const BfVmUsage *cost,
                 Word *sierra, Word *proving)
{
    BfVmUsage prices;
    Word s = 0, p = 0;
    if (!cost || !sierra || !proving || sierra == proving ||
        !proving_prices(config, &prices) || !gas(&s, cost, &sierra_prices, 1) ||
        !gas(&p, cost, &prices, 1)) return 0;
    *sierra = s;
    *proving = p;
    return 1;
}

static int weights(BfBouncerWeights *w, const BfReceipt *r, const BfVmUsage *os,
                   const BfVmUsage *prices, const Margins *m)
{
    BfVmUsage vm = r->usage.vm, primitives = r->primitives, common = *os;
    Word part = 0;
    w->state_diff_size = m->diff;
    /* Each Patricia traversal uses 24 levels, 16 steps and one Pedersen
     * per level. Price the physical primitives under both gas schedules. */
    if (!scale(&common.steps, m->traversals, 384) ||
        !scale(&common.builtins[CVM_PEDERSEN], m->traversals, 24) ||
        !accumulate(&vm, &common) || !accumulate(&primitives, &common)) return 0;
    w->sierra_gas = r->usage.sierra;
    if (!gas(&w->sierra_gas, &vm, &sierra_prices, 1) ||
        !gas(&part, &primitives, &sierra_prices, 0)) return 0;
    w->proving_gas = w->sierra_gas > part ? w->sierra_gas - part : 0;
    return gas(&w->proving_gas, &primitives, prices, 0) &&
           gas(&w->sierra_gas, &m->classes, &sierra_prices, 1) &&
           gas(&w->proving_gas, &m->classes, prices, 1);
}

static int base_weights(BfBouncerWeights *w, const BfReceipt *r)
{
    size_t i;
    const BfUsage *u = &r->usage;
    int inbound = u->kind == BF_FEE_L1_HANDLER;
    memset(w, 0, sizeof(*w));
    w->n_txs = 1;
    w->receipt_l2_gas = r->bill.gas.l2;
    for (i = 0; i < r->nevents; i++) {
        size_t call = r->events[i].call;
        if (call >= r->ncalls) return 0;
        if (r->calls[call].phase != BF_TRANSFER) w->n_events++;
    }
    /* Message L1 gas excludes SHARP and state DA costs. */
    w->message_segment_length = u->payload_words;
    return scale(&w->message_segment_length, u->messages, 3) &&
           (!inbound || (add(&w->message_segment_length, 5) &&
                         add(&w->message_segment_length, u->calldata))) &&
           scale(&w->l1_gas, w->message_segment_length, 512) &&
           scale(&w->l1_gas, u->messages, 20000 + 4 * 375 + 2 * 256) &&
           scale(&w->l1_gas, u->payload_words, 256) &&
           (!inbound || (add(&w->l1_gas, 5000 + 5 * 375 + 3 * 256) &&
                         scale(&w->l1_gas, u->calldata, 256)));
}

/* The output argument is a temporary. Never partially update b->used. */
static int fits(BfBouncerWeights *a, const BfBouncerWeights *x,
                const BfBouncerWeights *max)
{
#define FIT(field) (add(&a->field, x->field) && a->field <= max->field)
    return FIT(l1_gas) && FIT(message_segment_length) && FIT(n_events) &&
           FIT(state_diff_size) && FIT(sierra_gas) && FIT(n_txs) &&
           FIT(proving_gas) && FIT(receipt_l2_gas);
#undef FIT
}

static BfStatus check(Trial *t, BfState *s, size_t depth, const BfSchedule *rules, const BfReceipt *r,
                      int blob, BfResolve resolve, void *ctx)
{
    size_t i;
    BfBouncerWeights w, total;
    BfVmUsage os;
    BfBouncer *b = t->b;
    if (!bf_state_diff(s, depth, change, t) ||
        bf_fee_os_at(rules, &r->usage, blob, &os) != BF_FEE_OK) return BF_LOCAL;
    for (i = 0; i < r->nvisited; i++) {
        const BfVisited *v = &r->visited[i];
        if (!note(t, mark(t, BF_STORAGE, &v->address, &v->key, 1), 0, 1))
            return BF_LOCAL;
    }
    for (i = 0; i < r->ncalls; i++) {
        const BfCall *call = &r->calls[i];
        if (r->status == BF_REVERTED && call->phase == BF_EXECUTE) continue;
        if (!add_class(t, &call->class_hash, resolve, ctx)) return BF_LOCAL;
    }
    if (!base_weights(&w, r) ||
        !weights(&w, r, &os, &b->prices, &t->full)) return BF_LOCAL;
    memset(&total, 0, sizeof(total));
    if (!fits(&total, &w, &b->limit)) return BF_REJECTED;
    /* REPEAT contributes to neither margin. Without a prior transaction
     * touching a charged item, every contribution went to both margins.
     * The standalone limit still takes precedence over block capacity. */
    if (t->shared && !weights(&w, r, &os, &b->prices, &t->extra)) return BF_LOCAL;
    total = b->used;
    if (!fits(&total, &w, &b->limit)) return BF_FULL;
    b->used = total;
    return BF_INCLUDED;
}

BfStatus bf_bouncer_try(BfBouncer *b, BfState *state, size_t depth,
                        const BfSchedule *rules, const BfReceipt *r, int blob, BfResolve resolve, void *ctx)
{
    Trial t;
    size_t previous;
    BfStatus status;
    if (!b || b->busy || b->finalized || !state || !r ||
        (r->ncalls && !r->calls) || (r->nevents && !r->events) ||
        (r->nvisited && !r->visited) || !depth ||
        depth != bf_state_depth(state)) return BF_INVALID;
    if (!bf_schedule_known(rules) || !rules->candidate) return BF_UNSUPPORTED;
    if (b->used.n_txs == ULONG_MAX) return BF_FULL;
    if (!bf_state_begin(b->marks)) return BF_LOCAL;
    memset(&t, 0, sizeof(t));
    t.b = b;
    t.tx = b->used.n_txs + 1;
    b->busy = 1;
    previous = b->length;
    status = check(&t, state, depth, rules, r, blob, resolve, ctx);
    if (status == BF_INCLUDED) bf_state_commit(b->marks);
    else {
        bf_state_rollback(b->marks);
        b->length = previous;
    }
    b->busy = 0;
    return status;
}
