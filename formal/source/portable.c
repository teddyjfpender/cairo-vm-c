/* PC 6 in the portable C89 backend. Check the four public result limbs
 * against independent radix-2^32 columns for a word times an RC128.
 * Inputs may have identical values, and the result may alias either. */
#include "felt.h"

#ifdef CVM_USE_INT128
#error "This harness requires the portable backend"
#endif

#define HALF 0xffffffffUL
typedef unsigned long Digit;
typedef struct { Digit low, high; } Pair;
extern Digit nondet_word(void);

static Pair columns(Digit x, Digit y)
{
    Pair p;
    Digit l, c, d;
    if ((x | y) <= HALF) {
        p.low = x*y;
        p.high = 0;
    } else {
        l = (x & HALF) * (y & HALF);
        c = (x >> 32) * (y & HALF) + (l >> 32);
        d = (c & HALF) + (x & HALF) * (y >> 32);
        p.low = (l & HALF) | (d << 32);
        p.high = (x >> 32) * (y >> 32) + (c >> 32) + (d >> 32);
    }
    return p;
}

int main(void)
{
    Felt factor = {{0}}, quotient = {{0}}, out;
#if defined(ALIAS_FACTOR)
    Felt *r = &factor;
#elif defined(ALIAS_QUOTIENT)
    Felt *r = &quotient;
#else
    Felt *r = &out;
#endif
    Digit b = nondet_word(), x = nondet_word(), y = nondet_word();
    Digit low, mid, high, t0, t1, t2, t3;
    Pair p, q;
#ifdef REVERSED
    /* Split the two pointer choices in felt_mul. The first case covers
     * high word zero. The second maps onto all nonzero high words. */
#ifdef ZERO_HIGH
    y = 0;
#else
    y = y ? y : 1;
#endif
#endif
    factor.limb[0] = b;
    quotient.limb[0] = x;
    quotient.limb[1] = y;

    if (!y) {
#ifdef REVERSED
        p = columns(x,b);
#else
        p = columns(b,x);
#endif
        low = p.low;
        mid = p.high;
        high = 0;
    } else if (b < 2) {
        low = b ? x : 0;
        mid = b ? y : 0;
        high = 0;
    } else if (b <= HALF) {
        t0 = (x & HALF)*b;
        t1 = (x >> 32)*b + (t0 >> 32);
        t2 = (y & HALF)*b + (t1 >> 32);
        t3 = (y >> 32)*b + (t2 >> 32);
        low = (t0 & HALF) | (t1 << 32);
        mid = (t2 & HALF) | (t3 << 32);
        high = t3 >> 32;
    } else {
        p = columns(x,b);
        q = columns(y,b);
        low = p.low;
        mid = q.low + p.high;
        high = q.high + (mid < p.high);
    }

#ifdef REVERSED
    felt_mul(r,&quotient,&factor);
#else
    felt_mul(r,&factor,&quotient);
#endif
    __CPROVER_assert(r->limb[0] == low, "portable product limb 0");
    __CPROVER_assert(r->limb[1] == mid, "portable product limb 1");
    __CPROVER_assert(r->limb[2] == high, "portable product limb 2");
    __CPROVER_assert(r->limb[3] == 0, "portable product limb 3");
    return 0;
}
