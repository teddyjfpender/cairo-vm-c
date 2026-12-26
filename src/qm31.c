/* CairoVM.Execution.QM31.Arithmetic
   M31[i,j] with i^2 = -1 and j^2 = 2+i. */
#include "qm31.h"

typedef unsigned long M31;
#define M 0x7fffffffUL
#define SLOT 0xfffffffffUL

typedef struct { M31 re, im; } Pair;
typedef struct { Pair lo, hi; } Quad;

static int unpack(Quad *x, const Felt *a)
{
    if (a->limb[3] || (a->limb[2] >> 11))
        return 0;
    x->lo.re = a->limb[0] & SLOT;
    x->lo.im = ((a->limb[0] >> 36) | (a->limb[1] << 28)) & SLOT;
    x->hi.re = (a->limb[1] >> 8) & SLOT;
    x->hi.im = (a->limb[1] >> 44) | (a->limb[2] << 20);
    return x->lo.re < M && x->lo.im < M && x->hi.re < M && x->hi.im < M;
}

static void pack(Felt *r, Quad x)
{
    r->limb[0] = x.lo.re | (x.lo.im << 36);
    r->limb[1] = (x.lo.im >> 28) | (x.hi.re << 8) | (x.hi.im << 44);
    r->limb[2] = x.hi.im >> 20;
    r->limb[3] = 0;
}

static M31 add(M31 a, M31 b)
{
    M31 sum;

    sum = a + b;
    return sum >= M ? sum - M : sum;
}

static M31 sub(M31 a, M31 b)
{
    return a < b ? a + M - b : a - b;
}

static M31 mul(M31 a, M31 b)
{
    M31 t;

    t = a * b;
    return add(t & M, t >> 31);
}

static Pair plus(Pair a, Pair b)
{
    Pair r;

    r.re = add(a.re, b.re);
    r.im = add(a.im, b.im);
    return r;
}

static Pair minus(Pair a, Pair b)
{
    Pair r;

    r.re = sub(a.re, b.re);
    r.im = sub(a.im, b.im);
    return r;
}

static Pair times(Pair a, Pair b)
{
    Pair r;
    M31 rr, ii;

    rr = mul(a.re, b.re);
    ii = mul(a.im, b.im);
    r.re = sub(rr, ii);
    r.im = sub(mul(add(a.re, a.im), add(b.re, b.im)), add(rr, ii));
    return r;
}

static Pair times_nonresidue(Pair a)
{
    Pair r;

    r.re = sub(add(a.re, a.re), a.im);
    r.im = add(add(a.im, a.im), a.re);
    return r;
}

static Quad product(Quad a, Quad b)
{
    Pair ll, hh;
    Quad r;

    ll = times(a.lo, b.lo);
    hh = times(a.hi, b.hi);
    r.lo = plus(ll, times_nonresidue(hh));
    r.hi = minus(times(plus(a.lo, a.hi), plus(b.lo, b.hi)), plus(ll, hh));
    return r;
}

static int invert(Quad *b)
{
    Pair norm, inv;
    M31 n, power, x;

    norm = minus(times(b->lo, b->lo), times_nonresidue(times(b->hi, b->hi)));
    n = add(mul(norm.re, norm.re), mul(norm.im, norm.im));
    if (!n)
        return 0;
    /* Invert the final nonzero base field norm with Fermat's theorem. */
    x = 1;
    for (power = M - 2; power; power >>= 1) {
        if (power & 1)
            x = mul(x, n);
        n = mul(n, n);
    }
    inv.re = mul(norm.re, x);
    inv.im = sub(0, mul(norm.im, x));
    b->lo = times(b->lo, inv);
    inv.re = sub(0, inv.re);
    inv.im = sub(0, inv.im);
    b->hi = times(b->hi, inv);
    return 1;
}

int cvm_qm(Felt *r, const Felt *a, const Felt *b, int op)
{
    Quad x, y, out;

    if (!unpack(&x, a) || !unpack(&y, b))
        return 0;
    switch (op) {
    case CVM_QM_ADD:
        out.lo = plus(x.lo, y.lo);
        out.hi = plus(x.hi, y.hi);
        break;
    case CVM_QM_SUB:
        out.lo = minus(x.lo, y.lo);
        out.hi = minus(x.hi, y.hi);
        break;
    case CVM_QM_MUL:
        out = product(x, y);
        break;
    case CVM_QM_DIV:
        if (!invert(&y))
            return 0;
        out = product(x, y);
        break;
    default:
        return 0;
    }
    pack(r, out);
    return 1;
}
