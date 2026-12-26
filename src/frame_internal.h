#ifndef CVM_FRAME_INTERNAL_H
#define CVM_FRAME_INTERNAL_H
#include "frame.h"

/* The legacy interface exposes only a successful frame. The embedding
 * interface can also inspect a validated panic, with its journal discarded. */
CvmError cvm_frame_run(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                       CvmRegs *trace, size_t *done, int fast,
                       int testing, int *panicked);
#endif
