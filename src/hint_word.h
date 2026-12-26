#ifndef CVM_HINT_WORD_H
#define CVM_HINT_WORD_H
#include "internal.h"

/* Both results are local temporaries, disjoint from the input felts.
 * A miss leaves both proposals untouched. */
static int hint_divmod(const Felt *a, const Felt *b, Felt *q, Felt *r)
{
    int k;
    if (b->limb[0] && FITS_WORD(*a) && FITS_WORD(*b)) {
        /* Unsigned u64 division has no overflow. Zero and wider
         * operands retain their existing paths. This proposes both
         * cells only. CASM still checks the witness (formal/Hints). */
        q->limb[0] = a->limb[0] / b->limb[0];
        r->limb[0] = a->limb[0] % b->limb[0];
        q->limb[1] = q->limb[2] = q->limb[3] = 0;
        r->limb[1] = r->limb[2] = r->limb[3] = 0;
    } else if (!b->limb[0] && !b->limb[3] &&
               ((b->limb[1] == 1 && !b->limb[2]) ||
                (b->limb[2] == 1 && !b->limb[1]))) {
        k = b->limb[1] ? 1 : 2;
        q->limb[0] = a->limb[k];
        q->limb[1] = a->limb[k+1];
        q->limb[2] = k == 1 ? a->limb[3] : 0;
        q->limb[3] = 0;
        r->limb[0] = a->limb[0];
        r->limb[1] = k == 2 ? a->limb[1] : 0;
        r->limb[2] = r->limb[3] = 0;
    } else if (b->limb[1] == (1UL << 59) && !(b->limb[0] | b->limb[2] | b->limb[3])) {
        /* Split exactly at bit 123. Inputs may exceed 2^251. */
        q->limb[0] = (a->limb[1] >> 59) | (a->limb[2] << 5);
        q->limb[1] = (a->limb[2] >> 59) | (a->limb[3] << 5);
        q->limb[2] = a->limb[3] >> 59;
        q->limb[3] = 0;
        r->limb[0] = a->limb[0];
        r->limb[1] = a->limb[1] & ((1UL << 59)-1);
        r->limb[2] = r->limb[3] = 0;
    } else return 0;
    return 1;
}

#endif
