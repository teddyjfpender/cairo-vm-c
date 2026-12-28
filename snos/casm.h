#ifndef SNOS_CASM_H
#define SNOS_CASM_H

#include "felt.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct json_object;

/* Starknet compiled class hash V2 of a borrowed, parsed CASM object.
 * Hashes bytecode, its segment tree and the three entry point groups.
 * Hints and other metadata are outside this commitment. The caller must
 * separately validate execution and bind the result to a class opening.
 * Uses bounded scratch (64 nested arrays, <2^32 bytes per BLAKE2s
 * message). Return 1 on success, 0 on error with *out unchanged. */
int snos_casm_hash_v2(const struct json_object *casm, Felt *out);

/* As above, also copy the exact words committed by the hash into dst.
 * Supply separate storage for out and dst. If non-NULL, dst must hold
 * exactly capacity == bytecode length words. Discard dst on failure. */
int snos_casm_decode_v2(const struct json_object *casm, Felt *out, Felt *dst, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
