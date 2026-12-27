#ifndef CVM_FELT_H
#define CVM_FELT_H

#include <limits.h>

#if ULONG_MAX != 0xffffffffffffffffUL || LONG_MAX != 0x7fffffffffffffffL
#error "Cairo VM requires 64-bit unsigned long and 63 value bits in long"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Canonical residues modulo 2^251 + 17*2^192 + 1, least significant limb
   first. Arithmetic requires valid inputs. Each output may alias any input.
   Operations are variable-time, intended for VM data, not secret scalars. */
typedef struct {
    unsigned long limb[4];
} Felt;

int felt_valid(const Felt *a);
void felt_add(Felt *r, const Felt *a, const Felt *b);
void felt_sub(Felt *r, const Felt *a, const Felt *b);
void felt_neg(Felt *r, const Felt *a);
void felt_mul(Felt *r, const Felt *a, const Felt *b);
/* Return 0 on zero denominator and leave r unchanged. */
int felt_div(Felt *r, const Felt *a, const Felt *b);

/* Return the smaller square root. A nonresidue leaves r unchanged. */
int felt_sqrt(Felt *r, const Felt *a);

/* Require a decimal or 0x-prefixed hexadecimal integer in [0,p).
   Leading zeroes are accepted. On failure return 0 and leave r unchanged. */
int felt_parse(Felt *r, const char *s);
#define FELT_HEX_SIZE 66
/* Output lowercase, 0x-prefixed and NUL terminated. */
void felt_hex(char dest[FELT_HEX_SIZE], const Felt *a);
#ifdef __cplusplus
}
#endif
#endif
