#ifndef SNOS_PATRICIA_H
#define SNOS_PATRICIA_H

#include "felt.h"
#include <stdint.h>

struct json_object;

/* Verify the unique system write for an otherwise empty Starknet block.
 * proof is the parent's starknet_getStorageProof result, address 1 only,
 * key height-10 only. All inputs borrowed. Returns 1 only when the parent
 * proof authenticates absence and inserting historical_hash gives new_root.
 * The caller checks the block profile, diff and independent header anchors. */
int snos_empty_transition(struct json_object *proof, const Felt *old_root, const Felt *new_root,
                          uint64_t height, const Felt *historical_hash, const Felt *parent_hash);

#endif
