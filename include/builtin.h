#ifndef CVM_BUILTIN_H
#define CVM_BUILTIN_H
#include "cvm.h"
#include "curve.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CVM_NONE, CVM_OUTPUT, CVM_RANGE128, CVM_RANGE96, CVM_BITWISE,
    CVM_PEDERSEN, CVM_POSEIDON, CVM_EC_OP, CVM_KECCAK, CVM_ARENA, CVM_ECDSA,
    CVM_ADD_MOD, CVM_MUL_MOD
} CvmBuiltin;

/* Bind before loading data. Segments 0 and 1 are reserved. An arena
 * also reserves the preceding plain segment for its info records. */
CvmError cvm_bind(Cvm *v, long seg, CvmBuiltin kind);
void cvm_use_table(Cvm *v, const CvmPedersenTable *table);
/* Optional per-worker memoization. Size is a power of two, with that
 * many Pedersen slots and up to 128 Poseidon slots (min(size,128)).
 * There are also 64 deterministic FieldSqrt hint slots.
 * Preserve across resets only for public operands. Never share across
 * concurrent calls. Free after detaching from all VMs. */
typedef struct CvmCache CvmCache;
CvmCache *cvm_cache_new(size_t entries);
/* Optionally reserve additional entries for each input position at setup.
 * With a Pedersen table bound, a full-pair miss may reuse one or both
 * contributions. Each side has the requested power-of-two slot count. */
CvmError cvm_cache_components(CvmCache *cache, size_t entries);
void cvm_cache_component_hits(const CvmCache *cache, size_t *left, size_t *right);
void cvm_cache_free(CvmCache *cache);
/* Invalidate all entries and reset counters. This does not erase bytes. */
void cvm_cache_clear(CvmCache *cache);
void cvm_use_cache(Cvm *v, CvmCache *cache);
/* Pedersen pair hits and misses only. */
void cvm_cache_stats(const CvmCache *cache, size_t *hits, size_t *misses);
/* Borrow a dense, read-only signature array through validation. Entry i
 * signs the message at 2*i+1 with the public key at 2*i in this segment. */
typedef struct { Felt r, s; } CvmSignature;
CvmError cvm_signatures(Cvm *v, long seg, const CvmSignature *s, size_t n);
/* Produce an output without writing it. Missing inputs do not default to zero. */
CvmError cvm_deduce(const Cvm *v, CvmAddr a, CvmValue *result);
/* Compute the rounded stop and verify inputs and every supplied output.
 * Caller must compare this stop to the pointer returned by the program. */
CvmError cvm_validate(const Cvm *v, long seg, CvmAddr *stop);
/* The same, and write every output that is still missing. The segment then ends
 * with a whole instance. A missing input stays an error. If this fails, some
 * outputs may be written and others not. */
CvmError cvm_complete(Cvm *v, long seg, CvmAddr *stop);
/* Check a supplied finalized capacity, distinct from reserved storage.
 * Output has no padding. Other builtins may use a rounded capacity. */
CvmError cvm_validate_final(const Cvm *v, long seg, size_t capacity, CvmAddr *stop);
#ifdef __cplusplus
}
#endif
#endif
