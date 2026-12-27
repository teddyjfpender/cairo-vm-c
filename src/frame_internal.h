#ifndef CVM_FRAME_INTERNAL_H
#define CVM_FRAME_INTERNAL_H
#include "engine.h"

/* The legacy interface exposes only a successful frame. The embedding
 * interface can also inspect a validated panic, with its journal discarded. */
CvmError cvm_frame_run(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                       CvmRegs *trace, size_t *done, int fast,
                       int testing, int *panicked);
/* Shared by the transaction host and the leaf ABI. The custom syscall
 * handler advances system itself. The frame still checks the final cursor,
 * builtin stops, return shape and gas bound before exposing any result. */
typedef struct {
    CvmHost host;
    int (*sample_point)(void *, Felt *);
    CvmAddr system;
} CvmDispatch;
CvmError cvm_frame_dispatch(Cvm *v, CvmFrame *f, const CvmHints *h,
                            size_t budget, CvmRegs *trace, size_t *done,
                            int fast, int testing, int *panicked, CvmDispatch *d);
CvmError cvm_worker_dispatch(CvmWorker *w, const CvmRequest *r,
                             CvmReceipt *out, CvmDispatch *d);
const CvmPedersenTable *cvm_engine_pedersen(const CvmEngine *e);
const CvmEntry *cvm_class_entries(const CvmClass *image, size_t *count);
#endif
