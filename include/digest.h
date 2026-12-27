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

#endif
