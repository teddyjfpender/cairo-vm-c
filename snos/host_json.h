#ifndef SNOS_HOST_JSON_H
#define SNOS_HOST_JSON_H

#ifdef __cplusplus
extern "C" {
#endif

#include "fresh.h"
#include "host.h"

typedef struct {
    SnosHostRequest request;
    size_t bytes;
} SnosDecoded;

/* Decode an unmodified snos_input_parse result into separate malloc storage.
 * On success, the JSON input may be closed. Set read, resolve and context
 * before calling snos_host_run with a different output arena. Always retain
 * the authenticated parent and class images throughout execution.
 * Returns NULL on success or a static message. index is optional. */
const char *snos_host_decode(const SnosInput *input, void *arena, size_t capacity,
                             SnosDecoded *out, size_t *index);

/* Compare a successful execution with the original RPC receipts, including
 * ordered events, ordered messages and gas. Keep input open for this call. */
const char *snos_host_check_receipts(const SnosInput *input, const SnosCapture *out,
                                     size_t *index);

/* Compare the canonical state maps with the uncompressed execution journal.
 * This compares effects, not the authenticated Patricia roots. */
const char *snos_host_check_diff(const SnosInput *input, const SnosCapture *out);

#ifdef __cplusplus
}
#endif
#endif
