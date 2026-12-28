#ifndef BF_FEE_H
#define BF_FEE_H

#include "builtin.h"

/* The default fee model is Starknet 0.14.4. All prices, fees and each half of a balance
 * are unsigned 128-bit integers in the two low limbs of a Felt. */
typedef struct { unsigned long l1, l2, data; } BfGas;
typedef struct { Felt l1, l2, data; } BfPrices;
enum { BF_FEE_ALL, BF_FEE_L1, BF_FEE_LEGACY, BF_FEE_HANDLER };
typedef struct {
    BfPrices prices, max_prices;
    BfGas bounds;
    Felt max_fee;
    unsigned long tip;
    int mode, blob;
} BfFeeSpec;

enum { BF_FEE_INVOKE, BF_FEE_DECLARE, BF_FEE_DEPLOY_ACCOUNT,
       BF_FEE_L1_HANDLER, BF_FEE_DECLARE_V0 };
typedef struct {
    unsigned long steps, holes, blake;
    unsigned long builtins[CVM_MUL_MOD + 1]; /* instances, not cells */
} BfVmUsage;
typedef struct {
    int kind;
    /* Include proof facts. For L1 handlers, supply payload without sender. */
    unsigned long calldata, signature, code_bytes, proof;
    unsigned long event_keys, event_data, messages, payload_words;
    /* Net billable changes including sender fee slot, excluding sequencer. */
    unsigned long modified_contracts, storage_updates, class_updates;
    unsigned long compiled_updates, allocated;
    /* Disjoint Sierra- and VM-metered subtrees, excluding fee transfer. */
    unsigned long sierra, reverted_sierra, reverted_steps;
    BfVmUsage vm;
} BfUsage;
typedef struct { BfGas gas, da; Felt fee; } BfBill;
typedef enum {
    BF_FEE_OK, BF_FEE_INVALID, BF_FEE_OVERFLOW, BF_FEE_PRICE,
    BF_FEE_BOUNDS, BF_FEE_BALANCE
} BfFeeStatus;

/* OS transaction and DA overhead, excluding execution and syscall costs. */
BfFeeStatus bf_fee_os(const BfUsage *, int blob, BfVmUsage *out);
BfFeeStatus bf_fee_minimum(const BfFeeSpec *, const BfUsage *, BfGas *);
BfFeeStatus bf_fee_pre(const BfFeeSpec *, const BfUsage *,
                       const Felt *balance_low, const Felt *balance_high);
/* Gas-only variant for simulations. Leaves fee zero. */
BfFeeStatus bf_fee_gas(const BfFeeSpec *, const BfUsage *, BfBill *);
BfFeeStatus bf_fee_compute(const BfFeeSpec *, const BfUsage *, BfBill *);
/* BF_FEE_BOUNDS and BF_FEE_BALANCE also return a recommended revert fee.
 * Pass two NULL balance pointers only for the post-validation check. */
BfFeeStatus bf_fee_post(const BfFeeSpec *, const BfBill *,
                        const Felt *balance_low, const Felt *balance_high,
                        Felt *recommended);

/* Add the syscall's OS resources for a CairoSteps frame (optional vm).
 * Return the Sierra debit after compiler precharge. KeccakRound is the
 * additional charge per round, separate from the Keccak syscall. */
typedef enum {
    BF_SYS_CALL_CONTRACT, BF_SYS_DELEGATE_CALL, BF_SYS_DELEGATE_L1_HANDLER,
    BF_SYS_DEPLOY, BF_SYS_EMIT_EVENT, BF_SYS_GET_BLOCK_HASH,
    BF_SYS_GET_BLOCK_NUMBER, BF_SYS_GET_BLOCK_TIMESTAMP, BF_SYS_GET_CALLER_ADDRESS,
    BF_SYS_GET_CLASS_HASH_AT, BF_SYS_GET_CONTRACT_ADDRESS, BF_SYS_GET_EXECUTION_INFO,
    BF_SYS_GET_SEQUENCER_ADDRESS, BF_SYS_GET_TX_INFO, BF_SYS_GET_TX_SIGNATURE,
    BF_SYS_KECCAK, BF_SYS_KECCAK_ROUND, BF_SYS_LIBRARY_CALL,
    BF_SYS_LIBRARY_CALL_L1_HANDLER, BF_SYS_META_TX_V0, BF_SYS_REPLACE_CLASS,
    BF_SYS_SECP256K1_ADD, BF_SYS_SECP256K1_GET_POINT_FROM_X, BF_SYS_SECP256K1_GET_XY,
    BF_SYS_SECP256K1_MUL, BF_SYS_SECP256K1_NEW, BF_SYS_SECP256R1_ADD,
    BF_SYS_SECP256R1_GET_POINT_FROM_X, BF_SYS_SECP256R1_GET_XY,
    BF_SYS_SECP256R1_MUL, BF_SYS_SECP256R1_NEW, BF_SYS_SEND_MESSAGE_TO_L1,
    BF_SYS_SHA256_PROCESS_BLOCK, BF_SYS_SHA512_PROCESS_BLOCK,
    BF_SYS_STORAGE_READ, BF_SYS_STORAGE_WRITE, BF_SYS_COUNT
} BfSyscall;
BfFeeStatus bf_fee_syscall(BfVmUsage *vm, BfSyscall syscall,
                           unsigned long calldata, unsigned long *debit);

/* Exact Starknet version from an authenticated block header. Unknown or
 * missing versions return NULL. Schedule objects are immutable and static.
 * The unversioned entry points keep their original 0.14.4 semantics. */
typedef struct BfSchedule BfSchedule;
const BfSchedule *bf_schedule(const char *version);
BfFeeStatus bf_fee_os_at(const BfSchedule *, const BfUsage *, int blob, BfVmUsage *);
BfFeeStatus bf_fee_minimum_at(const BfSchedule *, const BfFeeSpec *, const BfUsage *, BfGas *);
BfFeeStatus bf_fee_pre_at(const BfSchedule *, const BfFeeSpec *, const BfUsage *,
                          const Felt *balance_low, const Felt *balance_high);
BfFeeStatus bf_fee_gas_at(const BfSchedule *, const BfFeeSpec *, const BfUsage *, BfBill *);
BfFeeStatus bf_fee_compute_at(const BfSchedule *, const BfFeeSpec *, const BfUsage *, BfBill *);
BfFeeStatus bf_fee_post_at(const BfSchedule *, const BfFeeSpec *, const BfBill *,
                           const Felt *balance_low, const Felt *balance_high,
                           Felt *recommended);
BfFeeStatus bf_fee_syscall_at(const BfSchedule *, BfVmUsage *, BfSyscall,
                              unsigned long calldata, unsigned long *debit);
#endif
