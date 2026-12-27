#ifndef BF_PERMUTE_H
#define BF_PERMUTE_H
#include "felt.h"

/* The two permutations under transaction hashes and selectors. cairo-vm-c has
 * both, but does not promise them to its users, so the executor has its own.
 * Variable time, for public data. */
void bf_keccak_f(unsigned long lanes[25]);
/* Every input is below the prime. */
void bf_poseidon(Felt s[3]);
#endif
