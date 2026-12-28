#ifndef CVM_STARK_SCALAR_H
#define CVM_STARK_SCALAR_H

/* Group-order arithmetic only for public Stark signature verification.
 * The scalar modulus differs from the Cairo coordinate field. */
#include "felt.h"
#include "borrow.h"

static const Felt order = {{
    0x1e66a241adc64d2fUL, 0xb781126dcae7b232UL,
    0xffffffffffffffffUL, 0x0800000000000010UL
}};

static int cmp(const Felt *a, const Felt *b)
{
    int i;

    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i])
            return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

#ifdef CVM_USE_INT128
typedef __uint128_t ScalarWide;
#define SCALAR_BITS 64
#define SCALAR_MASK (~0UL)
#else
typedef unsigned long ScalarWide;
#define SCALAR_BITS 32
#define SCALAR_MASK 0xffffffffUL
#endif
#define SCALAR_DIGITS (256 / SCALAR_BITS)

static unsigned long scalar_digit(const Felt *x, int i)
{
#ifdef CVM_USE_INT128
    return x->limb[i];
#else
    return (x->limb[i/2] >> (32*(i%2))) & SCALAR_MASK;
#endif
}

/* Return a*b/R modulo n = order, R = 2^256. Both inputs are below n.
 * With B = 2^SCALAR_BITS, add a_i*b and m*n to the running value T.
 * Since 0xbb6b3c4ce8bde631 * n = -1 modulo 2^64, m cancels the
 * low digit in either build. Divide by B exactly by shifting stores.
 *
 * T starts at zero and stays below 2n: before division the sum is
 * below 2n + 2(B-1)n = 2Bn. Hence the final digit fits and a single
 * subtraction suffices. Each multiply-add is at most B^2-1. */
static void scalar_mont(Felt *out, const Felt *a, const Felt *b)
{
    unsigned long t[SCALAR_DIGITS] = {0}, n[SCALAR_DIGITS], y[SCALAR_DIGITS];
    unsigned long c, high, x, m;
    ScalarWide w;
    int i, j;

    for (j = 0; j < SCALAR_DIGITS; ++j) {
        n[j] = scalar_digit(&order, j);
        y[j] = scalar_digit(b, j);
    }
    for (i = 0; i < SCALAR_DIGITS; ++i) {
        x = scalar_digit(a, i);
        c = 0;
        for (j = 0; j < SCALAR_DIGITS; ++j) {
            w = (ScalarWide)x*y[j] + t[j] + c;
            t[j] = (unsigned long)w & SCALAR_MASK;
            c = (unsigned long)(w >> SCALAR_BITS);
        }
        high = c;
        m = (t[0]*0xbb6b3c4ce8bde631UL) & SCALAR_MASK;
        w = (ScalarWide)m*n[0] + t[0];
        c = (unsigned long)(w >> SCALAR_BITS);
        for (j = 1; j < SCALAR_DIGITS; ++j) {
            w = (ScalarWide)m*n[j] + t[j] + c;
            t[j-1] = (unsigned long)w & SCALAR_MASK;
            c = (unsigned long)(w >> SCALAR_BITS);
        }
        t[SCALAR_DIGITS-1] = high + c;
    }
    for (i = 0; i < 4; ++i) {
#ifdef CVM_USE_INT128
        out->limb[i] = t[i];
#else
        out->limb[i] = t[2*i] | (t[2*i+1] << 32);
#endif
    }
    if (cmp(out, &order) >= 0) {
        c = 0;
        for (i = 0; i < 4; ++i)
            out->limb[i] = cvm_sub_word(out->limb[i], order.limb[i], c, &c);
    }
}

static void scalar_mul(Felt *out, const Felt *a, const Felt *b)
{
    /* 2^512 modulo the group order. */
    static const Felt rr = {{
        0x6021b3f1ea1c688dUL, 0x509cf64d14ce60b9UL,
        0xbaf0ab4cf78bbabbUL, 0x07d9e57c2333766eUL
    }};
    Felt t;

    scalar_mont(&t, a, b);
    scalar_mont(out, &t, &rr);
}

#undef SCALAR_BITS
#undef SCALAR_MASK
#undef SCALAR_DIGITS
#endif
