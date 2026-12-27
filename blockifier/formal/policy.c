/* The last fee policy in the hash cache of tx.c, for two transactions in a row. The
 * runner renames poseidon in a copy of tx.c, and this file supplies an ideal hash: any
 * value for a new input, the same value for the same input, and nothing else is known
 * about it. So the result cannot follow from a property of Poseidon. */
#include "hash_internal.h"

extern unsigned long nondet_word(void);
static Felt poseidon(BfHashCache *cache, const Felt *data, size_t len);
#include "tx.c"

static Felt any_felt(void)
{
    Felt x;
    x.limb[0] = nondet_word();
    x.limb[1] = nondet_word();
    x.limb[2] = nondet_word();
    x.limb[3] = nondet_word();
    return x;
}

static int alike(const Felt *x, const Felt *y)
{
    return !((x->limb[0]^y->limb[0]) | (x->limb[1]^y->limb[1]) |
             (x->limb[2]^y->limb[2]) | (x->limb[3]^y->limb[3]));
}

/* What was hashed so far, and the policy hash that the last transaction hash took in. */
static struct { Felt in[4], out; size_t len; } asked[3];
static size_t count;
static Felt policy;

static Felt poseidon(BfHashCache *cache, const Felt *data, size_t len)
{
    static const Felt none;
    size_t i, j;
    (void)cache;
    if (len > 4) policy = data[3];
    if (len != 3 && len != 4) return none;
    for (i = 0; i < 3; ++i) {
        int equal = i < count && asked[i].len == len;
        for (j = 0; j < len; ++j) equal &= alike(asked[i].in+j,data+j);
        if (equal) return asked[i].out;
    }
    __CPROVER_assert(count < 3,"room for each input");
    for (j = 0; j < len; ++j) asked[count].in[j] = data[j];
    asked[count].len = len;
    asked[count].out = any_felt();
    /* An ideal hash has no collision. */
    for (i = 0; i < 3; ++i) __CPROVER_assume(i >= count || !alike(&asked[i].out,&asked[count].out));
    return asked[count++].out;
}

static Felt price(void)
{
    Felt x = any_felt();
    x.limb[2] = x.limb[3] = 0;
    return x;
}

/* Whether each of the two gives L1 gas only. Constants, one run for each pair. */
#ifndef FIRST
#define FIRST 0
#define SECOND 0
#endif
static BfTx transaction(int l1_only)
{
    BfTx t = {0};
    t.kind = BF_INVOKE;
    t.version = 3;
    t.tip = nondet_word();
    t.l1_only = l1_only;
    t.bounds.l1 = nondet_word();
    t.max_prices.l1 = price();
    if (!l1_only) {
        t.bounds.l2 = nondet_word();
        t.bounds.data = nondet_word();
        t.max_prices.l2 = price();
        t.max_prices.data = price();
    }
    return t;
}

void replaced(void)
{
    static BfHashCache cache;
    BfTx a = transaction(FIRST), b = transaction(SECOND);
    Felt chain[11] = {0}, id = any_felt(), cached;
    size_t before;
    (void)hash_v3(&cache,&a,chain,&id);
    before = count;
    (void)hash_v3(&cache,&b,chain,&id);
    cached = policy;
#ifdef HINT_COVER
#if FIRST == SECOND
    __CPROVER_cover(count == before);
#if FIRST
    __CPROVER_cover(count > before && a.tip == b.tip && a.bounds.l1 == b.bounds.l1 &&
                    a.max_prices.l1.limb[0] == b.max_prices.l1.limb[0]);
#else
    __CPROVER_cover(count > before && a.tip == b.tip &&
                    a.bounds.l1 == b.bounds.l1 && alike(&a.max_prices.l1,&b.max_prices.l1));
#endif
#else
    __CPROVER_cover(count > before && a.tip == b.tip &&
                    a.bounds.l1 == b.bounds.l1 && alike(&a.max_prices.l1,&b.max_prices.l1));
#endif
#endif
    __CPROVER_assert(cache.cost_len == (b.l1_only ? 3U : 4U),"the last policy is kept");
    (void)hash_v3(NULL,&b,chain,&id);
    __CPROVER_assert(alike(&cached,&policy),"the hash of this policy, as without a cache");
    before = count;
    (void)hash_v3(&cache,&b,chain,&id);
    __CPROVER_assert(alike(&cached,&policy) && count == before,"the same policy again");
}
