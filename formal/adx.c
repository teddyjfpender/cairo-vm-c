/* Straight-line SysV ABI witnesses. No duplicate assembly or hand-fed
 * register assignments. Disassemble only, including on pre-ADX hosts. */
#include "residue.h"
#ifndef CVM_HAVE_ADX_PRODUCT
#error Missing native kernels
#endif
void multiply(Word *r, const Fe *a, const Fe *b) { cvm_mul_words(r,a,b); }
void square(Word *r, const Fe *a) { cvm_square_words(r,a); }
void mont_mul(Fe *r, const Fe *a, const Fe *b) { fe_mul_local(r,a,b); }
void mont_sqr(Fe *r, const Fe *a) { fe_sqr_local(r,a); }
