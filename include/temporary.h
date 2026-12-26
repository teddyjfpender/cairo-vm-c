#ifndef CVM_TEMPORARY_H
#define CVM_TEMPORARY_H
#include "cvm.h"

/* Optional end-of-run transfer. Reserve n negative segments, indexed -1-i.
 * Raw reads and writes see the negative coordinates until finish. All rules
 * arrive together at finish: dst[i] is the destination of (-1-i,0).
 * Destinations may chain but must terminate in ordinary mutable segments
 * (not the program, builtins or arena metadata). No felt destinations.
 *
 * End execution first. Only memory is translated. Keep code and trace PCs
 * permanent. Do not resume execution with stale host or dictionary handles.
 * Call once before runner finalization or export. On failure memory and
 * extents are unchanged, and the caller can correct the rules and retry.
 * On success only permanent segments remain. Reset reopens an empty set
 * of the same reservations. No allocations after setup. */
CvmError cvm_temp_reserve(Cvm *v, const size_t *caps, size_t n);
CvmError cvm_temp_finish(Cvm *v, const CvmAddr *dst, size_t n);
#endif
