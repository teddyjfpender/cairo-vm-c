#ifndef SNOS_ACCESS_H
#define SNOS_ACCESS_H
#ifdef __cplusplus
extern "C" {
#endif

#include "host.h"

/* A loading plan, never a source of values. Account keys include reads
 * retained after reverts. Addresses with only metadata have zero keys.
 * A deletion may require an additional sibling opening. Use
 * snos_deletion_keys after opening the listed keys. Class hashes are
 * returned separately. All arrays are sorted in numeric order. */
typedef struct {
    Felt address;
    const Felt *keys, *deletions;
    size_t count, ndeleted;
} SnosAccess;
typedef struct {
    const SnosAccess *accounts;
    const Felt *classes;
    size_t count, nclasses, nkeys;
} SnosAccessPlan;

/* Pass an unmodified completed capture. The result owns a copy of the
 * keys and outlives both the capture and the registry. Never use this
 * list to omit unknown reads or accept an unauthenticated opening. */
CvmError snos_access_plan(const SnosCapture *capture, SnosAccessPlan **out);
void snos_access_free(SnosAccessPlan *plan);

#ifdef __cplusplus
}
#endif
#endif
