#ifndef SNOS_OUTPUT_H
#define SNOS_OUTPUT_H
#include "registry.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SNOS_SUMMARY_JSON, SNOS_PLAN_JSON, SNOS_WITNESS_JSON, SNOS_WITNESS_ZSTD
} SnosFormat;
typedef struct SnosOutput SnosOutput;
/* A sink accepts an entire nonempty borrowed chunk by returning 1.
 * Backpressure is synchronous. No reentry or retention of the pointer. */
typedef int (*SnosOutputSink)(void *ctx, const unsigned char *data, size_t size);
typedef struct { size_t json_bytes, written_bytes; } SnosOutputStats;

/* One bounded writer per caller. The format and callback persist across
 * blocks. The context must outlive the writer. */
SnosOutput *snos_output_new(SnosFormat format, SnosOutputSink sink, void *ctx);
void snos_output_free(SnosOutput *out);
/* Serialize an unmodified, successfully staged nonempty block with full
 * witness capture. This encoder does not verify arbitrary structs. Keep
 * the pending view alive and unchanged through return. One JSON line
 * per block, optionally wrapped in one checksummed Zstandard frame.
 * On error discard any partial frame or line. The writer may be reused
 * with a reset sink. Flush and acknowledge delivery before committing. */
const char *snos_output_write(SnosOutput *out, const SnosPending *block, SnosOutputStats *stats);

#ifdef __cplusplus
}
#endif
#endif
