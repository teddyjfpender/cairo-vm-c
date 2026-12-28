#ifndef SNOS_EMPTY_H
#define SNOS_EMPTY_H

#include "fresh.h"
#include "host.h"

/* Preconditions: the unmodified input has passed snos_input_empty, and
 * an opening against the SAME parent root proves contract 2 has zero
 * class hash, zero nonce and storage[0] == *counter. The caller owns
 * that evidence. This function checks the Blockifier execution against
 * those facts. It does not verify a detached counter on its own.
 *
 * Pass a disjoint malloc arena as for snos_host_run. On success return
 * NULL and an owned capture in the caller's storage. On error return
 * a static diagnostic and an empty capture. Starknet 0.14.3 or 0.14.4, empty only. */
const char *snos_run_empty(const SnosInput *s, const Felt *counter,
                           void *arena, size_t size, SnosCapture *result);

#endif
