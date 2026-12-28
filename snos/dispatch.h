#ifndef SNOS_DISPATCH_H
#define SNOS_DISPATCH_H
#ifdef __cplusplus
extern "C" {
#endif

#include "index.h"

/* References are resolved using the registers immediately before the
 * instruction. INDIRECT follows one stack pointer then adds the field
 * offset. A small nonnegative integer is allowed only as an input. */
typedef enum {
    SNOS_NO_REF, SNOS_AP, SNOS_FP, SNOS_AP_INDIRECT, SNOS_FP_INDIRECT,
    SNOS_INTEGER
} SnosBase;
typedef struct { SnosBase base; int offset, field; } SnosRef;

/* The comments give the exact operand order. The loader must lower
 * references (including Cairo 0 AP tracking) before constructing sites.
 * An AP result is implicit for AddSegment, DictNew and DefaultDictNew.
 * For [ap] results below pass {SNOS_AP,0,0} as the output reference. */
typedef enum {
    SNOS_ADD_SEGMENT = 1,
    SNOS_ENTER_SCOPE,
    SNOS_EXIT_SCOPE,
    SNOS_ENTER_LOOP,                 /* n */
    SNOS_CONTINUE_LOOP,              /* -> continue_copying / continue_loop */
    SNOS_DEFAULT_DICT_NEW,           /* default_value */
    SNOS_DICT_READ,                  /* ptr, key -> value */
    SNOS_DICT_WRITE,                 /* ptr, key, new_value */
    SNOS_DICT_UPDATE,                /* ptr, key, prev_value, new_value */
    SNOS_DICT_COPY,                  /* dict_accesses_end, enters new scope */
    SNOS_DICT_NEW,                   /* consumes the scope's initial_dict */
    SNOS_DICT_UPDATE_PTR,            /* squashed_start, squashed_end */
    SNOS_SQUASH,                     /* ptr, ptr_diff, n -> big_keys, first_key */
    SNOS_SQUASH_FIRST,               /* -> *range_check_ptr */
    SNOS_SQUASH_SKIP,                /* -> should_skip_loop */
    SNOS_SQUASH_DELTA,               /* -> index_delta_minus1 */
    SNOS_SQUASH_CONTINUE,            /* -> should_continue */
    SNOS_SQUASH_USED,                /* n_used_accesses */
    SNOS_SQUASH_ASSERT_EMPTY,        /* no more indices of this key */
    SNOS_SQUASH_NEXT,                /* -> next_key */
    SNOS_SQUASH_DONE,                /* no more keys */
    SNOS_N_BLOCKS,                   /* -> n_blocks */
    SNOS_BLOCK_INFO,                 /* -> block_info */
    SNOS_CHAIN,                      /* -> chain_id, fee_token_address */
    SNOS_OUTPUT_MODE,                /* -> use_kzg_da, full_output */
    SNOS_OLD_HASH,                   /* old_block_number -> old_block_hash */
    SNOS_CHECK_BLOCK_HASH,           /* block_hash */
    SNOS_N_TXS,                      /* -> n_txs */
    SNOS_LOAD_NEXT_TX,               /* -> tx_type */
    SNOS_START_TX,
    SNOS_END_TX,
    SNOS_TX_VERSION,                 /* -> tx_version */
    SNOS_CONTRACT,                   /* -> contract_address */
    SNOS_NONCE,                      /* -> nonce */
    SNOS_TX_CALLDATA,                /* -> calldata, calldata_size */
    SNOS_SIGNATURE,                  /* -> signature_start, signature_len */
    SNOS_ACCOUNT_DEPLOYMENT,         /* -> account_deployment_data, size */
    SNOS_PROOF_FACTS,                /* -> proof_facts, size */
    SNOS_CHECK_TX_HASH,              /* transaction_hash */
    SNOS_IS_REVERTED,                /* -> is_reverted */
    SNOS_FEE,                        /* -> low_actual_fee */
    SNOS_KEY_SMALL,                  /* key -> key_lt_min_alias_alloc_value */
    SNOS_CHECK_KEY,                  /* key */
    SNOS_ADDRESS_SMALL,              /* contract_address -> le_max_for_compression */
    SNOS_ALIAS_COUNTER,              /* -> next_available_alias */
    SNOS_INITIALIZE_STATE_CHANGES,   /* seeds initial_dict for DictNew */
    SNOS_INITIALIZE_CLASS_HASHES,    /* seeds initial_dict for DictNew */
    SNOS_STATE_ENTRY,                /* contract_state_changes, address -> state_entry */
    SNOS_CHECK_CALL,                 /* index, caller, contract, class hash, selector */
    SNOS_CALL_INPUT,                 /* checked index -> calldata, size */
    SNOS_CALL_RESULT,                /* checked index -> retdata, size */
    SNOS_CALL_INFO,                  /* checked index -> phase, kind, delegate, failed */
    SNOS_NEXT_ACCESS,                /* checked index, kind, contract, key -> value */
    SNOS_ACCESS_FLAGS,               /* -> undone, apply (most recent access) */
    SNOS_LOAD_COMMON_TX_FIELDS,      /* -> tip, paymaster_data, length, nonce_da, fee_da, bounds */
    SNOS_PREPARE_CONSTRUCTOR,        /* -> salt, class_hash, calldata, size */
    SNOS_DECLARE_TX_FIELDS,          /* -> sender, deployment_data, size, class_hash_ptr, compiled_hash */
    SNOS_INITIAL_GE_REQUIRED_GAS,    /* initial_gas, required_gas -> result */
    SNOS_GAS_LT_INITIAL_BUDGET,      /* remaining_gas -> result */
    SNOS_BLOCK_HASH_IN_BUFFER,       /* request_block_number, current_block_number -> result */
    SNOS_DUMMY_OUTPUTS,              /* -> outputs for a reverted call */
    SNOS_WRITE_OLD_BLOCK,            /* old_block_number, old_block_hash */
    SNOS_CACHE_STORAGE_READ,         /* contract, key, response_value */
    SNOS_WRITE_STORAGE,              /* changes_ptr, contract, key, value -> prev_value, state_entry */
    SNOS_PREPARE_REVERT,             /* changes_ptr, contract -> state_entry */
    SNOS_READ_REVERT,                /* key -> prev_value */
    SNOS_WRITE_REVERT,               /* key, value */
    SNOS_READ_ALIAS,                 /* key -> prev_value */
    SNOS_WRITE_ALIAS,                /* key, next_available_alias */
    SNOS_INITIALIZE_ALIAS_COUNTER,
    SNOS_UPDATE_ALIAS_COUNTER,       /* next_available_alias */
    SNOS_SET_SYSCALL_PTR,            /* checked call index, syscall_ptr */
    SNOS_STORAGE_SYSCALL,            /* syscall_ptr (Cairo 1 request header) */
    SNOS_CHECK_SYSCALL_END,          /* syscall_ptr_end */
    SNOS_REMAINING_GAS_GT_MAX,       /* remaining_gas, max_gas -> result */
    SNOS_FILL_RC96,                  /* range_check96_ptr */
    SNOS_STATE_ROOTS,                /* -> initial_root, final_root */
    SNOS_CLASS_ROOTS,                /* -> initial_root, final_root */
    SNOS_STORAGE_ROOTS,              /* contract -> initial_root, final_root */
    SNOS_READ_OPTIMIZED,             /* -> should_use_read_optimized */
    SNOS_BUILD_DESCENT_MAP,          /* update_ptr, n_updates, height, prev_root, new_root */
    SNOS_ENTER_NODE,                 /* enter previous, then new traversal */
    SNOS_BINARY_OR_LEAF,             /* height, node -> [ap] */
    SNOS_LOAD_EDGE,                  /* node, hash_ptr -> edge */
    SNOS_LOAD_BOTTOM,                /* edge.bottom, hash_ptr */
    SNOS_PREPARE_BINARY,             /* node, current_hash -> [ap] */
    SNOS_DECODE_NODE,                /* -> [ap] (case != both) */
    SNOS_SET_BIT,                    /* edge.path, new_length -> bit */
    SNOS_CASE_RIGHT_XOR,             /* bit -> [ap] */
    SNOS_CASE_NOT_LEFT,              /* -> [ap] */
    SNOS_ASSERT_RIGHT,
    SNOS_ENTER_LEFT,
    SNOS_ENTER_RIGHT,
    SNOS_ENTER_NEW_NODE,             /* -> child_bit */
    SNOS_ENTER_BIT_0,                /* bit, left if 0 */
    SNOS_ENTER_BIT_1,                /* bit, left if 1 */
    SNOS_DESCEND,                    /* height, path -> [ap] */
    SNOS_SPLIT_DESCEND,              /* -> length, word */
    SNOS_ENTER_DESCEND,              /* length, word */
    SNOS_SYSTEM_CALL,                /* syscall_ptr, strict Cairo 1 packet accounting */
    SNOS_LOAD_CALL_CODE,             /* checked index, compiled hash -> call abs target */
    SNOS_FINISH_CALL_CODE,           /* first site at call PC + 1 */
    SNOS_OP_END
} SnosOp;
enum { SNOS_MAX_REFS = 6 };
typedef struct { size_t pc; SnosOp kind; SnosRef refs[SNOS_MAX_REFS]; } SnosSite;

typedef struct {
    /* Program and segment capacities must outlive the dispatcher and run.
     * The trusted site list is copied once. Equal PCs keep source order. */
    SnosPlan plan;
    const SnosSite *sites;
    size_t count;
    size_t scope_limit;  /* including root */
    size_t key_limit;    /* dictionary entries, copies and distinct slots written */
    size_t read_limit;   /* hydrated OS read rows for state or aliases */
    size_t squash_limit; /* rows in a single squash or Patricia update */
    size_t hint_limit;   /* total dynamic dispatches, including loops */
} SnosMap;

typedef struct SnosDispatch SnosDispatch;
typedef struct {
    size_t executed, segments, keys, depth, transactions;
    size_t site; /* last attempted site or SIZE_MAX */
} SnosProgress;

/* One dispatcher per concurrent invocation. Bind as the provider in
 * snos_block. On a failure the next prepare discards all transient state.
 * The provider supports a subset. Never omit an unknown site or pass an
 * untrusted map. The caller must pin the program and the complete map. */
CvmError snos_dispatch_new(const SnosMap *map, SnosDispatch **out);
/* For maps using commitment hints. Bind the exact snos_chain_pending()
 * view before each snos_chain_run(). One prepare consumes this binding
 * even on failure. Leave the staged job and its snapshots alive and
 * unchanged for the entire run. A failed bind cancels any previous one. */
CvmError snos_dispatch_bind_pending(SnosDispatch *d, const SnosPending *pending);
/* For maps executing Cairo 1 contracts. Also binds pending state.
 * registry must own the pending class opening and outlive the run.
 * The caller must pin the full CASM, including the uncommitted hints. */
CvmError snos_dispatch_bind_contracts(SnosDispatch *d, const SnosPending *pending,
                                       const SnosRegistry *registry);
/* Bind authenticated state and any loaded classes from a staged range
 * reader before each snos_index_run_os. No new range reads during OS
 * execution. Keep reader and pending job alive through the run. */
CvmError snos_dispatch_bind_index(SnosDispatch *d, const SnosIndex *reader);
SnosProvider snos_dispatch_provider(SnosDispatch *d);
SnosProgress snos_dispatch_progress(const SnosDispatch *d);
void snos_dispatch_free(SnosDispatch *d);

#ifdef __cplusplus
}
#endif
#endif
