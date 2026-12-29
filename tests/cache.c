#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "ec.h"
#include "extra.h"
#include "internal.h"
#include "poseidon.h"
#include "curve_constants.h"

static void run(Cvm *v, const Felt pair[2])
{
    CvmAddr a = {2,0}, stop;
    CvmValue x, y;
    Felt result;
    cvm_reset(v);
    assert(!cvm_size(v,2));
    x.kind = CVM_FELT;
    x.as.f = pair[0];
    assert(!cvm_write(v,a,x));
    ++a.off;
    x.as.f = pair[1];
    assert(!cvm_write(v,a,x));
    ++a.off;
    assert(!cvm_deduce(v,a,&y));
    assert(cvm_pedersen(&result,pair));
    assert(y.kind == CVM_FELT && !memcmp(&y.as.f,&result,sizeof result));
    assert(!cvm_write(v,a,y));
    assert(!cvm_validate(v,2,&stop) && stop.off == 3);
}

static CvmValue compute(Cvm *v, long seg, size_t index, const Felt pair[2])
{
    CvmAddr a;
    CvmValue x, y;
    Felt expected;
    a.seg = seg;
    a.off = 3*index;
    x.kind = CVM_FELT;
    x.as.f = pair[0];
    assert(!cvm_write(v,a,x));
    ++a.off;
    x.as.f = pair[1];
    assert(!cvm_write(v,a,x));
    ++a.off;
    assert(!cvm_deduce(v,a,&y));
    assert(cvm_pedersen(&expected,pair));
    assert(y.kind == CVM_FELT && !memcmp(&y.as.f,&expected,sizeof expected));
    return y;
}

/* Use one slot to force collisions. Each pair of runs uses identical
 * inputs, including the run that supplies a wrong output. */
static void permutations(CvmProgram *program)
{
    Felt in[3], expected[3];
    size_t caps[3] = {1,0,6}, hits, misses;
    CvmAddr a = {2,0}, stop;
    CvmValue x;
    Cvm *v = cvm_new(program,caps,3,0);
    CvmCache *cache = cvm_cache_new(1);
    int i, j;
    assert(v && cache && !cvm_bind(v,2,CVM_POSEIDON));
    cvm_use_cache(v,cache);
    memset(in,0,sizeof in);
    for (i = 0; i < 26; ++i) {
        cvm_reset(v);
        if (i && !(i%2)) ++in[(i-2)/8].limb[((i-2)/2)%4];
        assert(cvm_poseidon(expected,in));
        for (j = 0; j < 3; ++j) {
            a.off = j;
            x.kind = CVM_FELT;
            x.as.f = in[j];
            assert(!cvm_write(v,a,x));
        }
        for (j = 0; j < 3; ++j) {
            a.off = 3+j;
            if (i%2) {
                x.as.f = expected[j];
                if (j == i%3) x.as.f.limb[0] ^= 1;
            } else {
                assert(!cvm_deduce(v,a,&x));
                assert(x.kind == CVM_FELT && !memcmp(&x.as.f,expected+j,sizeof(Felt)));
            }
            assert(!cvm_write(v,a,x));
        }
        if (i%2) assert(cvm_validate(v,2,&stop) == CVM_BUILTIN);
        else assert(!cvm_validate(v,2,&stop) && stop.off == 6);
        if (i == 13) cvm_cache_clear(cache);
    }
    cvm_cache_stats(cache,&hits,&misses);
    assert(!hits && !misses);
    cvm_free(v);
    cvm_cache_free(cache);
}

/* All inputs select the same slot. Check the direct implementation on
 * every limb, including in-place hits, cold misses and a refused input. */
static void hint_roots(void)
{
    CvmCache *cache = cvm_cache_new(1);
    CvmCurveTable *table = cvm_curve_table_new();
    Felt in, out, expected;
    int i, j;
    assert(cache && table);
    for (i = 0; i < 18; ++i) {
        memset(&in,0,sizeof in);
        in.limb[i%4] = 64UL*(unsigned long)i;
        assert(cvm_field_sqrt(&expected,&in));
        for (j = 0; j < 3; ++j) {
            out = in;
            assert(cvm_cached_field_sqrt(cache,&out,&out,table));
            assert(!memcmp(&out,&expected,sizeof out));
            if (j == 1) cvm_cache_clear(cache);
        }
        out = in;
        out.limb[3] |= 1UL << 60;
        assert(!cvm_cached_field_sqrt(cache,&out,&out,table));
        assert(cvm_cached_field_sqrt(cache,&out,&in,table));
        assert(!memcmp(&out,&expected,sizeof out));
    }
    cvm_curve_table_free(table);
    cvm_cache_free(cache);
}

/* Two calls with every pair of 64 inputs, with two places, and perhaps cleared in between.
 * The numbers differ in one word, or are outside the field, where the hash refuses. */
static void remembered(void)
{
    static Felt in[64][3], want[64][3];
    Felt number[4], out[3];
    CvmCache *cache;
    int valid[64], pair, k, i, j;
    memset(number,0,sizeof number);
    number[1].limb[0] = 1;
    number[2].limb[1] = 1;
    number[3].limb[3] = 1UL << 60;
    for (i = 0; i < 64; ++i) {
        for (j = 0; j < 3; ++j) in[i][j] = number[(i >> 2*j)%4];
        valid[i] = cvm_poseidon(want[i],in[i]);
        assert(valid[i] == (i%4 != 3 && i/4%4 != 3 && i/16 != 3));
    }
    cache = cvm_cache_new(2);
    assert(cache);
    for (pair = 0; pair < 2*64*64; ++pair) {
        for (k = 0; k < 2; ++k) {
            i = k ? pair/64%64 : pair%64;
            assert(cvm_cached_poseidon(cache,out,in[i]) == valid[i]);
            assert(!valid[i] || !memcmp(out,want[i],sizeof out));
            if (k || pair/4096) cvm_cache_clear(cache);
        }
    }
    cvm_cache_free(cache);
}

/* Nine keys differing only in a middle limb map to one eight-way set.
 * Run past the byte cursor's wrap, clear mid-set, and use the same
 * input and output buffer on both misses and hits. */
static void permutation_collisions(void)
{
    Felt in[9][3], want[9][3], state[3];
    CvmCache *cache;
    size_t n;
    int i, j, k;

    memset(in,0,sizeof in);
    for (i = 0; i < 9; ++i) {
        in[i][0].limb[0] = 13; /* last set at full capacity */
        in[i][1].limb[1] = i;
        assert(cvm_poseidon(want[i],in[i]));
    }
    for (n = 4; n <= 256; n *= 4) {
        cache = cvm_cache_new(n);
        assert(cache);
        for (i = 0; i < 270; ++i) {
            if (i == 259) cvm_cache_clear(cache);
            j = i%9;
            for (k = 0; k < 2; ++k) {
                memcpy(state,in[j],sizeof state);
                assert(cvm_cached_poseidon(cache,state,state));
                assert(!memcmp(state,want[j],sizeof state));
            }
        }
        cvm_cache_free(cache);
    }
}

/* A place that nobody wrote has whatever the heap held before. Make that an
 * input with a wrong hash: many heaps hand a block out again to the next that
 * asks for the same size. The input belongs into the second of two places, as
 * the heap itself may write to the start of a free block. */
static void unwritten(void)
{
    static const Felt in[3] = {{{3,0,0,0}}, {{0,0,0,0}}, {{0,0,0,0}}};
    void *(*volatile fill)(void *, const void *, size_t) = memcpy; /* or the compiler drops it */
    Felt places[2][6], want[3], out[3];
    CvmCache *cache;
    void *block;
    memset(places,0,sizeof places);
    memcpy(places[0],in,sizeof in);
    memcpy(places[1],in,sizeof in);
    assert(cvm_poseidon(want,in));
    block = malloc(sizeof places);
    assert(block);
    fill(block,places,sizeof places);
    free(block);
    cache = cvm_cache_new(2);
    assert(cache && cvm_cached_poseidon(cache,out,in) && !memcmp(out,want,sizeof out));
    cvm_cache_free(cache);
}

static void local_results(CvmProgram *program)
{
    Felt pair[2] = {{{0,0,0,0}}, {{1,0,0,0}}};
    size_t caps[4] = {1,0,99,3};
    CvmAddr a = {2,2}, stop;
    CvmValue expected, wrong;
    Cvm *v;
    v = cvm_new(program,caps,4,0);
    assert(v && !cvm_bind(v,2,CVM_PEDERSEN) && !cvm_bind(v,3,CVM_PEDERSEN));

    /* Two segments share an instance index. A high-limb difference
     * in either operand must yield a new result. */
    expected = compute(v,2,0,pair);
    assert(!cvm_write(v,a,expected));
    pair[1].limb[3] = 1;
    compute(v,3,0,pair);
    assert(!cvm_validate(v,2,&stop) && stop.off == 3);
    cvm_reset(v);
    compute(v,2,0,pair);
    pair[0].limb[3] = 1;
    compute(v,3,0,pair);

    /* A supplied but wrong value cannot replace a computed output. */
    pair[0].limb[3] = 0;
    expected = compute(v,2,0,pair);
    wrong = expected;
    wrong.as.f.limb[0] ^= 1;
    assert(!cvm_write(v,a,wrong));
    assert(cvm_validate(v,2,&stop) == CVM_BUILTIN);
    cvm_reset(v);
    /* Equal first limbs do not suffice for reuse. Vary both inputs,
       repeat row zero at row three, then supply a wrong repeated output. */
    memset(pair,0,sizeof pair);
    compute(v,2,0,pair);
    pair[0].limb[3] = 1;
    compute(v,2,1,pair);
    pair[0].limb[3] = 0;
    pair[1].limb[3] = 1;
    compute(v,2,2,pair);
    pair[1].limb[3] = 0;
    expected = compute(v,2,3,pair);
    assert(!cvm_validate(v,2,&stop) && stop.off == 12);
    a.off = 11;
    wrong = expected;
    wrong.as.f.limb[0] ^= 1;
    assert(!cvm_write(v,a,wrong));
    assert(cvm_validate(v,2,&stop) == CVM_BUILTIN);
    cvm_reset(v);

    /* Last memoized index and the first index outside the prefix. */
    compute(v,2,31,pair);
    pair[1].limb[2] = 1;
    compute(v,2,32,pair);
    assert(cvm_validate(v,2,&stop) == CVM_MISSING);
    cvm_free(v);
}

/* Independently exercise the complete group law used when a cached
 * input is zero or two contributions have the same affine x. */
static void components(CvmPedersenTable *table)
{
    CvmPoint p, q, infinity;
    Felt x, want, t;
    static const Felt one = {{1,0,0,0}}, two = {{2,0,0,0}}, zero = {{0,0,0,0}};

    cvm_pedersen_part(&p,&one,1,table);
    cvm_pedersen_part(&q,&two,1,table);
    cvm_pedersen_part(&infinity,&zero,1,table);
    felt_mul(&t,&q.z,&q.z);
    assert(felt_div(&want,&q.x,&t));
    cvm_pedersen_combine(&x,&p,&p);
    assert(!memcmp(&x,&want,sizeof x));
    cvm_pedersen_combine(&x,&infinity,&q);
    assert(!memcmp(&x,&want,sizeof x));
    cvm_pedersen_combine(&x,&q,&infinity);
    assert(!memcmp(&x,&want,sizeof x));
    q = p;
    felt_neg(&q.y,&p.y);
    cvm_pedersen_combine(&x,&p,&q);
    assert(!memcmp(&x,&zero,sizeof x));
    cvm_pedersen_combine(&x,&infinity,&infinity);
    assert(!memcmp(&x,&zero,sizeof x));
}

/* The first row chooses the cached high digit. Cover every signed
 * difference, including both endpoints and a change to the left key. */
static void prefixes(Cvm *v, CvmPedersenTable *table)
{
    Felt pair[2] = {{{123,4,5,6}}, {{0,0,0,0}}};
    CvmAddr stop;
    int i, j;

    cvm_use_table(v,table);
    for (i = 0; i < 9; ++i) {
        cvm_reset(v);
        pair[1].limb[3] = (unsigned long)i << 56;
        pair[1].limb[0] = 0;
        compute(v,2,0,pair);
        for (j = 0; j < 9; ++j) {
            pair[1].limb[3] = (unsigned long)j << 56;
            pair[1].limb[0] = 1;
            compute(v,2,1+j,pair);
        }
        pair[0].limb[3] ^= 1;
        compute(v,2,10,pair);
        assert(!cvm_validate(v,2,&stop) && stop.off == 33);
    }
    cvm_reset(v);
    cvm_use_table(v,NULL);
}

/* The first repeated right key selects that side on a miss. Run
 * every high-digit correction in both signs, then vary all four
 * limbs of the key. Exercise output/input aliasing and refusal. */
static void suffixes(CvmPedersenTable *table)
{
    PedersenPrefix memo;
    Felt pair[2], copy[2], expected;
    int i, j;

    for (i = 0; i <= 8; ++i) {
        memset(&memo, 0, sizeof memo);
        pair[0] = bases[0][0];
        pair[1] = bases[1][1];
        assert(cvm_pedersen_memo(&expected, pair, table, &memo));
        assert(memo.valid && memo.side == 0);
        pair[0].limb[0] = 23;
        pair[0].limb[3] = (unsigned long)i << 56;
        assert(cvm_pedersen(&expected, pair));
        assert(cvm_pedersen_memo(copy, pair, table, &memo));
        assert(!memcmp(copy, &expected, sizeof expected));
        assert(memo.valid && memo.side == 1);
        for (j = 0; j <= 8; ++j) {
            pair[0].limb[3] = (unsigned long)j << 56;
            assert(cvm_pedersen(&expected, pair));
            memcpy(copy, pair, sizeof copy);
            assert(cvm_pedersen_memo(copy+1, copy, table, &memo));
            assert(!memcmp(copy+1, &expected, sizeof expected));
        }
        memcpy(copy, pair, sizeof copy);
        copy[1].limb[3] = ~0UL;
        assert(!cvm_pedersen_memo(copy, copy, table, &memo));
        assert(!memcmp(copy, pair, sizeof *pair));
        for (j = 0; j < 4; ++j) {
            pair[1].limb[j] ^= 1;
            assert(cvm_pedersen(&expected, pair));
            assert(cvm_pedersen_memo(copy, pair, table, &memo));
            assert(!memcmp(copy, &expected, sizeof expected));
            ++pair[0].limb[0];
            assert(cvm_pedersen(&expected, pair));
            assert(cvm_pedersen_memo(copy, pair, table, &memo));
            assert(!memcmp(copy, &expected, sizeof expected));
            assert(memo.side == 1);
        }
    }
}

/* A rejected indirect step may request a builtin candidate exactly once.
 * For Pedersen the destination aliases the pointer supplying op0, so it
 * contradicts the felt output. EC_OP fails on coincident input points. */
static void rejected_probe(CvmBuiltin kind)
{
    static const Felt code[2] = {
        {{0x480080027fff7fffUL,0,0,0}}, {{0x480080057fff8000UL,0,0,0}}
    };
    size_t caps[3] = {1,2,7};
    CvmRegs r = {{0,0},1,1};
    CvmAddr a = {1,0};
    CvmValue x = {CVM_PTR,{{{0,0,0,0}}}};
    CvmProgram *p;
    CvmCache *cache;
    CvmBases *tables;
    Cvm *v;
    size_t n, hits, misses, built;
    int ec, fast, i;
    ec = kind == CVM_EC_OP;
    p = cvm_program(code+ec,1);
    v = cvm_new(p,caps,3,0);
    assert(p && v && !cvm_bind(v,2,kind));
    x.as.p.seg = 2;
    assert(!cvm_write(v,a,x));
    a.seg = 2;
    x.kind = CVM_FELT;
    for (; a.off < (ec ? 5UL : 2UL); ++a.off) {
        x.as.f = bases[0][a.off%2];
        if (a.off == 4) x.as.f = beta;
        assert(!cvm_write(v,a,x));
    }
    cvm_start(v,r);
    for (fast = 0; fast <= 1; ++fast) {
        cache = cvm_cache_new(1);
        tables = cvm_bases_new(1);
        assert(cache && tables);
        cvm_use_cache(v,cache);
        cvm_use_curve(v,NULL,tables);
        for (i = 0; i < 4; ++i) {
            assert(cvm_run(v,1,NULL,NULL,&n,fast) == (ec ? CVM_BUILTIN : CVM_ASSERT));
            assert(!n && !cvm_read(v,a).kind && !cvm_regs(v).pc.off);
            cvm_cache_stats(cache,&hits,&misses);
            cvm_bases_stats(tables,&n,&built);
            assert(hits == (ec ? 0 : (size_t)i) && misses == (size_t)!ec);
            assert(built == (size_t)(ec && i >= 2) && n == (size_t)(ec && i == 3));
        }
        cvm_use_cache(v,NULL);
        cvm_use_curve(v,NULL,NULL);
        cvm_cache_free(cache);
        cvm_bases_free(tables);
    }
    cvm_free(v);
    cvm_program_free(p);
}

int main(void)
{
    Felt pair[2] = {{{0,0,0,0}}, {{1,0,0,0}}};
    size_t caps[3] = {1,0,33};
    size_t hits, misses, left, right;
    unsigned long state = 218;
    CvmProgram *p;
    CvmCache *cache;
    CvmPedersenTable *table;
    int i, j;
    Cvm *v;
    p = cvm_program(pair,1);
    assert(p);
    local_results(p);
    permutations(p);
    unwritten();
    remembered();
    hint_roots();
    permutation_collisions();
    rejected_probe(CVM_PEDERSEN);
    rejected_probe(CVM_EC_OP);
    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_bind(v,2,CVM_PEDERSEN));
    assert(!cvm_cache_new(0) && !cvm_cache_new(3));
    cache = cvm_cache_new(1);
    assert(cache);
    cvm_use_cache(v,cache);
    run(v,pair);
    run(v,pair);
    /* Force every key into slot zero and change high limbs independently. */
    pair[1].limb[3] = 1;
    run(v,pair);
    pair[0].limb[2] = 1;
    run(v,pair);
    cvm_cache_stats(cache,&hits,&misses);
    assert(hits == 5 && misses == 3);
    cvm_cache_clear(cache);
    cvm_cache_stats(cache,&hits,&misses);
    assert(!hits && !misses);
    table = cvm_pedersen_table_new();
    assert(table);
    /* A one-entry pair cache forces misses under the same selector.
     * Exercise prefix reuse before installing the component tables. */
    components(table);
    suffixes(table);
    prefixes(v,table);
    cvm_cache_clear(cache);
    assert(cvm_cache_components(cache,0) && cvm_cache_components(cache,3));
    assert(cvm_cache_components(cache,(size_t)1 << 63));
    assert(!cvm_cache_components(cache,1));
    assert(cvm_cache_components(cache,1));
    cvm_use_table(v,table);
    /* Only one entry per side. Vary one side at a time, then reverse
     * roles so a key seen on the opposite side cannot be mistaken. */
    memset(pair,0,sizeof pair);
    run(v,pair);
    pair[1].limb[0] = 23;
    run(v,pair);
    pair[0].limb[0] = 23;
    run(v,pair);
    pair[1].limb[0] = 0;
    run(v,pair);
    cvm_cache_component_hits(cache,&left,&right);
    assert(left == 2 && right == 1);
    cvm_cache_clear(cache);
    cvm_cache_component_hits(cache,&left,&right);
    assert(!left && !right);
    run(v,pair);
    cvm_cache_component_hits(cache,&left,&right);
    assert(!left && !right);
    cvm_cache_stats(cache,&hits,&misses);
    assert(hits == 1 && misses == 1);
    for (i = 0; i <= 8; ++i)
        for (j = 0; j <= 8; ++j) {
            pair[0].limb[3] = (unsigned long)i << 56;
            pair[1].limb[3] = (unsigned long)j << 56;
            run(v,pair);
        }
    /* Full-width keys, alternating which component gets reused. */
    for (i = 0; i < 64; ++i) {
        for (j = 0; j < 4; ++j) {
            state = state * 6364136223846793005UL + 1;
            pair[i%2].limb[j] = state;
        }
        pair[i%2].limb[3] >>= 5;
        run(v,pair);
    }
    cvm_use_table(v,NULL);
    cvm_cache_clear(cache);
    run(v,pair);
    cvm_cache_component_hits(cache,&left,&right);
    assert(!left && !right);
    cvm_use_cache(v,NULL);
    cvm_cache_free(cache);
    prefixes(v,table);
    cvm_pedersen_table_free(table);

    /* The immutable public prefix also works with both component caches. */
    table = cvm_pedersen_table_for_prefix(pair);
    cache = cvm_cache_new(8);
    assert(table && cache && !cvm_cache_components(cache,8));
    cvm_use_table(v,table);
    cvm_use_cache(v,cache);
    run(v,pair);
    pair[1].limb[3] ^= 1;
    run(v,pair);
    pair[0].limb[3] ^= 1;
    run(v,pair);
    cvm_cache_component_hits(cache,&left,&right);
    assert(left == 1 && right == 1);
    cvm_use_table(v,NULL);
    cvm_use_cache(v,NULL);
    cvm_cache_free(cache);
    cvm_pedersen_table_free(table);
    run(v,pair);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
