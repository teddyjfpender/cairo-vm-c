/* A remembered result belongs to the whole input. The hash functions are uninterpreted: a
 * function of all words of their input about which nothing else is known. So the proofs
 * hold for any formula that src/cache.c uses to find a slot, also for one that somebody
 * can make two inputs collide in. cache.py runs them and plants faults. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "pedersen.h"

/* Whole words, where CBMC's own versions go byte by byte. */
static void *copied(void *to, const void *from, size_t n)
{
    CvmWord *x = to;
    const CvmWord *y = from;
    size_t i;
    assert(n%sizeof *x == 0);
    for (i = 0; i < n/sizeof *x; ++i) x[i] = y[i];
    return to;
}

static int differ(const void *a, const void *b, size_t n)
{
    const CvmWord *x = a, *y = b;
    CvmWord d;
    size_t i;
    assert(n%sizeof *x == 0);
    d = 0;
    for (i = 0; i < n/sizeof *x; ++i) d |= x[i] ^ y[i];
    return d != 0;
}
/* Memory with a type, below. One set for each run of a proof. */
static void *room(size_t n, size_t size);
static void *unwritten(size_t bytes);
#undef calloc
#undef malloc
#define calloc room
#define malloc unwritten

/* The place of an entry is unknown to CBMC. Read as plain words there, 6.11 can take the
 * first word of a number for another one: its counterexample had two that differ and
 * compared as equal. So numbers of an entry are read and written as such, one to three.
 * Another size does not compile. For the same reason src/cache.c lets no
 * hash function write into a permutation: the result is complete in a local copy first. */
#define NUMBERS(n,least) sizeof(char[(n) == 3*sizeof(Felt) || (n) == 2*sizeof(Felt) || \
                                     (n) == (least)*sizeof(Felt) ? 1 : -1])
static int other(Felt x, Felt y)
{
    return ((x.limb[0] ^ y.limb[0]) | (x.limb[1] ^ y.limb[1]) |
            (x.limb[2] ^ y.limb[2]) | (x.limb[3] ^ y.limb[3])) != 0;
}
#undef memcmp
#undef memcpy
#define memcmp(a,b,n) ((void)NUMBERS(n,1), other(*(a),*(b)) || \
                       ((n) >= 2*sizeof(Felt) && other((a)[1],(b)[1])) || \
                       ((n) == 3*sizeof(Felt) && other((a)[2],(b)[2])))
#define memcpy(to,from,n) ((void)NUMBERS(n,2), (to)[0] = (from)[0], (to)[1] = (from)[1], \
                           (n) == 3*sizeof(Felt) ? (void)((to)[2] = (from)[2]) : (void)0)
/* Any number, and another one each time: the slot decides nothing. It also spares the solver
 * a dozen products of 64 bits, with which the largest proof took up to half an hour. */
extern CvmWord nondet_word(void);
#define CVM_SPREAD(k) ((void)(k), nondet_word())
#include "../../src/cache.c"
#undef memcmp
#undef memcpy
#define memcmp differ
#define memcpy copied
#include "../../src/builtin.c"

static void *room(size_t n, size_t size)
{
    static CvmCache cache;
    static Entry entries[PLACES];
    static CvmWord tags[PLACES], part_tags[2];
    static int tags_given;
    if (size == sizeof cache) return &cache;
    if (size == sizeof *entries) return n == PLACES ? entries : NULL;
    if (size != sizeof *tags) return NULL;
    /* The constructor requests permutation tags. The optional component
     * reservation requests distinct tags, even if both lengths are two. */
    if (tags_given) return n == 2 ? part_tags : NULL;
    tags_given = 1;
    return n == PLACES ? tags : NULL;
}

/* Unwritten permutations and component points of a new cache. */
extern Permutation nondet_permutation(void);
extern Part nondet_part(void);
static void *unwritten(size_t bytes)
{
    static Permutation permutations[PLACES];
    static Part parts[2];
    int i;
    if (bytes == sizeof parts) {
        for (i = 0; i < 2; ++i) parts[i] = nondet_part();
        return parts;
    }
    if (bytes != sizeof permutations) return NULL;
    for (i = 0; i < PLACES; ++i) permutations[i] = nondet_permutation();
    return permutations;
}

extern Felt nondet_felt(void);
extern _Bool nondet_bool(void);
extern _Bool __CPROVER_uninterpreted_valid(CvmWord, CvmWord, CvmWord, CvmWord);
extern CvmWord __CPROVER_uninterpreted_part(CvmWord, CvmWord, CvmWord, CvmWord, int);
extern CvmWord __CPROVER_uninterpreted_join(CvmWord, CvmWord);
extern CvmWord __CPROVER_uninterpreted_mix(int, int, CvmWord, CvmWord, CvmWord, CvmWord, CvmWord);

static Felt felt_of(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

int felt_valid(const Felt *x)
{
    return __CPROVER_uninterpreted_valid(x->limb[0],x->limb[1],x->limb[2],x->limb[3]);
}

static CvmWord part(const Felt *x, int side)
{
    return __CPROVER_uninterpreted_part(x->limb[0],x->limb[1],x->limb[2],x->limb[3],side);
}

void cvm_pedersen_part(CvmPoint *p, const Felt *x, int side, const CvmPedersenTable *table)
{
    (void)table;
    p->x = felt_of(part(x,side));
    p->y = p->z = felt_of(0);
}

void cvm_pedersen_combine(Felt *out, const CvmPoint *a, const CvmPoint *b)
{
    *out = felt_of(__CPROVER_uninterpreted_join(a->x.limb[0],b->x.limb[0]));
}

static Felt pair_hash(const Felt in[2])
{
    return felt_of(__CPROVER_uninterpreted_join(part(in,0),part(in+1,1)));
}

int cvm_pedersen_memo(Felt *out, const Felt in[2], const CvmPedersenTable *table,
                      PedersenPrefix *prefix)
{
    (void)table;
    (void)prefix;
    if (!felt_valid(in) || !felt_valid(in+1)) return 0;
    *out = pair_hash(in);
    return 1;
}

/* Output i of a builtin with n inputs, a chain over all of them. */
static Felt output(int kind, int i, const Felt *in, int n)
{
    CvmWord k;
    int j;
    k = 0;
    for (j = 0; j < n; ++j)
        k = __CPROVER_uninterpreted_mix(kind,i,k,in[j].limb[0],in[j].limb[1],in[j].limb[2],
                                        in[j].limb[3]);
    return felt_of(k);
}

int cvm_poseidon(Felt out[3], const Felt in[3])
{
    int i;
#ifdef REFUSE                   /* rows() has inputs outside the field too, but no such rule */
    if (!felt_valid(in) || !felt_valid(in+1) || !felt_valid(in+2)) return 0;
#endif
    for (i = 0; i < 3; ++i) out[i] = output(CVM_POSEIDON,i,in,3);
    return 1;
}

int cvm_ec_op_fast(Felt out[2], const Felt in[5], const CvmCurveTable *table, CvmBases *bases)
{
    int i;
    (void)table;
    (void)bases;
    for (i = 0; i < 2; ++i) out[i] = output(CVM_EC_OP,i,in,5);
    return 1;
}

static int equal(const Felt *a, const Felt *b)
{
    return !((a->limb[0] ^ b->limb[0]) | (a->limb[1] ^ b->limb[1]) |
             (a->limb[2] ^ b->limb[2]) | (a->limb[3] ^ b->limb[3]));
}

/* Two or three calls with any inputs, one cache with one or two places, with and without the
 * store of halves, and perhaps cleared in between. */
void pairs(void)
{
    static CvmWord something;
    static PairMemo memo;
    static Cvm v;
    CvmCache *cache;
    Felt in[2], out, want;
    int i, valid;
    v.pairs = &memo;
    if (nondet_bool()) v.table = (const CvmPedersenTable *)(const void *)&something;
    cache = cvm_cache_new(PLACES);
    assert(cache && (!HALVES || !cvm_cache_components(cache,1)));
    cvm_use_cache(&v,cache);
    for (i = 0; i < CALLS; ++i) {
        in[0] = nondet_felt();
        in[1] = nondet_felt();
        valid = felt_valid(in) && felt_valid(in+1);
        want = pair_hash(in);
        assert(!cvm_hash_pair(&v,&out,in) == !valid);
        assert(!valid || equal(&out,&want));
#ifdef HINT_COVER
        __CPROVER_cover(i == 1 && cache->hits == 1);
        __CPROVER_cover(i == 2 && cache->hits == 0 && valid);
#endif
        if (nondet_bool()) cvm_cache_clear(cache);
    }
}

/* The same for the permutations of a worker: calls with any inputs, also outside the
 * field, where the hash refuses and writes nothing. */
void states(void)
{
    CvmCache *cache;
    Felt in[3], out[3], want;
    int i, j, valid;
    cache = cvm_cache_new(PLACES);
    assert(cache);
    for (i = 0; i < CALLS; ++i) {
        for (j = 0; j < 3; ++j) in[j] = nondet_felt();
        valid = felt_valid(in) && felt_valid(in+1) && felt_valid(in+2);
        assert(!cvm_cached_poseidon(cache,out,in) == !valid);
        for (j = 0; j < 3 && valid; ++j) {
            want = output(CVM_POSEIDON,j,in,3);
            assert(equal(out+j,&want));
        }
#ifdef HINT_COVER
        __CPROVER_cover(i == 1 && valid);
        __CPROVER_cover(i == 1 && !valid);
#endif
        if (nondet_bool()) cvm_cache_clear(cache);
    }
}

/* Two segments of builtins with two rows each, of any content. FIRST and SECOND say
 * which. All rows are asked for, and each answer has to be that of its own row. */
void rows(void)
{
    static const int kinds[2] = {FIRST, SECOND};
    static ResultMemo results;
    static PairMemo memo;
    static CvmValue cells[2][2*7];
    static Segment segments[2];
    static Cvm v;
    CvmValue got;
    CvmAddr at;
    Felt in[5], want;
    int s, row, i, width, inputs;
    v.results = &results;
    v.pairs = &memo;
    v.segments = segments;
    v.count = 2;
    for (s = 0; s < 2; ++s) {
        segments[s].data = cells[s];
        segments[s].cap = segments[s].used = 2*7;
        segments[s].builtin = (CvmBuiltin)kinds[s];
        for (i = 0; i < 2*7; ++i) {
            cells[s][i].kind = CVM_FELT;
            cells[s][i].as.f = nondet_felt();
        }
    }
    for (row = 0; row < 2; ++row) for (s = 0; s < 2; ++s) {
        width = (int)layouts[kinds[s]].width;
        inputs = (int)layouts[kinds[s]].inputs;
        for (i = 0; i < inputs; ++i) in[i] = cells[s][row*width+i].as.f;
        want = kinds[s] == CVM_PEDERSEN ? pair_hash(in) :
            output(kinds[s],width-1-inputs,in,inputs);
        at.seg = s;
        at.off = (CvmWord)(row*width+width-1);
        if (cvm_deduce(&v,at,&got)) {
            /* Only a pair with a number outside the field has no hash. */
            assert(kinds[s] == CVM_PEDERSEN && !(felt_valid(in) && felt_valid(in+1)));
        } else assert(got.kind == CVM_FELT && equal(&got.as.f,&want));
    }
}
