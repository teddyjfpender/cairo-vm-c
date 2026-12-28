#ifndef BF_PERMUTE_H
#define BF_PERMUTE_H
#include "felt.h"
#include <stddef.h>

/* The two permutations under transaction hashes and selectors. From engine.h.
 * Variable time, for public data. */
void bf_keccak_f(unsigned long lanes[25]);
/* Every input is below the prime. */
void bf_poseidon(Felt s[3]);
int bf_poseidon_many(Felt *states, size_t count);
#endif
