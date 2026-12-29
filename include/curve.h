#ifndef CVM_CURVE_H
#define CVM_CURVE_H

#include <stddef.h>
#include "felt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Variable time, for public VM inputs. Output may alias inputs. Return 0
   and leave output untouched for invalid inputs or EC_OP failures. */
int cvm_pedersen(Felt *out, const Felt in[2]);
int cvm_on_curve(const Felt xy[2]);
/* Inputs P.x, P.y, Q.x, Q.y, m. Returns coordinates of P + m Q after
   checking both input points and every visited affine x pair. */
int cvm_ec_op(Felt out[2], const Felt in[5]);

/* X-only Stark signature verification. Return 1 only on .ok true in
   CairoVM.Builtin.Ecdsa.verify. Rejection and exceptional cases return 0. */
int cvm_ecdsa(const Felt *key, const Felt *msg, const Felt *r, const Felt *s);

/* Optional window table. Build once, share read-only across VMs, and free
   after the last user. A null table selects direct evaluation. The default
   11-bit signed windows take about 2.77 MiB. Compile curve.c
   with CVM_PEDERSEN_BITS from 8 to 14 to trade setup and memory for fewer
   additions per call. For example, 8-bit windows take about 0.5 MiB. */
typedef struct CvmPedersenTable CvmPedersenTable;
CvmPedersenTable *cvm_pedersen_table_new(void);
/* Same immutable table plus one known public left operand. This copies
   the operand and supports arbitrary pairs. Invalid prefixes return NULL. */
CvmPedersenTable *cvm_pedersen_table_for_prefix(const Felt *left);
void cvm_pedersen_table_free(CvmPedersenTable *table);
int cvm_pedersen_fast(Felt *out, const Felt in[2], const CvmPedersenTable *table);
/* Hash count independent, contiguous pairs to count words. Arrays must
   be disjoint or out == pairs. A zero count succeeds. Invalid words,
   null nonempty spans or size overflow fail before any output write.
   A null table selects the portable scalar algorithm. */
int cvm_pedersen_many(Felt *out, const Felt *pairs, size_t count,
                      const CvmPedersenTable *table);
#ifdef __cplusplus
}
#endif
#endif
