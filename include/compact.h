#ifndef CVM_COMPACT_H
#define CVM_COMPACT_H

#include "cvm.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Opt-in base CPU for plain programs. The immutable CvmProgram is shared
 * with ordinary machines and must outlive this worker. Mutable segments
 * use 32 bytes per cell, including the suffix of segment zero. Addresses,
 * values, errors and pre-step trace rows are the same as in cvm.h.
 *
 * This is a separate handle. No extension, builtin, hint, temporary
 * segment, generated module or contract services are attached. */
typedef struct CvmCompact CvmCompact;
CvmCompact *cvm_compact_new(const CvmProgram *program, const size_t *caps,
                            size_t segments);
void cvm_compact_free(CvmCompact *vm);
void cvm_compact_reset(CvmCompact *vm);
CvmRegs cvm_compact_regs(const CvmCompact *vm);
void cvm_compact_start(CvmCompact *vm, CvmRegs regs);
void cvm_compact_require_v4(CvmCompact *vm, int enabled);
void cvm_compact_assigned_only(CvmCompact *vm, int enabled);
size_t cvm_compact_size(const CvmCompact *vm, long segment);
CvmValue cvm_compact_read(const CvmCompact *vm, CvmAddr a);
CvmError cvm_compact_write(CvmCompact *vm, CvmAddr a, CvmValue value);
CvmError cvm_compact_step(CvmCompact *vm);
/* Like cvm_run: stop before fetch, count successful steps only, and
 * preserve the state at the start of a rejected step. fast=0 selects
 * the same checked CPU used by cvm_step. */
CvmError cvm_compact_run(CvmCompact *vm, size_t budget, const CvmAddr *stop,
                         CvmRegs *trace, size_t *done, int fast);

#ifdef __cplusplus
}
#endif
#endif
