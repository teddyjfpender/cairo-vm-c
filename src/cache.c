#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "pedersen.h"
#include "poseidon.h"
#include "poseidon_batch.h"

/* Spreads the bits of a number that selects a slot. Any function would do, since
 * the whole input is compared: formal/source/cache.c puts an unknown one here, and
 * another one for the slot of a root. */
#ifndef CVM_SPREAD
#define CVM_SPREAD(k) ((k) * 0x9e3779b97f4a7c15UL)
#define CVM_ROOT_SLOT(k) ((k) & 63)
#endif

/* Small result cache with eight adjacent probes. The index is only a prediction.
 * On a hit compare *both full canonical inputs* before returning. */
typedef struct {
    CvmWord generation;
    Felt pair[2];
    Felt output;
} Entry;

typedef struct {
    Felt key;
    CvmPoint point;
} Part;

typedef struct { Felt input[3], output[3]; } Permutation;

typedef struct {
    CvmWord generation;
    Felt input, output;
} HintRoot;
#define PERM_SLOTS 128
#define PERM_WAYS 8

struct CvmCache {
    HintRoot roots[64];
    Permutation *permutations;  /* unwritten where no tag is current */
    CvmWord *perm_tags;         /* generation of each */
    size_t perm_mask;
    unsigned char perm_next[PERM_SLOTS/PERM_WAYS]; /* round robin within each set */
    Part *parts;
    CvmWord *part_tags;
    CvmWord generation;
    size_t part_mask;
    size_t part_hits[2];
    size_t mask, hits, misses;
    Entry *entries;
};

CVM_COLD
CvmCache *cvm_cache_new(size_t n)
{
    CvmCache *cache;
    if (!n || (n & (n-1)) || n > (size_t)-1/sizeof(Entry)) return NULL;
    cache = calloc(1,sizeof *cache);
    if (!cache) return NULL;
    cache->generation = 1;
    cache->mask = n-1;
    cache->entries = calloc(n,sizeof(Entry));
    cache->perm_mask = n < PERM_SLOTS ? n-1 : PERM_SLOTS-1;
    cache->perm_tags = calloc(cache->perm_mask+1,sizeof(CvmWord));
    cache->permutations = malloc((cache->perm_mask+1)*sizeof(Permutation));
    if (!cache->entries || !cache->perm_tags || !cache->permutations) {
        cvm_cache_free(cache);
        return NULL;
    }
    return cache;
}

void cvm_cache_free(CvmCache *cache)
{
    if (cache) {
        free(cache->entries);
        free(cache->permutations);
        free(cache->perm_tags);
        free(cache->parts);
        free(cache->part_tags);
    }
    free(cache);
}

CVM_COLD
void cvm_cache_clear(CvmCache *cache)
{
    /* Logically invalidate all tables in constant time. Zero marks
     * an empty slot. A wraparound clears any old generation tags. */
    if (!++cache->generation) {
        memset(cache->roots,0,sizeof cache->roots);
        memset(cache->entries,0,(cache->mask+1)*sizeof(Entry));
        memset(cache->perm_tags,0,(cache->perm_mask+1)*sizeof(CvmWord));
        if (cache->parts)
            memset(cache->part_tags,0,2*(cache->part_mask+1)*sizeof(CvmWord));
        cache->generation = 1;
    }
    cache->hits = cache->misses = 0;
    cache->part_hits[0] = cache->part_hits[1] = 0;
}

/* Cache the deterministic Cairo 1 hint only. A point draw is a different
 * operation and still uses a fresh seed. The index merely selects a slot.
 * Validate the entire input before reuse and never insert a refused value. */
int cvm_cached_field_sqrt(CvmCache *cache, Felt *out, const Felt *in,
                          const CvmCurveTable *table)
{
    HintRoot *entry;
    Felt y;
    CvmWord k;
    if (!cache || !table) return cvm_field_sqrt_fast(out,in,table);
    k = in->limb[0] ^ in->limb[1] ^ in->limb[2] ^ in->limb[3];
    entry = cache->roots + CVM_ROOT_SLOT(k);
    if (entry->generation == cache->generation && !memcmp(&entry->input,in,sizeof *in)) {
        *out = entry->output;
        return 1;
    }
    if (!cvm_field_sqrt_fast(&y,in,table)) return 0;
    entry->input = *in;
    entry->output = y;
    entry->generation = cache->generation;
    *out = y;
    return 1;
}

void cvm_use_cache(Cvm *v, CvmCache *cache)
{
    v->cache = cache;
}

void cvm_cache_stats(const CvmCache *cache, size_t *hits, size_t *misses)
{
    *hits = cache->hits;
    *misses = cache->misses;
}

CVM_COLD
CvmError cvm_cache_components(CvmCache *cache, size_t n)
{
    if (!cache || cache->parts) return CVM_HINT;
    if (!n || (n & (n-1)) || n > (size_t)-1/(2*sizeof(Part))) return CVM_LIMIT;
    /* Reserve points at setup, but only zero the generation tags.
     * Untouched component pages need no backing for small workloads. */
    cache->part_tags = calloc(2*n,sizeof(CvmWord));
    if (!cache->part_tags) return CVM_LIMIT;
    cache->parts = malloc(2*n*sizeof(Part));
    if (!cache->parts) {
        free(cache->part_tags);
        cache->part_tags = NULL;
        return CVM_LIMIT;
    }
    cache->part_mask = n-1;
    return CVM_OK;
}

/* Keep the side in the table selection, so equal x values in different
 * roles never collide. A slot prediction alone never validates a point. */
static const CvmPoint *lookup_part(CvmCache *cache, const Felt *x, int side,
                                   const CvmPedersenTable *table)
{
    Part *entries, *p;
    CvmWord *tags;
    CvmWord k;
    size_t j, slot, mask;

    mask = cache->part_mask;
    entries = cache->parts + side*(mask+1);
    tags = cache->part_tags + side*(mask+1);
    k = x->limb[0] ^ x->limb[1] ^ x->limb[2] ^ x->limb[3];
    k = CVM_SPREAD(k);
    slot = (k ^ (k >> 32)) & mask;
    for (j = 0; j < 4 && j <= mask; ++j) {
        p = entries + ((slot+j) & mask);
        if (tags[(slot+j) & mask] != cache->generation) {
            slot = (slot+j) & mask;
            break;
        }
        if (!memcmp(&p->key,x,sizeof *x)) {
            ++cache->part_hits[side];
            return &p->point;
        }
    }
    p = entries + slot;
    cvm_pedersen_part(&p->point,x,side,table);
    p->key = *x;
    tags[slot] = cache->generation;
    return &p->point;
}

void cvm_cache_component_hits(const CvmCache *cache, size_t *left, size_t *right)
{
    *left = cache->part_hits[0];
    *right = cache->part_hits[1];
}

int cvm_hash_pair(const Cvm *v, Felt *out, const Felt in[2])
{
    CvmCache *cache;
    Entry *e;
    CvmWord k;
    size_t j, slot;
    int i;
    Felt result;
    const CvmPoint *a, *b;
    cache = v->cache;
    if (!cache)
        return cvm_pedersen_memo(out,in,v->table,&v->pairs->prefix);
    k = 0;
    for (i = 0; i < 4; ++i) {
        k ^= in[0].limb[i];
        k = (k << 19) | (k >> 45);
        k += in[1].limb[i];
        k = CVM_SPREAD(k);
    }
    slot = (k ^ (k >> 32)) & cache->mask;
    for (j = 0; j < 8 && j <= cache->mask; ++j) {
        e = cache->entries + ((slot+j) & cache->mask);
        if (e->generation != cache->generation) {
            slot = (slot+j) & cache->mask;
            break;
        }
        if (!memcmp(e->pair,in,sizeof e->pair)) {
            ++cache->hits;
            *out = e->output;
            return 1;
        }
    }
    e = cache->entries + slot;
    ++cache->misses;
    if (cache->parts && v->table) {
        if (!felt_valid(in) || !felt_valid(in+1)) return 0;
        a = lookup_part(cache,in,0,v->table);
        b = lookup_part(cache,in+1,1,v->table);
        cvm_pedersen_combine(&result,a,b);
    } else {
        /* A miss need not discard the frame-local prefix optimization.
         * Distinct addresses under the same public selector can reuse
         * the left contribution. cvm_reset invalidates that prefix. */
        if (!cvm_pedersen_memo(&result,in,v->table,&v->pairs->prefix))
            return 0;
    }
    memcpy(e->pair,in,sizeof e->pair);
    e->output = *out = result;
    e->generation = cache->generation;
    return 1;
}

/* This cache sits below the short per-VM result table. It handles both
 * wraparound there during stop validation and repeated public inputs in
 * later frames. The caller still compares every supplied output.
 *
 * Find a permutation and copy its output, unless out is NULL. *set is the first place
 * of its set, hit or not. The place itself is not handed on: CBMC would then have to
 * treat it as unknown. */
static int locate_poseidon(const CvmCache *cache, const Felt in[3], Felt *out, size_t *set)
{
    const Permutation *p;
    CvmWord k;
    size_t base, mask, i;
    k = in[0].limb[0] ^ in[1].limb[0]*257UL ^ in[2].limb[0];
    k ^= in[0].limb[3] ^ in[1].limb[3] ^ in[2].limb[3];
    k = CVM_SPREAD(k);
    /* Both sizes are powers of two. A smaller cache uses one set.
     * After a clear the cursor may start anywhere, so probe every
     * slot in the set even if an earlier tag is stale. */
    mask = cache->perm_mask & (PERM_WAYS-1);
    base = (k ^ (k >> 32)) & cache->perm_mask & ~mask;
    *set = base;
    for (i = base; i <= base+mask; ++i) {
        p = cache->permutations+i;
        if (cache->perm_tags[i] == cache->generation &&
            !memcmp(in,p->input,sizeof p->input)) {
            if (out) memcpy(out,p->output,sizeof p->output);
            return 1;
        }
    }
    return 0;
}

/* Advance the replacement cursor only for a valid permutation. */
static void insert_poseidon(CvmCache *cache, size_t set, const Felt in[3],
                            const Felt out[3])
{
    size_t mask = cache->perm_mask & (PERM_WAYS-1);
    size_t i = set + (cache->perm_next[set/PERM_WAYS]++ & mask);
    Permutation *p = cache->permutations + i;
    memcpy(p->input,in,sizeof p->input);
    memcpy(p->output,out,sizeof p->output);
    cache->perm_tags[i] = cache->generation;
}

#ifdef CVM_POSEIDON_BATCH
/* Preflight never changes the cache. On publication, re-probe in row
 * order so duplicates and collisions see exactly the preceding inserts. */
int cvm_poseidon_probe(CvmCache *cache, const Felt in[3], const Felt *computed)
{
    size_t set;
    if (locate_poseidon(cache,in,NULL,&set)) return 1;
    if (computed) insert_poseidon(cache,set,in,computed);
    return 0;
}
#endif

int cvm_cached_poseidon(CvmCache *cache, Felt out[3], const Felt in[3])
{
    Felt fresh[3];
    size_t set;
    if (locate_poseidon(cache,in,out,&set)) return 1;
    if (!cvm_poseidon(fresh,in)) return 0;
    insert_poseidon(cache,set,in,fresh);
    memcpy(out,fresh,sizeof fresh);
    return 1;
}
