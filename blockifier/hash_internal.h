#ifndef BF_HASH_INTERNAL_H
#define BF_HASH_INTERNAL_H
#include "blockifier.h"
#include "engine.h"

/* Cache only public, pure functions. Compare every operand, including the
 * capacity element of the Poseidon state. Collisions merely evict entries. */
enum { BF_HASH_WAYS = 8, BF_PREFIX_SETS = 16, BF_SUFFIX_SETS = 8, BF_PAIR_SETS = 8 };
typedef struct { Felt in[3], out[3]; unsigned long age; } BfPermutation;
typedef struct { Felt in[2], out; unsigned long age; } BfPedersen;
typedef struct { Felt sender, key; int used; } BfBalanceKey;
typedef struct {
    const CvmEngine *engine;
    unsigned long clock;
    BfPermutation permutations[BF_PREFIX_SETS + BF_SUFFIX_SETS][BF_HASH_WAYS];
    BfPedersen pairs[BF_PAIR_SETS][BF_HASH_WAYS];
    BfBalanceKey balances[128];
    /* Canonical empty array and last exact V3 resource vector. */
    Felt empty, costs[4], cost_hash;
    size_t cost_len;
    int have_empty;
} BfHashCache;
/* Immutable, bounded candidate windows. No state reads or account checks.
 * The destination is private scratch for up to BF_HASH_RUN results, disjoint from
 * all inputs and the cache. Read only as many results as the return value. */
enum { BF_HASH_RUN = 16 };
int bf_candidate_shape(const BfTx *);
size_t bf_hash_candidates(BfHashCache *, Felt *, const BfInput *, size_t remaining,
                          size_t stride, size_t cells, const Felt *);
int bf_cached_hash(BfHashCache *, Felt *, const BfTx *, const Felt *);
int bf_cached_key(BfHashCache *, Felt *, const Felt *);
int bf_cached_address(BfHashCache *, Felt *, const Felt *, const Felt *, const Felt *,
                      const Felt *, size_t);
int bf_cached_matches_archive(BfHashCache *, const Felt *, const BfTx *, const Felt *,
                              unsigned long);
int bf_virtual_config(BfHashCache *, Felt *, const Felt *chain_id,
                      const Felt *strk, int version4);
#endif
