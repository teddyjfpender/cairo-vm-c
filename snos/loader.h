#ifndef SNOS_LOADER_H
#define SNOS_LOADER_H

#include "registry.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    Felt hash;
    struct json_object *casm;
    int sierra_gas;
} SnosClassSource;

/* Supply one independently pinned V2 CASM tree (including hints), its
 * class hash and Sierra metering flag (0 or 1). Reject duplicate JSON
 * keys before constructing the tree. Index order must be strictly
 * increasing by numeric 251-bit class hash, as for snos_registry_add.
 *
 * The loader zeroes *out before each call. Return NULL on success or a
 * static diagnostic. Transfer one owned reference to a private JSON
 * tree in out->casm. Even on error the loader releases that reference
 * on the same thread before requesting another class. Never retain out.
 *
 * With workers > 1, calls may overlap, arrive out of order or run beyond
 * the first error. Synchronize shared context, never wait for another
 * index and keep the pinned source stable until load returns. Each
 * index is requested at most once. A single worker runs on the caller. */
typedef const char *(*SnosClassRead)(void *ctx, size_t index, SnosClassSource *out);

/* Build an unbound registry. count is 1..SNOS_MAX_KEYS and workers is
 * 1..BF_MAX_WORKERS. At most min(count, workers, 6) trees are live,
 * including the caller's. Fewer threads may run under resource pressure.
 * All callbacks and compilation finish before return. Bind to a verified
 * parent and class proof before use. The engine must outlive the result.
 *
 * Success returns NULL and transfers *out to the caller. Free with
 * snos_registry_free. Failure returns a static reason and sets *out to
 * NULL. Optional failed_index reports the first failing source index,
 * or SIZE_MAX on success and errors unrelated to an individual class. */
const char *snos_registry_load(const CvmEngine *engine, BfPricing pricing,
                               size_t count, size_t workers, SnosClassRead read,
                               void *ctx, SnosRegistry **out, size_t *failed_index);

#ifdef __cplusplus
}
#endif
#endif
