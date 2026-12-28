#ifndef CVM_DIVSTEPS_H
#define CVM_DIVSTEPS_H
#include "felt.h"

/* The 30-bit build uses split and floor_shift from felt.c. */

/* Modular division on public data (variable time). Batch Bernstein-Yang
   divsteps: the low w bits of f and g determine the next w choices. A
   2x2 integer matrix divided by 2^w then updates the full GCD operands
   and both modular coefficients. The signed accumulator holds two radix
   digits plus headroom. The top digit is signed, without a mask. */
#ifdef CVM_USE_INT128
typedef __int128_t DivAcc;
#define DIV_BITS 62
#define DIV_TOP 4
#define DIV_CARRY(x) ((x) >> DIV_BITS)
#else
typedef long DivAcc;
#define DIV_BITS 30
#define DIV_TOP 8
#define DIV_CARRY(x) floor_shift(x, DIV_BITS)
#endif
#define DIV_MASK ((1UL << DIV_BITS)-1)
typedef struct { long v[DIV_TOP+1]; } DivDigits;

static void div_expand(DivDigits *d, const Felt *u)
{
#ifdef CVM_USE_INT128
    d->v[0] = u->limb[0] & DIV_MASK;
    d->v[1] = ((u->limb[0] >> 62) | (u->limb[1] << 2)) & DIV_MASK;
    d->v[2] = ((u->limb[1] >> 60) | (u->limb[2] << 4)) & DIV_MASK;
    d->v[3] = ((u->limb[2] >> 58) | (u->limb[3] << 6)) & DIV_MASK;
    d->v[4] = u->limb[3] >> 56;
#else
    unsigned long w[9];
    int i;

    split(u, w);
    for (i = 0; i <= DIV_TOP; ++i)
        d->v[i] = (long)w[i];
#endif
}

/* Propagate deferred borrows. Pack mod 2^256, leaving the caller to
   add the appropriate modulus once if the top bit is set. */
static void div_pack(Felt *r, const DivDigits *d)
{
    unsigned long x[DIV_TOP+1];
    long v;
    int i;

    v = 0;
    for (i = 0; i < DIV_TOP; ++i) {
        v += d->v[i];
        x[i] = (unsigned long)v & DIV_MASK;
        v = -(long)(v < 0);
    }
    x[DIV_TOP] = (unsigned long)(v + d->v[DIV_TOP]);
#ifdef CVM_USE_INT128
    r->limb[0] = x[0] | (x[1] << 62);
    r->limb[1] = (x[1] >> 2) | (x[2] << 60);
    r->limb[2] = (x[2] >> 4) | (x[3] << 58);
    r->limb[3] = (x[3] >> 6) | (x[4] << 56);
#else
    r->limb[0] = x[0] | (x[1] << 30) | (x[2] << 60);
    r->limb[1] = (x[2] >> 4) | (x[3] << 26) | (x[4] << 56);
    r->limb[2] = (x[4] >> 8) | (x[5] << 22) | (x[6] << 52);
    r->limb[3] = (x[6] >> 12) | (x[7] << 18) | (x[8] << 48);
#endif
}

/* Nonzero argument. The fallback requires only ANSI C. */
static int trailing(unsigned long z)
{
#if defined(__GNUC__)
    return __builtin_ctzl(z);
#else
    int s;

    s = 0;
    while (!(z & 1)) {
        ++s;
        z >>= 1;
    }
    return s;
#endif
}

/* One divstep on odd f: if g is odd and delta > 0, replace
   (delta,f,g) by (-delta,g,-f). Next, in all cases, increment delta
   and replace g by (g + (g mod 2)*f)/2. After j steps each matrix
   row has absolute sum <= 2^j, by doubling or adding the two rows.
   Only residues mod 2^n matter in f,g. Matrix entries are exact. */
typedef struct { long a, b, c, d; } DivMatrix;

static int div_matrix(int delta, DivMatrix *m, const DivDigits *u, const DivDigits *v)
{
    int n, s;
    unsigned long f, g, z;
    long a, b, c, d, t, k;

    n = DIV_BITS;
    f = (unsigned long)u->v[0];
    g = (unsigned long)v->v[0];
    a = d = 1;
    b = c = 0;
    for (;;) {
        /* Apply all pending halvings, including a zero low digit. */
        s = trailing(g | (1UL << n));
        g >>= s;
        a *= 1L << s;
        b *= 1L << s;
        delta += s;
        n -= s;
        if (!n)
            break;
        if (delta > 0) {
            delta = -delta;
            z = f; f = g; g = -z;
            t = a; a = c; c = -t;
            t = b; b = d; d = -t;
        }
        /* No further swap for at least 1-delta steps. Their additions
           equal k*f, with 0 <= k < 2^s and g+k*f divisible by 2^s.
           Since f is odd, (f*f-1)^2 = 0 mod 64, so f*(f*f-2)
           is -1/f mod 64. This gives up to six steps at once. */
        s = n < 6 ? n : 6;
        if (s > 1-delta)
            s = 1-delta;
        k = (long)(g*f*(f*f-2) & ((1UL << s)-1));
        g += (unsigned long)k*f;
        c += k*a;
        d += k*b;
    }

    m->a = a;
    m->b = b;
    m->c = c;
    m->d = d;
    return delta;
}
#endif
