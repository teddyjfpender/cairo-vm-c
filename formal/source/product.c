/* Natural radix-2^64 column obligations for the native DivMod
 * reconstruction. Deliberately enter through the public felt_mul to
 * include dispatch, aliasing and the placement of the high carry. */
#include <assert.h>
#include "felt.h"
typedef __uint128_t Double;
extern unsigned long nondet_word(void);
extern _Bool nondet_bool(void);

int main(void)
{
    Felt a = {{0}}, b = {{0}}, out;
    Felt *r = nondet_bool() ? &out : nondet_bool() ? &a : &b;
    Double lo, hi;
    a.limb[0] = nondet_word();
    b.limb[0] = nondet_word();
    b.limb[1] = nondet_word();
#ifdef REVERSED
    lo = (Double)b.limb[0]*a.limb[0];
    hi = (Double)b.limb[1]*a.limb[0] + (lo >> 64);
    felt_mul(r,&b,&a);
#else
    lo = (Double)a.limb[0]*b.limb[0];
    hi = (Double)a.limb[0]*b.limb[1] + (lo >> 64);
    felt_mul(r,&a,&b);
#endif
    assert(r->limb[0] == (unsigned long)lo);
    assert(r->limb[1] == (unsigned long)hi);
    assert(r->limb[2] == (unsigned long)(hi >> 64));
    assert(!r->limb[3]);
    return 0;
}
