#ifndef CVM_QM31_H
#define CVM_QM31_H

#include "felt.h"

/* Coordinates use 36-bit strides with 31-bit canonical residues.
   On malformed input or division by zero return 0 without changing r.
   On success return 1. Output may alias either input. */
enum { CVM_QM_ADD = 1, CVM_QM_MUL, CVM_QM_SUB, CVM_QM_DIV };
int cvm_qm(Felt *r, const Felt *a, const Felt *b, int op);

#endif
