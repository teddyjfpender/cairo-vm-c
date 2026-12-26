#ifndef CVM_KECCAK_H
#define CVM_KECCAK_H

#include "felt.h"

/* Raw Keccak-f[1600], eight little-endian 200-bit words. On success
   return 1. An out-of-range input returns 0 without changing out. */
int cvm_keccak(Felt out[8], const Felt in[8]);

#endif
