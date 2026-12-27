#ifndef BF_HASH_INTERNAL_H
#define BF_HASH_INTERNAL_H
#include "tx.h"
#include "engine.h"

/* Cache only public, pure functions. Compare every operand, including the
 * capacity element of the Poseidon state. Collisions merely evict entries. */
typedef struct { Felt in[3], out[3]; int used; } BfPermutation;
typedef struct { Felt sender, key; int used; } BfBalanceKey;
typedef struct {
    const CvmEngine *engine;
    BfPermutation permutations[256];
    BfBalanceKey balances[128];
} BfHashCache;
int bf_cached_hash(BfHashCache *, Felt *, const BfTx *, const Felt *);
int bf_cached_key(BfHashCache *, Felt *, const Felt *);
int bf_cached_address(BfHashCache *, Felt *, const Felt *, const Felt *, const Felt *,
                      const Felt *, size_t);
int bf_cached_matches_archive(BfHashCache *, const Felt *, const BfTx *, const Felt *,
                              unsigned long);
int bf_virtual_config(const BfHashCache *, Felt *, const Felt *chain_id,
                      const Felt *strk, int version4);
#endif
