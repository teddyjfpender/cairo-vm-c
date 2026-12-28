#ifndef SNOS_PATRICIA_H
#define SNOS_PATRICIA_H

#ifdef __cplusplus
extern "C" {
#endif

#include "curve.h"
#include <stdint.h>

struct json_object;

/* Verify the unique system write for an otherwise empty Starknet block.
 * proof is the parent's starknet_getStorageProof result, address 1 only,
 * key height-10 only. All inputs borrowed. Returns 1 only when the parent
 * proof authenticates absence and inserting historical_hash gives new_root.
 * The caller checks the block profile, diff and independent header anchors. */
int snos_empty_transition(struct json_object *proof, const Felt *old_root, const Felt *new_root,
                          uint64_t height, const Felt *historical_hash, const Felt *parent_hash);

/* Authenticate an initialized (nonzero) alias counter at address 2, key 0.
 * The parent result must cover only this system contract and storage key,
 * with zero class hash and nonce. No state is changed. Returns 1 on success. */
int snos_verify_alias(struct json_object *proof, const Felt *old_root,
                      const Felt *parent_hash, const Felt *value);

/* Same checks with a borrowed immutable table for repeated calls.
 * A NULL table selects the original direct implementation. */
int snos_empty_transition_with_table(struct json_object *proof, const Felt *old_root,
                                     const Felt *new_root, uint64_t height,
                                     const Felt *historical_hash, const Felt *parent_hash,
                                     const CvmPedersenTable *table);
int snos_verify_alias_with_table(struct json_object *proof, const Felt *old_root,
                                 const Felt *parent_hash, const Felt *value,
                                 const CvmPedersenTable *table);

#ifdef __cplusplus
}
#endif
#endif
