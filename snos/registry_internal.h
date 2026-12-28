#ifndef SNOS_REGISTRY_INTERNAL_H
#define SNOS_REGISTRY_INTERNAL_H
#include "registry.h"

/* Parallel compilation borrows the same *unchanging* registry. The
 * coordinator alone calls attach after joining all compiler threads.
 * Each successful stage owns an image. Attach consumes it on success. */
typedef struct SnosImage SnosImage;
const char *snos_registry_stage(const SnosRegistry *r, const Felt *hash,
                                struct json_object *casm, int sierra_gas, SnosImage **out);
const char *snos_registry_attach(SnosRegistry *r, const Felt *hash, SnosImage *image);
const char *snos_image_new(const CvmEngine *engine, BfPricing pricing, struct json_object *casm,
                           int sierra_gas, SnosImage **out);
const BfClass *snos_image_code(const SnosImage *image);
SnosImage *snos_image_retain(SnosImage *image);
void snos_image_drop(SnosImage *image);
/* Borrow only from a bound registry. Equality of the class root alone
 * does not identify the set of staged classes or their compiled images. */
const SnosClassIndex *snos_registry_opening(const SnosRegistry *r);
const BfClass *snos_registry_code(const SnosRegistry *r, const SnosClassIndex *opening,
                                  const Felt *hash);
/* Called only with the exact key/hash vectors used to verify opening. */
int snos_registry_bind_opened(SnosRegistry *r, const SnosInput *input, SnosParent *parent,
                              SnosClassIndex *opening, const Felt *keys, const Felt *hashes,
                              size_t count);
int snos_registry_compiled_at(const SnosRegistry *r, size_t i, Felt *key, Felt *compiled);
const CvmPedersenTable *snos_registry_table(const SnosRegistry *r);
#endif
