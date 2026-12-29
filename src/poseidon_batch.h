#ifndef CVM_POSEIDON_BATCH_H
#define CVM_POSEIDON_BATCH_H

#include "felt.h"

/* A native SIMD build already promises IFMA. A generic x86-64 Linux
 * binary may instead isolate it behind a CPU and OS feature check.
 * Do not raise the target of the rest of the library. */
#if defined(CVM_USE_SIMD) && defined(CVM_USE_INT128) && defined(__AVX512IFMA__)
#define CVM_POSEIDON_BATCH 8
#elif defined(CVM_DISPATCH_IFMA) && defined(CVM_USE_INT128) && \
      !defined(CVM_NO_ASM) && defined(__linux__) && defined(__x86_64__) && \
      ((defined(__clang__) && __clang_major__ >= 14) || \
       (!defined(__clang__) && defined(__GNUC__) && __GNUC__ >= 12))
#define CVM_POSEIDON_BATCH 8
#define CVM_IFMA_RUNTIME
#define CVM_IFMA_TARGET __attribute__((target("avx512f,avx512ifma")))
#endif
#ifndef CVM_IFMA_TARGET
#define CVM_IFMA_TARGET
#endif

#ifdef CVM_POSEIDON_BATCH

/* Eight independent rows of three canonical inputs, overwritten in place.
 * Internal preconditions: width is 8 and all 24 words are canonical. */
__attribute__((visibility("hidden")))
CVM_IFMA_TARGET void cvm_poseidon_batch(Felt s[24]);

/* A NULL computed result probes without inserting. */
struct CvmCache;
__attribute__((visibility("hidden")))
int cvm_poseidon_probe(struct CvmCache *cache, const Felt in[3], const Felt *computed);
#endif

#endif
