#ifndef CVM_POSEIDON_H
#define CVM_POSEIDON_H

#include <stddef.h>
#include "felt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Cairo's three-word permutation. On any noncanonical input return 0
   without writing out. Otherwise return 1. An in-place call is valid. */
int cvm_poseidon(Felt out[3], const Felt in[3]);

/* Independent contiguous rows of three words each, in place. Zero rows
   succeed, including a null pointer. For a positive count, supply writable
   storage for all rows. Fail atomically on null, size overflow or any
   noncanonical word. Variable time, for public VM inputs. */
#define CVM_POSEIDON_MANY 1
int cvm_poseidon_many(Felt *states, size_t count);

/* Number of rows processed by a single call to the native kernel,
   or one if this library was compiled with scalar permutations only. */
size_t cvm_poseidon_width(void);

#ifdef __cplusplus
}
#endif
#endif
