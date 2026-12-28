#ifndef CVM_STARK_SCALAR_H
#define CVM_STARK_SCALAR_H

/* Group-order arithmetic only for public Stark signature verification.
 * The scalar modulus differs from the Cairo coordinate field. */
#include <stddef.h>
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
#define SCALAR_CANCEL 0xbb6b3c4ce8bde631UL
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
        m = (t[0]*SCALAR_CANCEL) & SCALAR_MASK;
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

#ifdef CVM_USE_INT128
#include "divsteps.h"

/* Represent a public scalar k < order as a width-four signed sum.
 * At bit i the remaining integer is (k >> i) + carry. If it is
 * even, the source bit equals carry, which therefore survives
 * division by two. Otherwise emit its signed residue mod 16 and
 * divide the remainder by 16. The final carry fits at bit 252.
 * Caller zeroes digits before entry. */
static int scalar_digits(signed char digits[253], const Felt *k)
{
    unsigned long word;
    int carry, d, i, shift, top;

    top = -1;
    carry = 0;
    for (i = 0; i <= 252;) {
        shift = i % 64;
        word = k->limb[i/64] >> shift;
        if (shift > 60)                  /* i <= 252, so i/64 < 3 */
            word |= k->limb[i/64+1] << (64-shift);
        d = (int)(word & 15) + carry;
        if (!(d & 1)) {
            ++i;
            continue;
        }
        carry = d >> 3;
        digits[i] = (signed char)(d - 16*carry);
        top = i;
        i += 4;
    }
    return top;
}

/* Compute (a*x + b*y + k*n)/B, B=2^62, n=order. For the GCD
 * rows (mod=NULL), k=0 and division is exact. For coefficient
 * rows, SCALAR_CANCEL = -1/n mod B determines 0 <= k < B.
 * Since |a|+|b| <= B, x,y in (-n,n) give a result in (-n,2n).
 * Subtract n once if the top digit reaches n's top digit. Even
 * if the value was slightly below n it remains in (-n,n).
 * Deferred borrows leave each digit in (-B,B), so accumulators
 * stay below 2 B^2 + 2 B in magnitude, fitting signed 128 bits.
 * Stores trail reads by one digit to allow z == y. */
static void scalar_row(DivDigits *z, const DivDigits *x, const DivDigits *y,
                       long a, long b, const DivDigits *mod)
{
    DivAcc t;
    long k;
    int i;

    t = (DivAcc)x->v[0]*a + (DivAcc)y->v[0]*b;
    k = 0;
    if (mod) {
        k = (long)((unsigned long)t*SCALAR_CANCEL & DIV_MASK);
        t += (DivAcc)k*mod->v[0];
    }
    for (i = 1; i <= DIV_TOP; ++i) {
        t = DIV_CARRY(t) + (DivAcc)x->v[i]*a + (DivAcc)y->v[i]*b;
        if (mod) t += (DivAcc)k*mod->v[i];
        z->v[i-1] = (long)((unsigned long)t & DIV_MASK);
    }
    z->v[DIV_TOP] = (long)DIV_CARRY(t);
    if (mod && z->v[DIV_TOP] >= mod->v[DIV_TOP])
        for (i = 0; i <= DIV_TOP; ++i)
            z->v[i] -= mod->v[i];
}

/* Nonzero public s < order. Each batch maintains s*x = u and
 * s*y = v (mod order). For v = 0, u = +/-1. */
static void scalar_inverse(Felt *w, const Felt *s)
{
    DivDigits mod, u, v, x, y, out;
    DivMatrix m;
    unsigned long nonzero;
    int i, delta;

    div_expand(&mod, &order);
    u = mod;
    div_expand(&v, s);
    for (i = 0; i <= DIV_TOP; ++i) x.v[i] = y.v[i] = 0;
    y.v[0] = 1;
    delta = 1;
    do {
        delta = div_matrix(delta, &m, &u, &v);
        scalar_row(&out, &u, &v, m.a, m.b, NULL);
        scalar_row(&v, &u, &v, m.c, m.d, NULL);
        u = out;
        scalar_row(&out, &x, &y, m.a, m.b, &mod);
        scalar_row(&y, &x, &y, m.c, m.d, &mod);
        x = out;
        nonzero = 0;
        for (i = 0; i <= DIV_TOP; ++i) nonzero |= (unsigned long)v.v[i];
    } while (nonzero);
    div_pack(w, &x);
    if (w->limb[3] >> 63)
        cvm_add4(w->limb, w->limb+1, w->limb+2, w->limb+3, w->limb, order.limb);
    if (u.v[DIV_TOP] < 0)
        cvm_sub4(w->limb, w->limb+1, w->limb+2, w->limb+3, order.limb, w->limb);
}
#endif

#undef SCALAR_CANCEL
#undef SCALAR_BITS
#undef SCALAR_MASK
#undef SCALAR_DIGITS
#endif
