#ifndef CVM_RUNNER_H
#define CVM_RUNNER_H
#include "builtin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Static CairoZero layouts, following CairoVM.Runner. The proof flag
 * selects the canonical proof entry and stack only. It does not pad a
 * trace or produce a proof. Supply main for execution, start/end for proof. */
#define CVM_DECLARATIONS 11
typedef struct {
    const char *layout;
    const CvmBuiltin *declared;
    size_t count;
    int proof, modular, allow_missing;
    size_t entry, finish;
} CvmConfig;

/* Output from cvm_prepare_runner. Treat as immutable. No pointers into
 * the configuration survive planning. Segment zero is the code image. */
typedef struct {
    CvmRegs initial;
    CvmAddr target;
    size_t count, active, zero, segments;
    int proof;
    CvmBuiltin kinds[CVM_DECLARATIONS];
    size_t bindings[CVM_DECLARATIONS];
} CvmRunner;

CvmError cvm_prepare_runner(CvmRunner *q, const CvmConfig *config);
/* On a fresh VM, or on one previously used with the same layout. */
CvmError cvm_initialize(Cvm *v, const CvmRunner *q);
/* Validate final PC, saved FP, unextended code, supplied builtin results,
 * and return pointers. The caller must also verify its own hint scopes. */
CvmError cvm_finish(const Cvm *v, const CvmRunner *q, size_t *return_base);
/* The same, and write the builtin outputs that no instruction asked for. */
CvmError cvm_finish_complete(Cvm *v, const CvmRunner *q, size_t *return_base);

typedef struct { CvmWord base, width; } CvmRange;
typedef struct { CvmWord pc, ap, fp; } CvmAbsolute;
/* out has count entries, one per segment. Passing NULL sizes uses observed
 * extents. If supplied, sizes must cover every populated cell. */
CvmError cvm_ranges(const Cvm *v, const size_t *sizes, CvmRange *out, size_t count);
CvmError cvm_relocate_pointer(const CvmRange *ranges, size_t count, CvmAddr a,
                              CvmWord *key);
CvmError cvm_relocate_cell(const CvmRange *ranges, size_t count, CvmAddr a,
                           CvmWord *key);
CvmError cvm_relocate_regs(const CvmRange *ranges, size_t count, CvmRegs regs,
                           CvmAbsolute *out);
/* Called once per assigned cell, increasing absolute address, no holes.
 * The value is borrowed only for this call. Keep the VM and ranges stable
 * throughout export, including during callbacks. On error discard any
 * partially written export. */
typedef CvmError (*CvmSink)(void *context, CvmWord key, const Felt *value);
CvmError cvm_relocate_memory(const Cvm *v, const CvmRange *ranges, size_t count,
                             CvmSink write, void *context);

#ifdef __cplusplus
}
#endif
#endif
