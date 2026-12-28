#ifndef BF_FEE_INTERNAL_H
#define BF_FEE_INTERNAL_H
#include "blockifier.h"

typedef struct {
    unsigned long steps, range, pedersen, bitwise, keccak, holes, steps_arg, pedersen_arg;
    unsigned long debit, debit_arg, unavailable;
} BfSysRow;

typedef struct {
    unsigned long steps, range, pedersen, poseidon, steps_arg, pedersen_arg, poseidon_arg;
    unsigned long divisor;
} BfTxRow;

struct BfSchedule {
    const char *version;
    const BfSysRow *sys;
    const BfTxRow *tx;
    unsigned long steps_per_l1, rates[CVM_MUL_MOD + 1];
    unsigned long kzg_steps, kzg_range, alloc_l1, alloc_data, alloc_l2;
    unsigned long data, code, proof, key_weight, old_data[2], old_code[2];
    BfGas handler_bounds;
    CvmBuiltinPrices builtins;
    unsigned long execute_gas, validate_gas, execute_steps, validate_steps;
    unsigned long max_data, max_keys, max_events, block_unit, time_unit, accounts[3];
    int tip, arena_cells, outer_events_only, block_execute, block_validate_deploy;
    int strip_frames, forbid_redeclaration, enable_reverts, sierra, config_v4;
    int comprehensive_diff, migrate_hashes, require_v2;
    unsigned long proof_versions;
    size_t nprograms;
    const Felt *programs;
    int candidate; /* Also for new blocks, not only to replay old ones. */
};

int bf_schedule_known(const BfSchedule *);
/* The rules for the version in the block, or NULL. */
const BfSchedule *bf_block_schedule(const BfBlock *, int replay);

/* Format one failed postcheck using the original bill and balances. */
size_t bf_fee_post_text(const BfSchedule *, char out[256], BfFeeStatus status, const BfFeeSpec *spec,
                        const BfBill *bill, const Felt *low, const Felt *high);
#endif
