#ifndef CVM_EC_H
#define CVM_EC_H
#include "builtin.h"

/* Faster EC_OP and field square roots with the results of cvm_ec_op and
 * felt_sqrt. Variable time, for public VM inputs only. An input that
 * the fast path cannot settle, including every rejection, is decided by
 * those reference functions. */

/* Public constants: doublings and 4-bit windows of the Stark generator,
 * and logarithm tables for square roots, about 280 KiB. Build once,
 * share read-only across VMs and threads, free after the last user. */
typedef struct CvmCurveTable CvmCurveTable;
CvmCurveTable *cvm_curve_table_new(void);
void cvm_curve_table_free(CvmCurveTable *table);

/* Doubling tables for bases that recur, such as account keys. A base
 * gets one on its third use. At most count tables of 16 KiB, replaced by
 * second chance. All storage is reserved here. No later call allocates.
 * One owner at a time. Results never depend on the contents. */
#define CVM_BASES 128
typedef struct CvmBases CvmBases;
CvmBases *cvm_bases_new(size_t count);
void cvm_bases_free(CvmBases *bases);
/* EC_OP calls that read a cached table, and tables built. */
void cvm_bases_stats(const CvmBases *bases, size_t *hits, size_t *built);

/* Either pointer may be null. Two null pointers select cvm_ec_op. */
int cvm_ec_op_fast(Felt out[2], const Felt in[5],
                   const CvmCurveTable *table, CvmBases *bases);
/* The smaller root. A nonresidue returns 0 and leaves out unchanged. */
int cvm_sqrt_fast(Felt *out, const Felt *value, const CvmCurveTable *table);
/* The Cairo 1 FieldSqrt hint, a root of value or of 3*value. */
int cvm_field_sqrt_fast(Felt *out, const Felt *value, const CvmCurveTable *table);

/* Bind to a VM. Both must outlive it. Reset keeps the binding. */
void cvm_use_curve(Cvm *v, const CvmCurveTable *table, CvmBases *bases);
#endif
