#ifndef CVM_PROOF_H
#define CVM_PROOF_H
#include "runner.h"

/* Canonical CairoZero proof runs, restricted to the hint-free plain
 * layout or small with at most the output builtin declared. */
typedef struct {
    size_t steps, padding, holes, return_base;
    unsigned rc_min, rc_max;
    size_t sizes[6];
} CvmProof;

/* Reset, run to __end__, execute its mandatory self-jump and pad to a
 * power of two satisfying layout bounds. steps includes padding.
 * trace has limit entries. seen is caller-owned scratch of at least
 * stack extent + output extent bytes. Only consume outputs on success.
 * Use sizes for relocation. This prepares a trace, not a STARK proof. */
CvmError cvm_proof_run(Cvm *v, const CvmConfig *cfg, size_t limit,
                       CvmRegs *trace, unsigned char *seen, size_t bytes,
                       CvmProof *out, int fast);
#endif
