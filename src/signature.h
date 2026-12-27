#ifndef CVM_SIGNATURE_H
#define CVM_SIGNATURE_H

#include "jacobian.h"

#define CVM_SIGN_WIDTH 4
#define CVM_SIGN_MULTIPLES ((1 << CVM_SIGN_WIDTH)-1)

/* Reject before attempting a square root. Each scalar is in [0,2^251)
   and both signature components must be nonzero. */
static int cvm_signature_inputs(const Felt *key, const Felt *msg,
                                const Felt *r, const Felt *s)
{
    return felt_valid(key) && !((r->limb[3] | s->limb[3] | msg->limb[3]) >> 59)
        && (r->limb[0] | r->limb[1] | r->limb[2] | r->limb[3])
        && (s->limb[0] | s->limb[1] | s->limb[2] | s->limb[3]);
}

/* Internal only. Callers must check cvm_signature_inputs and supply
   the smaller square root of x^3 + x + beta. Rows, when present, are
   the immutable generator multiples from a compatible curve table. */
int cvm_ecdsa_lifted(const Felt *x, const Felt *y, const Felt *msg,
                     const Felt *r, const Felt *s,
                     const Affine (*rows)[CVM_SIGN_MULTIPLES]);
#endif
