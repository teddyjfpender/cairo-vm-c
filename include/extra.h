#ifndef CVM_EXTRA_H
#define CVM_EXTRA_H

#include "cvm.h"

/* Standalone Cairo 1 hint operations. A nonzero return signals success.
 * Malformed values return 0. Outputs may overlap the inputs. */
int cvm_isqrt(Felt *out, const Felt *value);
/* Input limbs are 128 bits. Outputs are two 64-bit square-root limbs,
 * two 128-bit remainder limbs, and the bit [2*root - remainder >= 2^128].
 * All limb pairs are least significant first. */
int cvm_isqrt256(Felt out[5], const Felt in[2]);
/* Smaller root of value, or of 3*value if value is a nonresidue. */
int cvm_field_sqrt(Felt *out, const Felt *value);
/* MaybeRelocatable order. Addresses precede integers and are ordered
 * by signed segment index first, then by unsigned offset. */
int cvm_le_addr(Felt *out, const CvmValue *lhs, const CvmValue *rhs);

/* Write (remainder, quotient) for each of the two shorter arcs.
 * Return 1 + excluded index on success, 0 on malformed input. */
int cvm_small_arcs(Felt out[4], const Felt *a, const Felt *b);

#endif
