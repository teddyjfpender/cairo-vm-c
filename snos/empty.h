#ifndef SNOS_EMPTY_H
#define SNOS_EMPTY_H

#ifdef __cplusplus
extern "C" {
#endif

#include "fresh.h"
#include "host.h"

/* Use the unmodified parse result of snos_input_fetch_system. Require
 * both proofs against the same parent root before running Blockifier.
 * The caller supplies disjoint malloc storage and trusted header anchors.
 * Success returns NULL and a view into the arena. Failure leaves no view.
 * Only the single history write in empty 0.14.3 or 0.14.4 blocks is supported. */
const char *snos_checked_empty(const SnosInput *s, void *arena, size_t size,
                               SnosCapture *result);

#ifdef __cplusplus
}
#endif
#endif
