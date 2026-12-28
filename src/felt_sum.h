#ifndef CVM_FELT_SUM_H
#define CVM_FELT_SUM_H
#include "felt.h"
#include "borrow.h"

/* Shared by the public field operation and dependent addition chains
 * where an out-of-line call would reload the last two outputs. */
#ifdef __GNUC__
__attribute__((always_inline)) __inline__
#endif
static void cvm_felt_sum(Felt *r, const Felt *a, const Felt *b)
{
    const unsigned long top = 0x0800000000000011UL;
    unsigned long x, y, z, h, c, borrow;

    x = cvm_add_word(a->limb[0], b->limb[0], 0, &c);
    y = cvm_add_word(a->limb[1], b->limb[1], c, &c);
    z = cvm_add_word(a->limb[2], b->limb[2], c, &c);
    h = a->limb[3] + b->limb[3] + c;
    /* p is (top,0,0,1). A nonzero low limb settles a high
       tie and can absorb the entire low correction without a
       borrow. Preserve the full chain when that limb is zero. */
    if (x) {
        c = h >= top;
        r->limb[0] = x - c;
        r->limb[1] = y;
        r->limb[2] = z;
        r->limb[3] = h - c*top;
        return;
    }
    c = h >= top + !(y | z);
    r->limb[0] = 0UL - c;
    r->limb[1] = cvm_sub_word(y, 0, c, &borrow);
    r->limb[2] = cvm_sub_word(z, 0, borrow, &borrow);
    r->limb[3] = h - c*top - borrow;
}

#endif
