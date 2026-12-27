#ifndef BF_HASH_INTERNAL_H
#define BF_HASH_INTERNAL_H
#include "tx.h"

/* Cache only public, pure functions. Compare every operand, including the
 * capacity element of the Poseidon state. Collisions merely evict entries. */
typedef struct { Felt in[3], out[3]; int used; } BfPermutation;
typedef struct { Felt sender, key; int used; } BfBalanceKey;
typedef struct {
    BfPermutation permutations[256];
    BfBalanceKey balances[128];
} BfHashCache;
int bf_cached_hash(BfHashCache *, Felt *, const BfTx *, const Felt *,
                   const CvmPedersenTable *);
int bf_cached_key(BfHashCache *, Felt *, const Felt *, const CvmPedersenTable *);
#endif
