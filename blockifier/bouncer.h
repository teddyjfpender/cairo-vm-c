#ifndef BF_BOUNCER_H
#define BF_BOUNCER_H

#include "engine.h"
#include "fee.h"
#include "state.h"

typedef struct BfBouncer BfBouncer;
typedef struct { Felt address, key; } BfVisited;
typedef struct {
    unsigned long l1_gas, message_segment_length, n_events, state_diff_size;
    unsigned long sierra_gas, n_txs, proving_gas, receipt_l2_gas;
} BfBouncerWeights;

typedef struct {
    BfBouncerWeights capacity;
    unsigned long instances[CVM_MUL_MOD + 1], blake_instances;
} BfBouncerConfig;

void bf_bouncer_defaults(BfBouncerConfig *config);
BfBouncer *bf_bouncer_create(const BfBouncerConfig *config);
void bf_bouncer_destroy(BfBouncer *b);
BfBouncerWeights bf_bouncer_weights(const BfBouncer *b);
/* A single outer boundary around an entire candidate. */
int bf_bouncer_begin(BfBouncer *b);
int bf_bouncer_commit(BfBouncer *b);
int bf_bouncer_rollback(BfBouncer *b);
/* After the final transaction, allocate aliases and apply queued class
 * migrations atomically. Call before reading the final block diff. */
int bf_bouncer_finalize(BfBouncer *b, BfState *state);

/* Split the block summary by class using the same prices as admission.
 * On an invalid schedule or overflow, leave both outputs unchanged. */
int bf_class_gas(const BfBouncerConfig *config, const BfVmUsage *cost,
                 unsigned long *sierra, unsigned long *proving);

/* OS estimates. Supply original CASM words (no trailer), entry descriptors
 * and either the exact top-level segment lengths or NULL,0 for a single
 * unsegmented leaf. Migration costs include both V1 and V2 hashing. */
int bf_casm_resources(const Felt *code, size_t words, const CvmEntry *entries,
                      size_t count, const size_t *segments, size_t nsegments,
                      BfVmUsage *hash, BfVmUsage *migration);
/* Select the deployed OS explicitly at class compilation. Cache entries
 * must be keyed by both the class hash and this profile. */
typedef enum { BF_PUBLIC_OS = 0, BF_CHAINED_OS = 1 } BfPricing;
int bf_casm_resources_for(BfPricing pricing,
                      const Felt *code, size_t words, const CvmEntry *entries,
                      size_t count, const size_t *segments, size_t nsegments,
                      BfVmUsage *hash, BfVmUsage *migration);
int bf_cairo0_resources(size_t words, size_t entries, size_t builtins,
                        BfVmUsage *hash);
#endif
