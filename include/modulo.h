#ifndef CVM_MODULO_H
#define CVM_MODULO_H

#include "cvm.h"

/* mul = 0 for add_mod, 1 for mul_mod. Each integer uses four little-endian
 * 96-bit words. Check congruence, allowing unreduced operands and results.
 * Return 0 for a malformed word, zero modulus or failed relation. */
int cvm_mod_check(int mul, const Felt p[4], const Felt a[4],
                  const Felt b[4], const Felt c[4]);

/* Validate a seven-cell header and its referenced offsets and values. */
int cvm_mod_instance(const Cvm *vm, CvmAddr header, int mul);
/* Validate all instances and batch continuity. The caller checks the
 * program's stop pointer against the validated segment size. */
int cvm_mod_segment(const Cvm *vm, long segment, int mul);

#endif
