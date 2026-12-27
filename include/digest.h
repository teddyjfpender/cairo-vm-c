#ifndef CVM_DIGEST_H
#define CVM_DIGEST_H
#include <stddef.h>

/* One-shot byte-oriented host functions. These add no VM opcodes or
 * syscalls. Input and output may overlap. NULL is valid for a zero
 * length only. Fixed digests are 32 bytes. SHAKE writes exactly out_len
 * bytes. BLAKE3 is the unkeyed, default-output variant. */
void cvm_blake3(unsigned char out[32], const unsigned char *in, size_t len);
void cvm_sha3_256(unsigned char out[32], const unsigned char *in, size_t len);
void cvm_shake128(unsigned char *out, size_t out_len, const unsigned char *in, size_t len);
void cvm_shake256(unsigned char *out, size_t out_len, const unsigned char *in, size_t len);

/* Equal-length independent messages, as if invoking the corresponding
 * single-message function once per index. The two pointer arrays must
 * contain count entries (or may be NULL for count == 0). An entry may
 * be NULL for a zero byte length. Each output may overlap its own input
 * but must be disjoint from both arrays and all other messages. */
void cvm_sha3_256_many(unsigned char *const out[], const unsigned char *const in[],
                       size_t len, size_t count);
void cvm_shake128_many(unsigned char *const out[], size_t out_len,
                       const unsigned char *const in[], size_t len, size_t count);
void cvm_shake256_many(unsigned char *const out[], size_t out_len,
                       const unsigned char *const in[], size_t len, size_t count);

#endif
