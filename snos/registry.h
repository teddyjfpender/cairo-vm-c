#ifndef SNOS_REGISTRY_H
#define SNOS_REGISTRY_H

#include "snos.h"

/* Immutable Sierra V2 classes of one parent, for Invoke-only execution.
 * Use the same engine as the session. The caller independently pins the
 * full CASM (including hints), Sierra version and pricing profile. Only
 * the V2 compiled hash and class membership are checked by the proof.
 * This registry never authenticates a missing class or declaration. */
typedef struct SnosRegistry SnosRegistry;
SnosRegistry *snos_registry_new(const CvmEngine *engine, BfPricing pricing);
/* Feed one class at a time in ascending numeric class hash order. The
 * caller may release the JSON immediately. The registry owns the images.
 * See SNOS_MAX_KEYS for the upper bound on one class proof. */
const char *snos_registry_add(SnosRegistry *r, const Felt *hash,
                              struct json_object *casm, int sierra_gas);
/* Bind to a verified account index and the classes-only storage proof.
 * The registry borrows parent until freed. The JSON proof may be freed
 * after this call. Binding is irreversible on success. */
const char *snos_registry_bind(SnosRegistry *r, const SnosInput *input,
                               SnosParent *parent, const struct json_object *proof);
/* Return a state reader that checks every hydrated read and the complete
 * storage/nonce transition. The session and registry must outlive use.
 * A distinct session per worker pool allows sharing a bound registry. */
CvmError snos_registry_state(SnosRegistry *r, BfSession *session,
                             size_t workers, SnosState *out);
void snos_registry_free(SnosRegistry *r);
#endif
