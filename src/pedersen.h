#ifndef CVM_PEDERSEN_INTERNAL_H
#define CVM_PEDERSEN_INTERNAL_H

#include "curve.h"

/* The left component includes the shift point. The right component
 * contributes only its own two bases. Z = 0 is a legitimate component. */
typedef struct { Felt x, y, z; } CvmPoint;
void cvm_pedersen_part(CvmPoint *p, const Felt *x, int side,
                       const CvmPedersenTable *table);
void cvm_pedersen_combine(Felt *out, const CvmPoint *a, const CvmPoint *b);

/* x^3 + x + beta, the square of y for a point of the curve. */
void cvm_curve_square(Felt *out, const Felt *x);

/* Retain one operand's contribution in a VM frame. The shift point
 * also includes the high digit of the other operand. previous predicts
 * the next side to save, but never authorizes reuse. */
typedef struct {
    Felt key;
    CvmPoint partial;
    int high, valid, side;
    Felt previous;
} PedersenPrefix;
int cvm_pedersen_memo(Felt *out, const Felt in[2],
                      const CvmPedersenTable *table, PedersenPrefix *prefix);
#ifdef CVM_USE_INT128
#define CVM_PED_GROUP 16
__attribute__((visibility("hidden")))
int cvm_pedersen_group(Felt *out, const Felt *in, size_t n,
                       const CvmPedersenTable *table, PedersenPrefix *prefix);
#endif
#endif
