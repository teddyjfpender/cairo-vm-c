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
#define CVM_SPREAD(k) ((void)(k), place ? place-1 : nondet_word())
#define CVM_ROOT_SLOT(k) ((void)(k), (place-1) & 63)
/* One more than the slot that a proof goes through, or zero for an unknown one. */
static size_t place;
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
extern CvmWord __CPROVER_uninterpreted_mix(int, CvmWord, CvmWord, CvmWord, CvmWord, CvmWord);

/* How often a result was computed. */
static int computed;

/* The proofs for any number of calls look at one input: `the`, which is any. Its result is
 * `answer`, any too, and ok[i] says whether its number i is in the field. What the
 * functions make of another input is unknown each time. A cache is right for all inputs
 * if it is right for this one, whichever it is. That needs one comparison for each place,
 * where an uninterpreted function needs one for each two places. */
static int chosen;
static Felt the[5];
static _Bool ok[5];
static CvmWord answer, half[2];
extern _Bool nondet_yes(void);

static int equal(const Felt *a, const Felt *b)
{
    return !((a->limb[0] ^ b->limb[0]) | (a->limb[1] ^ b->limb[1]) |
             (a->limb[2] ^ b->limb[2]) | (a->limb[3] ^ b->limb[3]));
}

static int is_the(const Felt *in, int n)
{
    int i, same = 1;
    for (i = 0; i < n; ++i) same &= equal(in+i,the+i);
    return same;
}

static void choose(void)
{
    int i, j;
    chosen = 1;
    for (i = 0; i < 5; ++i) {
        the[i] = nondet_felt();
        ok[i] = nondet_yes();
        for (j = 0; j < i; ++j) __CPROVER_assume(!equal(the+i,the+j) || ok[i] == ok[j]);
    }
    answer = nondet_word();
    half[0] = nondet_word();
    half[1] = nondet_word();
}

static Felt felt_of(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

int felt_valid(const Felt *x)
{
    int i;
    if (chosen) {
        for (i = 0; i < 3; ++i) if (equal(x,the+i)) return ok[i];
        return nondet_yes();
    }
    return __CPROVER_uninterpreted_valid(x->limb[0],x->limb[1],x->limb[2],x->limb[3]);
}

static CvmWord part(const Felt *x, int side)
{
    if (chosen) return equal(x,the+side) ? half[side] : nondet_word();
    return __CPROVER_uninterpreted_part(x->limb[0],x->limb[1],x->limb[2],x->limb[3],side);
}

void cvm_pedersen_part(CvmPoint *p, const Felt *x, int side, const CvmPedersenTable *table)
{
    CvmPoint all;
    (void)table;
    all.x = felt_of(part(x,side));
    all.y = all.z = felt_of(0);
    *p = all;
}

static CvmWord join(CvmWord a, CvmWord b)
{
    if (chosen) return a == half[0] && b == half[1] ? answer : nondet_word();
    return __CPROVER_uninterpreted_join(a,b);
}

void cvm_pedersen_combine(Felt *out, const CvmPoint *a, const CvmPoint *b)
{
    CvmPoint left = *a, right = *b;     /* whole, see NUMBERS */
    *out = felt_of(join(left.x.limb[0],right.x.limb[0]));
}

static Felt pair_hash(const Felt in[2])
{
    return felt_of(join(part(in,0),part(in+1,1)));
}

int cvm_pedersen_memo(Felt *out, const Felt in[2], const CvmPedersenTable *table,
                      PedersenPrefix *prefix)
{
    (void)table;
    (void)prefix;
    ++computed;
    if (!felt_valid(in) || !felt_valid(in+1)) return 0;
    *out = pair_hash(in);
    return 1;
}

/* Output i of a builtin with n inputs: a chain over all of them, and the number of the
 * output beside it. */
static Felt output(int kind, int i, const Felt *in, int n)
{
    Felt x;
    CvmWord k;
    int j;
    k = 0;
    if (chosen) k = is_the(in,n) ? answer : nondet_word();
    else for (j = 0; j < n; ++j)
        k = __CPROVER_uninterpreted_mix(kind,k,in[j].limb[0],in[j].limb[1],in[j].limb[2],
                                        in[j].limb[3]);
    x = felt_of(k);
    x.limb[1] = (CvmWord)i;
    return x;
}

int cvm_poseidon(Felt out[3], const Felt in[3])
{
    int i;
    ++computed;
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
    ++computed;
    for (i = 0; i < 2; ++i) out[i] = output(CVM_EC_OP,i,in,5);
    return 1;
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

/* ---- Any number of calls ------------------------------------------------
 *
 * The proofs above start from an empty cache and end after a few calls. These start
 * from any cache that keeps the rule below, make one call, and show that the rule still
 * holds. The rule holds in an empty cache, whose tags are zero. So it holds after any
 * number of calls and clears, in a cache with this many places. One call is also a much
 * smaller question for the solver than three.
 *
 * The rule: no tag is ahead of the generation, and what lies under a tag of this
 * generation is the result of the whole input beside it. It is asked for one input,
 * which may be any, see `the`. */
#ifndef PARTS
#define PARTS 1                 /* places for each side, a power of two */
#endif
#ifndef PROBES
#define PROBES 1                /* how many places are looked at */
#endif
#ifndef SLOT                    /* where the search begins, and how many places are taken there */
#define SLOT 0
#define TAKEN 0
#endif
#ifndef SIDE
#define SIDE 0
#endif
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif
extern size_t nondet_size(void);

static CvmCache kept;
static Entry kept_entries[PLACES];
static Permutation kept_permutations[PLACES];
static CvmWord kept_tags[PLACES], kept_part_tags[2*PARTS];
static Part kept_parts[2*PARTS];

/* The generation of these proofs. The code only asks whether a tag is equal to it. With a
 * number the solver knows which place is free. For the arithmetic see `emptied`. */
enum { CURRENT = 7 };
extern CvmCache nondet_cache(void);
extern Entry nondet_entry(void);

static CvmCache *any_cache(void)
{
    size_t i;
    kept = nondet_cache();
    for (i = 0; i < PLACES; ++i) {
        kept_entries[i] = nondet_entry();
        kept_permutations[i] = nondet_permutation();
        kept_tags[i] = nondet_word();
    }
    for (i = 0; i < 2*PARTS; ++i) {
        kept_parts[i] = nondet_part();
        kept_part_tags[i] = nondet_word();
    }
    kept.entries = kept_entries;
    kept.permutations = kept_permutations;
    kept.perm_tags = kept_tags;
    kept.parts = kept_parts;
    kept.part_tags = kept_part_tags;
    kept.mask = kept.perm_mask = PLACES-1;
    kept.part_mask = PARTS-1;
    kept.generation = CURRENT;
    choose();
    computed = 0;
    return &kept;
}

/* Outputs 0 to n-1 of the chosen input. */
static int are_answers(const Felt *out, int n)
{
    Felt x = felt_of(answer);
    int i, same = 1;
    for (i = 0; i < n; ++i) {
        x.limb[1] = (CvmWord)i;
        same &= equal(out+i,&x);
    }
    return same;
}

/* Each rule reads its entry whole and from the array itself, see NUMBERS. */
static int permutation_kept(size_t i)
{
    Permutation p = kept_permutations[i];
    CvmWord tag = kept_tags[i];
    if (tag != kept.generation) return tag < kept.generation;
    return !is_the(p.input,3) || (ok[0] && ok[1] && ok[2] && are_answers(p.output,3));
}

/* One call, for each place that the cursor can point to on its own. Were the place unknown,
 * the solver would divide by the size of an entry at every access, and need more than 5 GB. */
void kept_states(void)
{
    CvmCache *cache = any_cache();
    Felt in[3], out[3];
    size_t i;
    int j, same, valid = ok[0] && ok[1] && ok[2], found;
    place = 1+SLOT;                     /* the first of its set */
    cache->perm_next[SLOT/PERM_WAYS] = TAKEN;
    for (i = 0; i < PLACES; ++i) __CPROVER_assume(permutation_kept(i));
    for (j = 0; j < 3; ++j) in[j] = nondet_felt();
    same = is_the(in,3);
    found = cvm_cached_poseidon(cache,out,in);
    assert(!same || !found == !valid);
    assert(!same || !found || are_answers(out,3));
    for (i = 0; i < PLACES; ++i) assert(permutation_kept(i));
    COVER(same && valid && !computed);
    COVER(!same && found && computed && is_the(kept_permutations[PLACES-1].input,3));
    COVER(same && !valid);
}

static int pair_kept(size_t i)
{
    Entry e = kept_entries[i];
    if (e.generation != kept.generation) return e.generation < kept.generation;
    return !is_the(e.pair,2) || (ok[0] && ok[1] && are_answers(&e.output,1));
}

static int part_kept(size_t i)
{
    Part p = kept_parts[i];
    CvmWord tag = kept_part_tags[i];
    Felt x = felt_of(half[i >= PARTS]);
    if (tag != kept.generation) return tag < kept.generation;
    return !equal(&p.key,the+(i >= PARTS)) || equal(&p.point.x,&x);
}

/* A search begins at slot. The first `taken` places are current, the next one is free, and
 * the others are unknown. With these known the solver knows where a new entry goes. */
static void kept_pair(size_t slot, size_t taken, int halves)
{
    static CvmWord something;
    static PairMemo memo;
    static Cvm v;
    CvmCache *cache = any_cache();
    Felt in[2], out;
    size_t i;
    int same, valid = ok[0] && ok[1], found;
    place = 1+slot;
    for (i = 0; i <= taken && i < PROBES; ++i)
        kept_entries[(slot+i) & (PLACES-1)].generation = CURRENT-(i == taken);
    if (halves) kept_part_tags[0] = kept_part_tags[PARTS] = nondet_bool() ? CURRENT : CURRENT-1;
    for (i = 0; i < PLACES; ++i) __CPROVER_assume(pair_kept(i));
    for (i = 0; i < 2*PARTS; ++i) __CPROVER_assume(part_kept(i));
    cache->hits = cache->part_hits[0] = cache->part_hits[1] = 0;
    v.pairs = &memo;
    v.table = halves ? (const CvmPedersenTable *)(const void *)&something : NULL;
    cvm_use_cache(&v,cache);
    in[0] = nondet_felt();
    in[1] = nondet_felt();
    same = is_the(in,2);
    found = cvm_hash_pair(&v,&out,in);
    assert(!same || !found == !valid);
    assert(!same || !found || are_answers(&out,1));
    for (i = 0; i < PLACES; ++i) assert(pair_kept(i));
    for (i = 0; i < 2*PARTS; ++i) assert(part_kept(i));
    COVER(same && valid && cache->hits);
    COVER(same && valid && !cache->hits);
    COVER(same && !valid);
}

/* The hash of a whole pair, and the two halves in a cache with one place for each. */
void kept_pairs(void)
{
    kept_pair(SLOT,TAKEN,0);
}

void kept_joined(void)
{
    kept_pair(0,TAKEN,1);
}

/* One half, on either side. */
void kept_halves(void)
{
    enum { side = SIDE, slot = SLOT, taken = TAKEN };
    CvmCache *cache = any_cache();
    const CvmPoint *p;
    CvmPoint got;
    Felt x, want;
    size_t i;
    place = 1+slot;
    for (i = 0; i <= taken && i < PROBES; ++i)
        kept_part_tags[(size_t)side*PARTS+((slot+i) & (PARTS-1))] = CURRENT-(i == taken);
    for (i = 0; i < 2*PARTS; ++i) __CPROVER_assume(part_kept(i));
    cache->part_hits[0] = cache->part_hits[1] = 0;
    x = nondet_felt();
    p = lookup_part(cache,&x,side,NULL);
    got = *p;
    want = felt_of(half[side]);
    assert(!equal(&x,the+side) || equal(&got.x,&want));
    for (i = 0; i < 2*PARTS; ++i) assert(part_kept(i));
    COVER(cache->part_hits[side] && equal(&x,the+side));
    COVER(!cache->part_hits[side] && equal(&x,the+side));
}

/* A root, or that there is none. The function may leave anything behind when it refuses. */
int cvm_field_sqrt_fast(Felt *out, const Felt *in, const CvmCurveTable *table)
{
    (void)table;
    ++computed;
    *out = nondet_felt();
    if (!is_the(in,1)) return nondet_yes();
    if (ok[0]) *out = felt_of(answer);
    return ok[0];
}

static int root_kept(size_t i)
{
    HintRoot e = kept.roots[i];
    if (e.generation != kept.generation) return e.generation < kept.generation;
    return !is_the(&e.input,1) || (ok[0] && are_answers(&e.output,1));
}

void kept_roots(void)
{
    enum { slot = SLOT, ROOTS = sizeof kept.roots/sizeof *kept.roots };
    static CvmWord something;
    CvmCache *cache = any_cache();
    Felt in, out;
    size_t i;
    int found, same;
    place = 1+slot;
    for (i = 0; i < ROOTS; ++i) __CPROVER_assume(root_kept(i));
    in = nondet_felt();
    same = is_the(&in,1);
    found = cvm_cached_field_sqrt(nondet_bool() ? cache : NULL,&out,&in,
                                  (const CvmCurveTable *)(const void *)&something);
    assert(!same || !found == !ok[0]);
    assert(!same || !found || are_answers(&out,1));
    for (i = 0; i < ROOTS; ++i) assert(root_kept(i));
    COVER(same && found && !computed);
    COVER(same && found && computed);
    COVER(same && !found);
}

/* After a clear nothing is current, in no table, also when the generation wraps. */
void emptied(void)
{
    CvmCache *cache = any_cache();
    size_t r, e, p, s;
    CvmWord before = nondet_word();
    __CPROVER_assume(before);
    cache->generation = before;
    r = nondet_size();
    e = nondet_size();
    p = nondet_size();
    s = nondet_size();
    __CPROVER_assume(r < sizeof kept.roots/sizeof *kept.roots && e < PLACES && p < PLACES && s < 2*PARTS);
    __CPROVER_assume(kept.roots[r].generation <= before && kept_entries[e].generation <= before &&
                     kept_tags[p] <= before && kept_part_tags[s] <= before);
    cvm_cache_clear(cache);
    assert(cache->generation);
    assert(kept.roots[r].generation < cache->generation);
    assert(kept_entries[e].generation < cache->generation);
    assert(kept_tags[p] < cache->generation);
    assert(kept_part_tags[s] < cache->generation);
    assert(!cache->hits && !cache->misses && !cache->part_hits[0] && !cache->part_hits[1]);
    COVER(before == ~0UL);
    COVER(before != ~0UL);
}

/* The small tables of one VM, which hold what was computed in this run. */
extern ResultMemo nondet_results(void);
extern PairMemo nondet_pairs(void);
static ResultMemo results_kept;
static PairMemo pairs_kept;

static int result_kept(size_t i)
{
    InstanceResult r = results_kept.slots[i];
    return results_kept.kind[i] != FIRST || !is_the(r.input,FIRST == CVM_POSEIDON ? 3 : 5) ||
        are_answers(r.output,FIRST == CVM_POSEIDON ? 3 : 2);
}

static int memo_kept(size_t i)
{
    PairResult p = pairs_kept.slots[i];
    return !(pairs_kept.valid >> i & 1) || !is_the(p.input,2) ||
        (ok[0] && ok[1] && are_answers(&p.output,1));
}

/* Row 0 or 1 of one builtin, after any run of any builtins. */
#ifndef ROW
#define ROW 0
#endif
void kept_rows(void)
{
    static CvmValue cells[2*7];
    static Segment segments[1];
    static Cvm v;
    CvmValue got;
    CvmAddr at;
    Felt in[5], want;
    size_t k;
    int same, row = ROW, i, width = (int)layouts[FIRST].width, inputs = (int)layouts[FIRST].inputs;
    choose();
    results_kept = nondet_results();
    pairs_kept = nondet_pairs();
    /* The rule for this builtin is all that the proof needs. */
    if (FIRST == CVM_PEDERSEN) for (k = 0; k < 2; ++k) __CPROVER_assume(memo_kept(k));
    else for (k = 0; k < CVM_RESULTS; ++k) __CPROVER_assume(result_kept(k));
    computed = 0;
    v.results = &results_kept;
    v.pairs = &pairs_kept;
    v.segments = segments;
    v.count = 1;
    segments[0].data = cells;
    segments[0].cap = segments[0].used = 2*7;
    segments[0].builtin = FIRST;
    for (i = 0; i < 2*7; ++i) {
        cells[i].kind = CVM_FELT;
        cells[i].as.f = nondet_felt();
    }
    for (i = 0; i < inputs; ++i) in[i] = cells[row*width+i].as.f;
    same = is_the(in,inputs);
    want = felt_of(answer);
    want.limb[1] = (CvmWord)(width-1-inputs);
    at.seg = 0;
    at.off = (CvmWord)(row*width+width-1);
    if (cvm_deduce(&v,at,&got)) assert(FIRST == CVM_PEDERSEN && (!same || !ok[0] || !ok[1]));
    else assert(got.kind == CVM_FELT && (!same || equal(&got.as.f,&want)));
    for (k = 0; k < (FIRST == CVM_PEDERSEN ? 2 : CVM_RESULTS); ++k)
        assert(FIRST == CVM_PEDERSEN ? memo_kept(k) : result_kept(k));
    COVER(same && !computed);
    COVER(same && computed);
}
