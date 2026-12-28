#ifndef SNOS_FRESH_H
#define SNOS_FRESH_H

#include <stddef.h>
#include <stdint.h>
#include "curve.h"

#ifdef __cplusplus
extern "C" {
#endif

/* One accepted SN_MAIN block at height >= 10. No SNOS witness, trace or PIE is required.
 * All JSON references are borrowed until snos_input_close. 'transactions'
 * is the ordered array of {transaction,receipt} pairs. The probes contain
 * the two global roots and the provider's proof for system contract 1.
 * Own the raw RPC batch separately if you need the original bytes later. */
struct json_object;
typedef struct {
    struct json_object *batch, *parent, *block, *transactions, *state_diff;
    struct json_object *before, *after, *alias_proof;
    Felt alias_counter;
    Felt parent_hash, block_hash, old_root, new_root, historical_hash;
    uint32_t height;
    size_t count;
} SnosInput;

enum { SNOS_INPUT_MAX = 32 * 1024 * 1024 };

/* Return NULL on success or a static diagnostic on failure. Use a new or
 * closed output. An optional non-null hash must match the requested block.
 * Compares the supplied transaction hashes, parent links and commitments.
 * Does not authenticate the provider, recompute the block hash from the body
 * or validate the supplied Patricia paths and state transition. */
const char *snos_input_parse(SnosInput *out, uint32_t height, const Felt *hash,
                             const char *bytes, size_t length);
void snos_input_close(SnosInput *input);

#ifdef SNOS_PATRICIA
/* On a parsed, unmodified input, require an empty block whose only change
 * writes the buffered block hash. Derive the new root from the parent's
 * Patricia proof and compare to the accepted child commitment. This checks
 * the transition conditional on the supplied header chain and parent root. */
const char *snos_input_empty(const SnosInput *input);
/* Same checks with an optional borrowed immutable Pedersen table. */
const char *snos_input_empty_with_table(const SnosInput *input, const CvmPedersenTable *table);
#endif

/* Call curl_global_init before using this function and curl_global_cleanup
 * after all users have finished. Fetch one bounded JSON-RPC batch over HTTPS.
 * Returns malloc-owned raw bytes on success. Pair with snos_input_parse. */
const char *snos_input_fetch(uint32_t height, char **bytes, size_t *length);
/* Include a separate parent proof and value for alias counter 2[0].
 * Authenticate with snos_verify_alias before use. */
const char *snos_input_fetch_system(uint32_t height, char **bytes, size_t *length);

#ifdef __cplusplus
}
#endif
#endif
