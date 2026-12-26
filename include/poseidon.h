#ifndef CVM_POSEIDON_H
#define CVM_POSEIDON_H

#include "felt.h"

/* Cairo's three-word permutation. On any noncanonical input return 0
   without writing out. Otherwise return 1. An in-place call is valid. */
int cvm_poseidon(Felt out[3], const Felt in[3]);

#endif
