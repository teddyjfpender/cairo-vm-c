#ifndef BF_STATE_H
#define BF_STATE_H

#include <stddef.h>
#include "felt.h"

/* One state per execution strand. Callbacks must not reenter this state.
 * All int results, including callbacks, use 1 for success, 0 for failure.
 * For storage, supply (contract address, storage key). Otherwise supply
 * (contract address, NULL) or, for the two class maps, (class hash, NULL).
 * BF_DECLARED holds 0 or 1. Contract addresses and storage keys are < 2^251. */
typedef struct BfState BfState;
typedef enum {
    BF_STORAGE, BF_NONCE, BF_CLASS_HASH, BF_COMPILED_HASH, BF_DECLARED
} BfSpace;

typedef int (*BfRead)(void *ctx, BfSpace space, const Felt *address,
                      const Felt *key, Felt *out);
typedef int (*BfVisit)(void *ctx, BfSpace space, const Felt *address,
                       const Felt *key, const Felt *before, const Felt *after);
typedef struct {
    unsigned long modified_contracts, storage_updates, class_updates;
    unsigned long compiled_updates, allocated, nonce_updates, declared;
} BfCounts;

/* A NULL reader starts from zero. Otherwise the reader must represent an
 * immutable pre-block snapshot, return zero values for absent leaves, and
 * signal backend failures with 0. Seeding is allowed only for uncached
 * leaves outside savepoints. Seeded leaves do not enter the write set. */
BfState *bf_state_create(BfRead read, void *ctx);
void bf_state_destroy(BfState *state);
int bf_state_seed(BfState *state, BfSpace space, const Felt *address,
                  const Felt *key, const Felt *value);
int bf_state_get(BfState *state, BfSpace space, const Felt *address,
                 const Felt *key, Felt *out);
int bf_state_set(BfState *state, BfSpace space, const Felt *address,
                 const Felt *key, const Felt *value);

/* The implicit block has depth 0. Begin adds an undo boundary. Commit
 * merges into the parent, rollback restores all five maps. Neither closing
 * operation allocates. Closing the implicit block is an error. */
size_t bf_state_depth(const BfState *state);
int bf_state_begin(BfState *state);
int bf_state_commit(BfState *state);
int bf_state_rollback(BfState *state);

/* Diffs and counts compare the named open boundary with the current state,
 * including any active children. A visitor returning 0 stops traversal.
 * Visitors borrow their arguments only for the duration of the call. */
int bf_state_diff(BfState *state, size_t depth, BfVisit visit, void *ctx);
int bf_state_counts(BfState *state, size_t depth, BfCounts *out);
/* Before the fee transfer, omit the fee token from modified contracts and
 * count the sender's low balance slot once. Pass NULL for L1 handlers. */
int bf_state_fee_counts(BfState *state, size_t depth, const Felt *fee_token,
                        const Felt *sender_balance_key, BfCounts *out);
/* Reads include first touches by writes and by reverted calls. Both values
 * passed to the visitor are the original pre-block value. OS reads complete
 * contract and class trie leaves, excluding the declaration flags. */
int bf_state_reads(BfState *state, BfVisit visit, void *ctx);
int bf_state_os_reads(BfState *state, BfVisit visit, void *ctx);

/* Protocol 0.14.4 block boundaries. Supply hash(number - 10) from block
 * 10 onwards, NULL before then. Allocate aliases once after all writes,
 * before reading the compressed diff. Alias contract is system address 2. */
int bf_state_preprocess(BfState *state, unsigned long number, const Felt *old_hash);
int bf_state_allocate_aliases(BfState *state);
int bf_state_compressed_diff(BfState *state, BfVisit visit, void *ctx);

#endif
