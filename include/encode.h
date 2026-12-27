#ifndef CVM_ENCODE_H
#define CVM_ENCODE_H
#include "runner.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Same little-endian binary records as cairo_vm::cairo_run. The caller
 * supplies a synchronous byte sink. Discard output on any error. */
typedef CvmError (*CvmBytes)(void *context, const unsigned char *data, size_t n);
CvmError cvm_encode_trace(const CvmRange *r, size_t count, const CvmRegs *trace,
                          size_t steps, CvmBytes sink, void *ctx);
CvmError cvm_encode_memory(const Cvm *v, const CvmRange *r, size_t count,
                           CvmBytes sink, void *ctx);

/* Unrelocated PIE memory.bin, 40 bytes per assigned cell in address order.
 * load validates and merges canonical records into initialized memory.
 * Supply the declared segment capacities. Bytes must remain immutable,
 * disjoint from VM storage. Check metadata and completeness separately. */
CvmError cvm_encode_pie(const Cvm *v, CvmBytes sink, void *ctx);
CvmError cvm_load_pie(Cvm *v, const unsigned char *data, size_t n);

#ifdef __cplusplus
}
#endif
#endif
