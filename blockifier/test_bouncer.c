#define _POSIX_C_SOURCE 200809L
#include "blockifier.h"
#include <stdio.h>
#include <time.h>
#include <assert.h>
#include <string.h>

/* Both versions that the bouncer knows. */
#define V "0.14.4"
static const Felt zero = {{0, 0, 0, 0}}, one = {{1, 0, 0, 0}};
static const Felt two = {{2, 0, 0, 0}}, three = {{3, 0, 0, 0}};

static void resources(void)
{
    static const Felt code[] = {{{1, 0, 0, 0}}, {{1UL << 63, 0, 0, 0}}};
    static const size_t segments[] = {1, 1};
    CvmEntry e;
    BfVmUsage h, m;
    assert(bf_cairo0_resources(10, 3, 2, &h));
    assert(h.steps == 8 * 19 && h.builtins[CVM_PEDERSEN] == 19);
    assert(!bf_cairo0_resources(ULONG_MAX / 8, 0, 0, &h));
    assert(!bf_cairo0_resources(1, ULONG_MAX, 1, &h));
    assert(bf_casm_resources(code, 2, NULL, 0, NULL, 0, &h, &m));
    /* Three empty groups, one small and one large felt, five final hashes. */
    assert(h.steps == 121 + 3 * 167 + 260 + 390);
    assert(h.blake == 4 && h.builtins[CVM_RANGE128] == 13);
    assert(m.steps == 1272 + 283 && m.builtins[CVM_POSEIDON] == 8);
    assert(bf_casm_resources_for(BF_CHAINED_OS, code, 2, NULL, 0, NULL, 0, &h, &m));
    assert(h.steps == 150 + 3 * 114 + 159 + 287);
    assert(h.blake == 4 && h.builtins[CVM_RANGE128] == 13);
    assert(m.steps == h.steps + 283 && m.builtins[CVM_POSEIDON] == 8);
    assert(!bf_casm_resources_for((BfPricing)2, code, 2, NULL, 0, NULL, 0, &h, &m));
    memset(&e, 0, sizeof(e));
    e.kind = CVM_EXTERNAL;
    e.count = 2;
    assert(bf_casm_resources(code, 2, &e, 1, segments, 2, &h, &m));
    assert(h.steps == 2282 && h.blake == 10 && h.builtins[CVM_RANGE128] == 34);
    assert(m.steps == 2282 + 490 && m.builtins[CVM_POSEIDON] == 14);
    assert(!bf_casm_resources(code, 2, &e, 1, segments, 1, &h, &m));
    assert(!bf_casm_resources(code, 1, &e, 1, segments, 2, &h, &m));
    assert(!bf_casm_resources(code, 1, &e, 1, NULL, 1, &h, &m));
    e.kind = 0;
    assert(!bf_casm_resources(code, 1, &e, 1, NULL, 0, &h, &m));
}

static int resolve(void *ctx, const Felt *key, BfClass *image)
{
    int *n = ctx;
    ++*n;
    if (key->limb[0] == 0) return 0;
    image->hash_resources.steps = 7;
    if (key->limb[0] == 3) {
        image->compiled_hash = one;
        image->compiled_hash_v2 = two;
        image->migrate = 1;
        image->migration_resources.steps = 11;
    }
    return 1;
}

static void marginal(void)
{
    BfBouncerConfig config;
    BfBouncer *b;
    BfBouncerWeights w;
    BfState *s = bf_state_create(NULL, NULL);
    BfReceipt r;
    BfVisited keys[3];
    BfCall calls[2];
    BfEvent events[2];
    int n = 0;
    bf_bouncer_defaults(&config);
    config.capacity.state_diff_size = 7;
    config.capacity.receipt_l2_gas = 100;
    b = bf_bouncer_create(&config);
    assert(s && b);
    memset(&r, 0, sizeof(r));
    memset(calls, 0, sizeof(calls));
    memset(events, 0, sizeof(events));
    r.usage.kind = BF_FEE_INVOKE;
    r.usage.messages = 1;
    r.usage.payload_words = 2;
    r.bill.gas.l2 = 50;
    calls[0].phase = BF_EXECUTE;
    calls[1].phase = BF_TRANSFER;
    calls[0].class_hash = calls[1].class_hash = one;
    r.calls = calls;
    r.ncalls = 2;
    events[1].call = 1;
    r.events = events;
    r.nevents = 2;
    keys[0].address = keys[1].address = keys[2].address = three;
    keys[0].key = keys[1].key = one;
    keys[2].key = two;
    r.visited = keys;
    r.nvisited = 3;
    assert(bf_state_begin(s) && bf_bouncer_begin(b));
    assert(!bf_bouncer_begin(b));
    assert(bf_state_set(s, BF_STORAGE, &three, &one, &one));
    assert(bf_state_set(s, BF_CLASS_HASH, &three, NULL, &one));
    assert(bf_state_set(s, BF_NONCE, &three, NULL, &one));
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, resolve, &n) == BF_INCLUDED);
    assert(n == 1);
    w = bf_bouncer_weights(b);
    /* Per tx OS and class hash plus two visits and one modified key. */
    assert(w.sierra_gas == 507201 + 700 + 3 * (38400 + 24 * 4050));
    assert(w.proving_gas == 587813 + 700 + 3 * (38400 + 24 * 2500));
    assert(w.n_events == 1 && w.message_segment_length == 5);
    assert(w.l1_gas == 5 * 512 + 20000 + 4 * 375 + 4 * 256);
    assert(w.state_diff_size == 5 && w.n_txs == 1 && w.receipt_l2_gas == 50);
    assert(bf_bouncer_rollback(b));
    assert(!bf_bouncer_weights(b).sierra_gas);
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, resolve, &n) == BF_INCLUDED);
    assert(bf_bouncer_weights(b).sierra_gas == w.sierra_gas);
    assert(bf_state_commit(s) && bf_state_begin(s));
    /* Cancellation across transactions remains charged to the block.
     * The formerly read-only cell gets its first update traversal. */
    assert(bf_state_set(s, BF_STORAGE, &three, &one, &zero));
    assert(bf_state_set(s, BF_STORAGE, &three, &two, &two));
    r.bill.gas.l2 = 51;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, resolve, &n) == BF_FULL);
    assert(bf_bouncer_weights(b).state_diff_size == 5);
    r.bill.gas.l2 = 50;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, resolve, &n) == BF_INCLUDED);
    assert(bf_bouncer_weights(b).sierra_gas == w.sierra_gas + 507201 + 135600);
    assert(bf_bouncer_weights(b).state_diff_size == 7);
    assert(bf_state_set(s, BF_STORAGE, &one, &one, &one));
    /* Eight words would never fit, even in an otherwise empty block. */
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, resolve, &n) == BF_REJECTED);
    assert(bf_bouncer_weights(b).n_txs == 2);
    bf_state_destroy(s);
    bf_bouncer_destroy(b);
}

static void migration(void)
{
    BfBouncerConfig c;
    BfBouncer *b;
    BfState *s = bf_state_create(NULL, NULL);
    BfReceipt r;
    BfCall call;
    int n = 0;
    Felt f;
    bf_bouncer_defaults(&c);
    b = bf_bouncer_create(&c);
    assert(b && s && bf_state_begin(s));
    memset(&r, 0, sizeof(r));
    memset(&call, 0, sizeof(call));
    r.calls = &call;
    r.ncalls = 1;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, resolve, &n) == BF_LOCAL);
    call.class_hash = three;
    assert(bf_bouncer_begin(b));
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, resolve, &n) == BF_INCLUDED);
    assert(bf_bouncer_weights(b).state_diff_size == 2);
    assert(bf_bouncer_weights(b).sierra_gas == 507201 + 1800);
    assert(bf_bouncer_commit(b) && bf_state_commit(s));
    /* A mismatch must undo even the earlier alias writes. */
    assert(!bf_bouncer_finalize(b, s));
    assert(bf_state_get(s, BF_STORAGE, &two, &zero, &f) && !f.limb[0]);
    assert(bf_state_set(s, BF_COMPILED_HASH, &three, NULL, &one));
    assert(bf_bouncer_finalize(b, s));
    assert(bf_state_get(s, BF_STORAGE, &two, &zero, &f) && f.limb[0] == 128);
    assert(bf_state_get(s, BF_COMPILED_HASH, &three, NULL, &f) && f.limb[0] == 2);
    assert(!bf_bouncer_begin(b) && !bf_bouncer_finalize(b, s));
    bf_state_destroy(s);
    bf_bouncer_destroy(b);
}

static void marginal_visits(void)
{
    BfBouncerConfig c;
    BfBouncer *b;
    BfState *s = bf_state_create(NULL, NULL);
    BfReceipt r;
    BfVisited keys[2];
    BfBouncerWeights first, second, third;
    bf_bouncer_defaults(&c);
    b = bf_bouncer_create(&c);
    assert(b && s && bf_state_begin(s));
    memset(&r, 0, sizeof r);
    r.usage.kind = BF_FEE_INVOKE;
    r.visited = keys;
    r.nvisited = 2;
    keys[0].address = keys[1].address = three;
    keys[0].key = keys[1].key = one;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_INCLUDED);
    first = bf_bouncer_weights(b);
    keys[0].key = keys[1].key = two;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_INCLUDED);
    second = bf_bouncer_weights(b);
    assert(second.sierra_gas == 2 * first.sierra_gas);
    assert(second.proving_gas == 2 * first.proving_gas);
    /* One old key and one new key cost exactly one traversal. */
    keys[1].key = three;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_INCLUDED);
    third = bf_bouncer_weights(b);
    assert(third.sierra_gas == 3 * first.sierra_gas);
    assert(third.proving_gas == 3 * first.proving_gas);
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_INCLUDED);
    assert(bf_bouncer_weights(b).sierra_gas < 4 * first.sierra_gas);
    assert(bf_bouncer_weights(b).proving_gas < 4 * first.proving_gas);
    bf_state_destroy(s);
    bf_bouncer_destroy(b);
}

static void boundaries(void)
{
    BfBouncerConfig c;
    BfBouncer *b;
    BfState *s = bf_state_create(NULL, NULL);
    BfReceipt r;
    BfBouncerWeights w;
    memset(&r, 0, sizeof(r));
    bf_bouncer_defaults(&c);
    c.instances[CVM_RANGE96] = 0;
    assert(!bf_bouncer_create(&c));
    bf_bouncer_defaults(&c);
    c.capacity.n_txs = 1;
    c.capacity.l1_gas = 7 * 512 + 5000 + 5 * 375 + 5 * 256;
    b = bf_bouncer_create(&c);
    assert(b && s && bf_state_begin(s));
    r.usage.kind = BF_FEE_L1_HANDLER;
    r.usage.calldata = 3;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_REJECTED);
    r.usage.calldata = 2;
    r.usage.sierra = ULONG_MAX;
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_LOCAL);
    r.usage.sierra = 0;
    r.primitives.blake = 1000;
    /* Negative step contribution saturates at zero. */
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_INCLUDED);
    w = bf_bouncer_weights(b);
    assert(w.proving_gas == 1000 * 2777 + 19 * 75 + 13 * 2500);
    assert(w.l1_gas == c.capacity.l1_gas && w.message_segment_length == 7);
    assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_FULL);
    bf_state_destroy(s);
    bf_bouncer_destroy(b);
}

static void class_gas(void)
{
    BfBouncerConfig c;
    BfVmUsage cost;
    unsigned long s = 0, p = 0;
    bf_bouncer_defaults(&c);
    memset(&cost, 0, sizeof(cost));
    cost.steps = 8;
    cost.blake = 2;
    cost.builtins[CVM_POSEIDON] = 1;
    assert(bf_class_gas(&c, &cost, &s, &p));
    assert(s == 800 + 2 * 3334 + 491 && p == 800 + 2 * 2777 + 8333);
    cost.steps = ~0UL;
    assert(!bf_class_gas(&c, &cost, &s, &p));
    assert(s == 7959 && p == 14687);
    cost.steps = 8;
    c.blake_instances = 0;
    assert(!bf_class_gas(&c, &cost, &s, &p));
}

/* Revisit a wide set over several transactions while paying for each
 * traversal once per block. Include cold bouncer setup and teardown. */
static void bench(void)
{
    enum { VISITS = 1024, LENGTH = 24, RUNS = 75 };
    static BfVisited keys[VISITS];
    BfReceipt r;
    BfBouncerConfig c;
    BfBouncer *b;
    BfState *s;
    size_t i, j, k;
    struct timespec before, after;
    unsigned long digest = 0, ns;
    memset(&r, 0, sizeof r);
    bf_bouncer_defaults(&c);
    r.usage.kind = BF_FEE_INVOKE;
    r.nvisited = VISITS;
    r.visited = keys;
    for (i = 0; i < VISITS; ++i) {
        keys[i].address.limb[0] = 17 + i % 8;
        keys[i].key.limb[0] = i;
    }
    s = bf_state_create(NULL, NULL);
    assert(s && bf_state_begin(s));
    assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &before) == 0);
    for (k = 0; k < RUNS; ++k) {
        b = bf_bouncer_create(&c);
        assert(b && bf_bouncer_begin(b));
        for (j = 0; j < LENGTH; ++j) {
            assert(bf_bouncer_try(b, s, 1, bf_schedule(V), &r, 0, NULL, NULL) == BF_INCLUDED);
            digest += bf_bouncer_weights(b).sierra_gas;
        }
        assert(bf_bouncer_commit(b));
        bf_bouncer_destroy(b);
    }
    assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID, &after) == 0);
    ns = (after.tv_sec - before.tv_sec) * 1000000000UL + after.tv_nsec - before.tv_nsec;
    assert(digest == 261349942500UL);
    printf("%lu ns for %d visits, gas checksum %lu\n", ns, RUNS * LENGTH * VISITS, digest);
    bf_state_destroy(s);
}

int main(int argc, char **argv)
{
    class_gas();
    resources();
    marginal();
    marginal_visits();
    migration();
    boundaries();
    if (argc == 2 && !strcmp(argv[1], "--bench")) bench();
    return 0;
}
