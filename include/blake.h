#ifndef CVM_BLAKE_H
#define CVM_BLAKE_H
#include <stddef.h>
#include "felt.h"

/* BLAKE2s-256 without a key. Requires 32-bit unsigned int.
 *
 * Compile with CVM_USE_SIMD to use the vector types of GCC 12 or Clang at
 * the width of the target: 16 hashes at once with AVX-512, 8 with AVX2 and
 * 4 otherwise. The default is ANSI C. Results are the same. */

/* One compression with a 32-bit byte count. out may be h. */
void cvm_blake_compress(unsigned out[8], const unsigned h[8],
                        const unsigned block[16], unsigned count, int last);

/* Starknet's hash of field elements. A value below 2^63 is two 32-bit words,
 * high word first. Any other value plus 2^255 is eight. The digest is read as
 * a little-endian integer modulo p. Inputs must be valid. The message must be
 * shorter than 2^32 bytes. */
void cvm_blake_felts(Felt *out, const Felt *in, size_t count);

/* Hash n independent pairs, such as the nodes of one trie level. Each takes
 * a single compression. out may be in[0], which folds a level in place. */
void cvm_blake_pairs(Felt *out, const Felt (*in)[2], size_t n);

/* Hash n independent messages of any lengths. out must not overlap them. */
typedef struct { const Felt *data; size_t count; } CvmMessage;
void cvm_blake_many(Felt *out, const CvmMessage *in, size_t n);
#endif
