#ifndef CVM_POSEIDON_BATCH_H
#define CVM_POSEIDON_BATCH_H

#include "felt.h"

#if defined(CVM_USE_SIMD) && defined(CVM_USE_INT128) && defined(__AVX512IFMA__)
#define CVM_POSEIDON_BATCH 8

/* Eight independent rows of three canonical inputs, overwritten in place.
 * Internal precondition: the VM has checked all 24 words. */
__attribute__((visibility("hidden")))
void cvm_poseidon_batch(Felt s[24]);

/* A NULL computed result probes without inserting. */
struct CvmCache;
__attribute__((visibility("hidden")))
int cvm_poseidon_probe(struct CvmCache *cache, const Felt in[3], const Felt *computed);
#endif

#endif
