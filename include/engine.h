#ifndef CVM_ENGINE_H
#define CVM_ENGINE_H
/* Embedding interface 3. One call of cvm_worker_call runs a Starknet entry
 * point and every contract it calls. The library decodes syscalls, charges
 * gas, keeps the call stack and undoes failed calls. The host answers typed
 * questions about its state. docs/host.md has the rules, tables and examples.
 *
 * LP64, 32-bit int and enums, native byte order. Felt limbs run least to most
 * significant and every felt is canonical. Counts are elements, never bytes.
 * Set every struct to zero before filling it. What you then forget is refused
 * or named, or its comment says what zero means: docs/host.md has the table. */
#include "builtin.h"
#include "hints.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What is stable. The interface is this header, with felt.h, cvm_pedersen of
 * curve.h, and the numbers and hint functions of builtin.h and hints.h. All that
 * keeps its name, meaning and number. The rest may change at any time, also what
 * cvm.h says about the memory of a CvmWitness. Compile the caller again for each
 * version of the library.
 *
 * The high half of the version is the major number, the low half the minor one.
 * A new minor version may add three things. A caller that sets its structs to
 * zero and has a default for reasons and access kinds need not change for them:
 * - a function, or a field at the end of a struct. Zero in the field is what
 *   the library did before;
 * - a value at the end of an enum: a syscall, builtin, reason or access kind. A
 *   new reason belongs to one of the statuses below, a new kind of access is
 *   never marked apply, and a syscall that your price table is too short for
 *   has no price;
 * - an answer where it said CVM_UNSUPPORTED before.
 * Everything else, a new status above all, raises the major number. */
#define CVM_ABI_VERSION 0x30000UL
#define CVM_ENTRY_BUILTINS 12

typedef struct CvmEngine CvmEngine;
typedef struct CvmClass CvmClass;
typedef struct CvmWorker CvmWorker;

/* ---- Engine and classes ------------------------------------------------ */

#define CVM_ENGINE_TABLES 1UL   /* precompute curve tables, slower to create */

enum { CVM_EXTERNAL = 1, CVM_CONSTRUCTOR = 2, CVM_L1_HANDLER = 3 };

typedef struct {
    Felt selector;
    CvmWord kind;               /* CVM_EXTERNAL and so on */
    CvmWord pc, count;          /* offset in the code, builtins used */
    CvmBuiltin builtins[CVM_ENTRY_BUILTINS];
} CvmEntry;

/* The version of the linked library. */
CvmWord cvm_abi_version(void);
/* Pass CVM_ABI_VERSION: it tells the library which header you compiled with.
 * Any other version than its own gives CVM_EXTENSION: compile again. */
CvmError cvm_engine_create(CvmWord version, CvmWord flags, CvmEngine **out);
void cvm_engine_destroy(CvmEngine *engine);
/* Hash two public inputs, using the engine's shared CVM_ENGINE_TABLES
 * when present. The output may alias either input. Null pointers or
 * noncanonical inputs return 0 without writing. Variable time. */
int cvm_engine_pedersen(const CvmEngine *engine, Felt *out, const Felt in[2]);
/* Hash count independent contiguous pairs to count outputs. Arrays must
 * be disjoint or out == pairs. Requires a live engine. A zero count succeeds.
 * Any noncanonical word rejects the entire batch before writing. */
int cvm_engine_pedersen_many(const CvmEngine *engine, Felt *out,
                             const Felt *pairs, size_t count);
/* Public permutations used by transaction hashes and selectors. Inputs are
 * three canonical field elements for Poseidon, or 25 complete 64-bit lanes
 * in x+5*y order for Keccak-f[1600]. Pass valid arrays. Poseidon accepts
 * in-place calls and returns zero without writing on a noncanonical input.
 * Both are variable time and intended for public data. */
int cvm_poseidon(Felt out[3], const Felt in[3]);

/* Independent contiguous rows of three words each, in place. Zero rows
   succeed, including a null pointer. For a positive count, supply writable
   storage for all rows. Fail atomically on null, size overflow or any
   noncanonical word. Variable time, for public VM inputs. */
#define CVM_POSEIDON_MANY 1
int cvm_poseidon_many(Felt *states, size_t count);

/* Number of rows processed by a single call to the native kernel,
   or one if this build or CPU requires scalar permutations. */
size_t cvm_poseidon_width(void);

void cvm_keccak_f(unsigned long lanes[25]);
/* What cvm_class_compile did not accept. The texts are constants. */
typedef struct {
    const char *what;           /* "code", "entry" or "hint", else NULL */
    size_t index;               /* of the word, entry or hint */
    CvmWord pc;                 /* its place in the code */
    const char *name;           /* of a hint as in the CASM file, or NULL */
    const char *reason;
} CvmClassError;

/* Copy and compile unmodified CASM words, hints in order of pc and distinct
 * (kind, selector) entries. An error means that this library cannot run the
 * class, and wrong says why. wrong may be NULL. A class with a hint that the
 * library does not run fails here and never in a transaction. This does not
 * check the class hash. hints.h has the table to translate hints with. */
CvmError cvm_class_compile(const CvmEngine *engine, const Felt *code, size_t words,
                           const CvmHint *hints, size_t hint_count,
                           const CvmEntry *entries, size_t count,
                           CvmClass **out, CvmClassError *wrong);
/* Cairo 0 hints are resolved at load time. refs are DEREF or DOUBLE
 * expressions, including destinations. Supply them in the order below,
 * with AP tracking already applied. The loader must recognize the exact
 * hint and any constants it depends on. Never execute hint source.
 * An unrecognized operation rejects the entire class. */
typedef enum {
    CVM_LEGACY_ALLOC,            /* memory[ap] = segments.add() */
    CVM_LEGACY_SYSCALL,          /* syscall_ptr */
    CVM_LEGACY_NOT_ZERO,         /* value */
    CVM_LEGACY_NOT_EQUAL,        /* a, b */
    CVM_LEGACY_NN,               /* a, require u128 */
    CVM_LEGACY_IS_NN,            /* a, write !u128(a) at ap */
    CVM_LEGACY_IS_NN_OUT,        /* a, write !u128(-a-1) at ap */
    CVM_LEGACY_IS_250,           /* addr, is_250 */
    CVM_LEGACY_IS_SMALL,         /* addr, is_small (< 2^251-256) */
    CVM_LEGACY_SPLIT,            /* value (< 2^250), high, low */
    CVM_LEGACY_DIVREM,           /* value, div, q, r */
    CVM_LEGACY_SQRT,             /* value (< 2^250), root */
    CVM_LEGACY_ARCS,             /* range_check_ptr, a, b */
    CVM_LEGACY_ARC_FIRST, CVM_LEGACY_ARC_SECOND, CVM_LEGACY_ARC_LAST,
    CVM_LEGACY_CARRY,            /* a, b, carry_low, carry_high (Uint256) */
    CVM_LEGACY_ECDSA,            /* ecdsa_ptr, signature_r, signature_s */
    CVM_LEGACY_ENTER, CVM_LEGACY_EXIT,
    CVM_LEGACY_MEMCPY,           /* len or n, enter scope */
    CVM_LEGACY_CONTINUE,         /* continue_copying or continue_loop */
    CVM_LEGACY_POINT,            /* p, m, q, s (input points, scalar, output) */
    CVM_LEGACY_ASSERT_LE,        /* a, b */
    CVM_LEGACY_ASSERT_LE_08,     /* a, b, small_inputs */
    CVM_LEGACY_ASSERT_LT,        /* a, b */
    CVM_LEGACY_IS_LE,            /* a, b, write a > b at ap */
    CVM_LEGACY_POSITIVE,         /* value, is_positive */
    CVM_LEGACY_IS_ZERO,          /* value, assert zero */
    CVM_LEGACY_SPLIT_INT,        /* value, base, bound, output */
    CVM_LEGACY_SPLIT_64,         /* a, high, low */
    CVM_LEGACY_SPLIT_128,        /* a, high, low */
    CVM_LEGACY_SPLIT_FELT,       /* value, high, low */
    CVM_LEGACY_BITS,             /* x, bit_length */
    CVM_LEGACY_GE_10,            /* n, write n >= 10 at ap */
    CVM_LEGACY_GE_2,             /* n, write n >= 2 at ap */
    CVM_LEGACY_PARITY,           /* scalar, write low bit at ap */
    CVM_LEGACY_POW_BIT,          /* prev_locs, locs */
    CVM_LEGACY_CARRY_LOW,        /* a, b, carry_low */
    CVM_LEGACY_CARRY_128,        /* a, b, carry */
    CVM_LEGACY_SUB_256,          /* a, b, res */
    CVM_LEGACY_SQRT_256,         /* n, root */
    CVM_LEGACY_SQRT_256_FELT,    /* n, root */
    CVM_LEGACY_NN_256,           /* a, write a.high < 2^127 at ap */
    CVM_LEGACY_NN_384,           /* a, write a.d2 < 2^127 at ap */
    CVM_LEGACY_DIV_256,          /* a, div, quotient, remainder */
    CVM_LEGACY_DIV_256_EXPANDED, /* a, div, quotient, remainder */
    CVM_LEGACY_DIV_384,          /* a, div, quotient, remainder */
    CVM_LEGACY_DIV_768,          /* a, div, quotient, remainder */
    CVM_LEGACY_BLAKE_LE,         /* data, low, high */
    CVM_LEGACY_BLAKE_BE,         /* data, low, high */
    CVM_LEGACY_BLAKE_SMALL,      /* end, packed_values, result at ap */
    CVM_LEGACY_KECCAK_WRITE,     /* inputs, low, high */
    CVM_LEGACY_SHA_WORD,         /* n_bytes, full_word */
    CVM_LEGACY_KECCAK_WORD,      /* n_bytes, full_word */
    CVM_LEGACY_KECCAK_PARTIAL,   /* n_bytes, result at ap */
    CVM_LEGACY_KECCAK_BYTES,     /* n_bytes, n_words_to_copy, n_bytes_left */
    CVM_LEGACY_KECCAK_OUTPUT,    /* output1, output1_high, output1_mid, output1_low */
    CVM_LEGACY_KECCAK_INPUT_3,   /* inputs, high3, low3 */
    CVM_LEGACY_KECCAK_INPUT_6,   /* inputs, high6, low6 */
    CVM_LEGACY_KECCAK_INPUT_9,   /* inputs, high9, low9 */
    CVM_LEGACY_KECCAK_INPUT_12,  /* inputs, high12, low12 */
    CVM_LEGACY_KECCAK_INPUT_15,  /* inputs, high15, low15 */
    CVM_LEGACY_SIGNED_DIVREM     /* value, div, bound, first of r and biased_q */
} CvmLegacyKind;

typedef struct {
    size_t pc;
    CvmLegacyKind kind;
    CvmExpr refs[4];
} CvmLegacyHint;

/* The code from start up to end has an error message of its own: an attribute
 * of the class with the name error_message. Starknet puts its words into the text
 * of a revert. The library does not keep them, but CvmCall.message then tells that
 * they belong into the text. */
typedef struct { size_t start, end; } CvmLegacyMessage;

/* Unmodified program words. Each entry must carry the same ordered list
 * of Cairo 0 builtins. Only CVM_BY_STEPS is valid for a legacy image.
 * A zero-selector first entry of a kind is its fallback. Give all error
 * messages of the class. If you leave one out, the library cannot notice, and
 * the text of a revert can be wrong. */
CvmError cvm_legacy_compile(const CvmEngine *engine, const Felt *code, size_t words,
                            const CvmLegacyHint *hints, size_t hint_count,
                            const CvmEntry *entries, size_t count,
                            const CvmLegacyMessage *messages, size_t message_count,
                            CvmClass **out, CvmClassError *wrong);
/* 1 for a class of cvm_legacy_compile, 0 for any other and for NULL. */
int cvm_class_legacy(const CvmClass *image);

void cvm_class_destroy(CvmClass *image);
/* An engine and its classes never change, so threads may share them. Destroy
 * workers and classes before their engine. Every destroy accepts NULL. Every
 * create or compile sets *out to NULL when it fails. */

/* ---- Prices and protocol limits, chosen by the caller ------------------ */

typedef enum {
    CVM_SYS_CALL_CONTRACT, CVM_SYS_DEPLOY, CVM_SYS_EMIT_EVENT,
    CVM_SYS_GET_BLOCK_HASH, CVM_SYS_GET_CLASS_HASH_AT,
    CVM_SYS_GET_EXECUTION_INFO, CVM_SYS_KECCAK, CVM_SYS_LIBRARY_CALL,
    CVM_SYS_META_TX_V0, CVM_SYS_REPLACE_CLASS,
    CVM_SYS_SECP256K1_ADD, CVM_SYS_SECP256K1_GET_POINT_FROM_X,
    CVM_SYS_SECP256K1_GET_XY, CVM_SYS_SECP256K1_MUL, CVM_SYS_SECP256K1_NEW,
    CVM_SYS_SECP256R1_ADD, CVM_SYS_SECP256R1_GET_POINT_FROM_X,
    CVM_SYS_SECP256R1_GET_XY, CVM_SYS_SECP256R1_MUL, CVM_SYS_SECP256R1_NEW,
    CVM_SYS_SEND_MESSAGE_TO_L1, CVM_SYS_SHA256_PROCESS_BLOCK,
    CVM_SYS_SHA512_PROCESS_BLOCK, CVM_SYS_STORAGE_READ, CVM_SYS_STORAGE_WRITE,
    CVM_SYS_COUNT               /* grows with minor versions: for loops only */
} CvmSys;

/* Additional usage counters only in CvmResources for Cairo 0. Shared
 * selectors keep their CvmSys index. Never index CvmRules with these. They
 * start at CVM_SYS_COUNT and move with it: use the names, store no numbers. */
enum {
    CVM_SYS_DELEGATE_CALL = CVM_SYS_COUNT, CVM_SYS_DELEGATE_L1_HANDLER,
    CVM_SYS_GET_BLOCK_NUMBER, CVM_SYS_GET_BLOCK_TIMESTAMP, CVM_SYS_GET_CALLER_ADDRESS,
    CVM_SYS_GET_CONTRACT_ADDRESS, CVM_SYS_GET_SEQUENCER_ADDRESS,
    CVM_SYS_GET_TX_INFO, CVM_SYS_GET_TX_SIGNATURE, CVM_SYS_LIBRARY_CALL_L1_HANDLER,
    CVM_SYS_WITH_LEGACY
};

/* Two prices that are no number. A plain zero is refused, because it looks like
 * a price that was forgotten. */
#define CVM_NO_PRICE (~0UL)     /* this protocol version has no such syscall or
                                 *   builtin: CVM_UNSUPPORTED if one is wanted */
#define CVM_FREE (~0UL-1)       /* a builtin or an item that costs nothing */

/* Full gas price of a syscall: base + item * items. Four syscalls have items:
 * the arguments of Deploy and MetaTxV0, the payload of SendMessageToL1 and the
 * rounds of Keccak. item is zero for all others, and only for them. */
typedef struct { CvmWord base, item; } CvmPrice;

/* The prices that compiled code reads itself, in the order that it expects. */
typedef struct {
    CvmWord pedersen, bitwise, ec_op, poseidon, add_mod, mul_mod, blake;
} CvmBuiltinPrices;

enum { CVM_ALLOWED = 1, CVM_FORBIDDEN = 2 };

/* One constant table per protocol version. examples/starknet_0_14_4.h is one.
 * No field may be zero, so a forgotten one is always refused. A price is at most
 * 2^32-1. */
typedef struct {
    const CvmPrice *syscalls;   /* indexed by CvmSys */
    size_t syscall_count;       /* rows in your table: CVM_SYS_COUNT */
    CvmWord syscall_prepaid;    /* part of base already paid by compiled code */
    CvmWord entry;              /* charged when an entry point starts */
    CvmWord steps_call_gas;     /* gas counter a steps-metered call starts with */
    CvmBuiltinPrices builtins;
    CvmWord max_depth;          /* the outermost call has depth 1, up to 256 */
    CvmWord max_event_keys, max_event_data, max_events;
    CvmWord block_hash_lag;     /* newest readable block is current - lag */
    CvmWord validate_block_unit;    /* while validating, contracts see the */
    CvmWord validate_time_unit;     /*   block rounded down to these, 1: as is */
    /* CVM_ALLOWED or CVM_FORBIDDEN: */
    CvmWord call_execute;       /* CallContract of __execute__ */
    CvmWord validate_deploy;    /* Deploy while validating */
    CvmWord any_l1_address;     /* a message to a felt that is no L1 address */
} CvmRules;

/* ---- Block and transaction, as contracts see them ---------------------- */

/* Zero is a possible value of each field: check that you have set them all.
 * Only a contract that asks for a block hash cannot be run with number zero. */
typedef struct { CvmWord number, timestamp; Felt sequencer; } CvmBlockInfo;
typedef struct { Felt resource, max_amount, max_price; } CvmBound;

/* bounds divides old from new. A version 3 transaction has them, and max_fee
 * is zero. An older one has bounds NULL and nothing after nonce: a contract
 * sees zeros there. The exception is the default Starknet view, version 0
 * with zero account, hash, nonce, max_fee and tip, no lists except three
 * resource bounds, and both availability modes L2. Unknown versions and a
 * chain_id of zero are refused. Zero is a possible value of account, hash, nonce, max_fee,
 * tip and the modes, so nobody can tell that you forgot one of those. */
typedef struct {
    Felt version;               /* 0 to 3, plus 2^128 for a simulation */
    Felt account, max_fee;
    const Felt *signature;
    size_t signature_count;
    Felt hash, chain_id, nonce;
    const CvmBound *bounds;     /* at least L1 and L2 gas, in Starknet's order */
    size_t bound_count;
    Felt tip;
    const Felt *paymaster;
    size_t paymaster_count;
    Felt nonce_da_mode, fee_da_mode;
    const Felt *deployment;     /* account_deployment_data */
    size_t deployment_count;
    const Felt *proof_facts;
    size_t proof_fact_count;
} CvmTxInfo;

/* ---- Callbacks --------------------------------------------------------- */

/* What a callback returns. Any other value counts as CVM_HOST_FAIL. */
enum {
    CVM_HOST_OK,                /* the answer is written. If not: HOST_FAIL */
    CVM_HOST_NONE,              /* no such class, or no such curve point */
    CVM_HOST_CANNOT,            /* stop: run this call on your other VM */
    CVM_HOST_FAIL               /* stop: I could not read my own state */
};

enum { CVM_BY_GAS = 1, CVM_BY_STEPS = 2 };

/* What Starknet shows a few old account classes instead, if the transaction
 * has version 3. Every other class sees it as it is. The constants of a protocol
 * version list the classes, and the highest tip with which version 1 is shown. */
#define CVM_SHOW_VERSION_1 1UL  /* version 1. The rest stays, also the bounds */
#define CVM_SHOW_TWO_BOUNDS 2UL /* the first two bounds, without L1 data gas */

/* How to run a class. */
typedef struct {
    const CvmClass *image;      /* of the same engine */
    CvmWord metering;           /* CVM_BY_GAS or CVM_BY_STEPS */
    CvmWord shown;              /* CVM_SHOW_ flags. 0: like most classes */
} CvmCode;

typedef struct {
    Felt deployer;              /* zero for deploy_from_zero */
    Felt class_hash, salt;
    const Felt *args;
    size_t count;
} CvmDeploy;

typedef struct {
    Felt contract, selector;
    const Felt *args;
    size_t count;
    const Felt *signature;
    size_t signature_count;
} CvmMetaTx;

typedef struct { CvmWord limb[4]; } CvmU256;    /* least significant first */
typedef struct { CvmU256 x, y; } CvmSecpPoint;  /* (0,0) is infinity */

enum { CVM_SECP256K1, CVM_SECP256R1 };
enum { CVM_SECP_NEW, CVM_SECP_FROM_X, CVM_SECP_ADD, CVM_SECP_MUL };

/* Coordinates are below the field prime. a and b of ADD and a of MUL are
 * points that you returned earlier in this call, or infinity. */
typedef struct {
    int curve, op;
    CvmSecpPoint a, b;          /* NEW: a, FROM_X: a.x, ADD: a+b, MUL: a */
    CvmU256 scalar;             /* MUL: any value, reduce it by the order */
    int odd;                    /* FROM_X: 1 for the odd y, 0 for the even y */
} CvmSecp;

/* The machine of one finished call, for tests and debuggers. */
typedef struct {
    size_t call;                /* index for cvm_call_at */
    const Cvm *memory;
    const CvmRegs *trace;       /* registers before each step, or NULL */
    size_t rows, segments, steps;
    CvmRegs final_regs;
    CvmError error;
    int panicked;
} CvmWitness;

/* The library asks only what it cannot know, and only about the state before
 * this cvm_worker_call. It remembers each answer, writes and undoes changes
 * itself, and asks at most once per slot, contract, class and block number.
 *
 * Arguments are lent until the callback returns. A callback must return: no
 * longjmp, C++ exception or Rust panic may cross it. It must not use the
 * worker that called it. A contract that needs a callback you left NULL ends
 * with CVM_UNSUPPORTED (witness may always be NULL). */
typedef struct {
    void *context;              /* passed to every callback, never read */
    /* Value of a storage slot. Write zero if it was never written. */
    int (*storage)(void *context, const Felt *contract, const Felt *key,
                   Felt *value);
    /* Class of a contract. Write zero if nothing is deployed there. */
    int (*class_hash)(void *context, const Felt *contract, Felt *class_hash);
    /* Compiled class, or NONE if it was never declared. The image must stay
     * valid until cvm_worker_call returns. */
    int (*class_code)(void *context, const Felt *class_hash, CvmCode *code);
    /* Hash of an old block. The lag was checked. */
    int (*block_hash)(void *context, CvmWord number, Felt *hash);
    /* Address of a new contract: cvm_deploy_address, or your own rule. */
    int (*deploy_address)(void *context, const CvmDeploy *deploy, Felt *contract);
    /* The version 0 transaction that MetaTxV0 pretends to be. Write its hash.
     * The rest of *info is already filled in. */
    int (*meta_tx)(void *context, const CvmMetaTx *meta, CvmTxInfo *info);
    /* Curve arithmetic. NONE if NEW or FROM_X names no point. */
    int (*secp)(void *context, const CvmSecp *secp, CvmSecpPoint *out);
    /* Called after each call that ran, before its memory is reused. */
    int (*witness)(void *context, const CvmWitness *witness);
} CvmCallbacks;

/* Starknet's contract address formula, usable as the callback above. */
int cvm_deploy_address(void *context, const CvmDeploy *deploy, Felt *contract);

/* ---- Request ----------------------------------------------------------- */

enum { CVM_EXECUTE = 1, CVM_VALIDATE = 2 };

/* Bits of request.flags. */
#define CVM_COUNT_HOLES 1UL     /* memory holes of gas-metered calls too */
/* Before Starknet 0.13.4 a nested Cairo panic terminates the outer
 * execution. The calling contract cannot catch the failure. */
#define CVM_ABORT_INNER_FAILURE 2UL

/* Borrowed until cvm_worker_call returns. A leaf call needs rules, code.image,
 * code.metering, mode, kind, selector, contract, args, count and gas. */
typedef struct {
    const CvmRules *rules;
    const CvmCallbacks *host;   /* NULL if no question will come up */
    CvmCode code;               /* class to run */
    Felt class_hash;            /* its hash, for the receipt only */
    CvmWord mode;               /* CVM_EXECUTE, or CVM_VALIDATE for an account */
    CvmWord kind;               /* CVM_EXTERNAL and so on */
    Felt selector;              /* zero: no verdict. A constructor needs none */
    Felt caller;                /* zero is a caller like others */
    Felt contract;              /* its address, never zero */
    const Felt *args;
    size_t count;
    CvmWord gas;                /* before the entry charge. Zero: no verdict */
    CvmWord steps;              /* for all steps-metered calls together. Zero:
                                 *   no verdict if one of them runs */
    const CvmBlockInfo *block;  /* the real one, also to validate */
    const CvmTxInfo *tx;        /* NULL in both: a contract that asks for it
                                 *   ends with CVM_UNSUPPORTED */
    CvmWord flags;
    unsigned char seed[32];     /* for random points, and it keeps contracts from
                                 *   choosing slow keys: nobody may predict it */
} CvmRequest;

/* ---- Receipt ----------------------------------------------------------- */

typedef enum {
    CVM_RETURNED,               /* success: apply the changes */
    CVM_PANICKED,               /* the contract failed: result says why */
    CVM_ENDED,                  /* a protocol rule ended the transaction */
    CVM_UNSUPPORTED,            /* no verdict: run it on your other VM */
    CVM_HOST_FAILED,            /* no verdict: a callback failed */
    CVM_BAD_REQUEST             /* nothing ran: fix the calling code */
} CvmStatus;

typedef enum {
    CVM_WHY_NOTHING,
    /* CVM_ENDED */
    CVM_WHY_VM,                 /* a Cairo instruction failed, see error */
    CVM_WHY_STEPS,              /* request.steps is used up */
    CVM_WHY_DEPTH,              /* rules.max_depth */
    CVM_WHY_ARGUMENT,           /* malformed syscall request */
    CVM_WHY_EVENT,              /* event too large, or too many */
    CVM_WHY_NO_CONTRACT,        /* call to an address without a contract */
    CVM_WHY_NO_CLASS,           /* undeclared class */
    CVM_WHY_ADDRESS_TAKEN,      /* Deploy to an address in use */
    CVM_WHY_CONSTRUCTOR,        /* a constructor failed, or is missing */
    CVM_WHY_VALIDATE,           /* syscall forbidden while validating */
    /* CVM_UNSUPPORTED */
    CVM_WHY_LIMIT,              /* a limit in CvmLimits: failure.field names it,
                                 *   or is NULL if memory ran out */
    CVM_WHY_NO_CALLBACK,        /* the callback is NULL */
    CVM_WHY_HOST_CANNOT,        /* a callback said CVM_HOST_CANNOT */
    CVM_WHY_SYSCALL,            /* unknown selector, or CVM_NO_PRICE for it */
    CVM_WHY_HINT,               /* a hint the library cannot serve */
    CVM_WHY_SEED,               /* random point needed, but seed is zero */
    CVM_WHY_RETURN,             /* the program ended in an unknown shape, asked
                                 *   with more gas than it got, or wrote behind
                                 *   the prices or its execution info */
    CVM_WHY_PRICE,              /* the program read a price that is not there */
    CVM_WHY_NO_BLOCK,           /* a contract asked and request.block is NULL, or
                                 *   its number is zero and it asked for a hash */
    CVM_WHY_NO_TX,              /* the same for request.tx */
    CVM_WHY_NO_GAS,             /* request.gas is zero */
    CVM_WHY_NO_STEPS,           /* request.steps is zero, but it was needed */
    CVM_WHY_NO_SELECTOR,        /* request.selector is zero */
    /* CVM_HOST_FAILED */
    CVM_WHY_HOST_FAIL,          /* a callback failed, gave a bad answer or none */
    /* CVM_BAD_REQUEST */
    CVM_WHY_REQUEST,            /* missing, malformed or unknown field */
    CVM_WHY_RULES,              /* rules missing or out of range */
    CVM_WHY_BUSY                /* a callback used its own worker */
} CvmReason;

/* One sentence for a person: what happened and what to do. */
const char *cvm_status_text(CvmStatus status);
const char *cvm_reason_text(CvmReason reason);

typedef struct { CvmWord count, items; } CvmUsage;

#define CVM_NOT_COUNTED (~0UL)

/* Exact counts. docs/host.md defines each one. */
typedef struct {
    CvmWord steps;
    CvmWord holes;              /* or CVM_NOT_COUNTED, without CVM_COUNT_HOLES */
    CvmWord blakes;
    const CvmWord *builtins;    /* instances, indexed by CvmBuiltin */
    size_t builtin_count;
    const CvmUsage *syscalls;   /* indexed by CvmSys */
    size_t syscall_count;
} CvmResources;

enum {
    CVM_ACCESS_READ,            /* contract, key, value */
    CVM_ACCESS_WRITE,           /* contract, key, new value */
    CVM_ACCESS_CLASS_HASH,      /* GetClassHashAt: contract, value = class or zero */
    CVM_ACCESS_DEPLOY,          /* contract, value = class */
    CVM_ACCESS_REPLACE,         /* contract, value = new class */
    CVM_ACCESS_BLOCK_HASH       /* key = block number, value = hash */
};

/* Entry of the one log of the whole call tree, in order of execution. */
typedef struct {
    CvmWord kind;
    size_t call;                /* index for cvm_call_at */
    Felt contract, key, value;
    int undone;                 /* its call or an enclosing one failed */
    int apply;                  /* a change that the host has to make */
} CvmAccess;

typedef struct {
    size_t call;
    Felt contract;
    const Felt *keys, *data;
    size_t key_count, data_count;
} CvmEmitted;

typedef struct {
    size_t call;
    Felt contract, to;
    const Felt *payload;
    size_t count;
} CvmSent;

#define CVM_NO_CALL ((size_t)-1)
#define CVM_FRAMES 20           /* as many as Starknet's error texts show */

/* One contract call. Undone and failed calls have a record too. */
typedef struct {
    size_t parent;              /* index, CVM_NO_CALL for the outermost */
    CvmWord depth;              /* 1 for the outermost */
    CvmWord kind;               /* CVM_EXTERNAL and so on */
    CvmWord via;                /* CvmSys that made it. Nothing made the
                                 *   outermost, so read parent first */
    Felt caller, contract, class_hash, selector;
    const Felt *args;
    size_t count;
    CvmWord metering;           /* as run, inherited from the callers */
    CvmWord gas_given, gas_used;
    CvmStatus status;           /* receipt.status if still open at a stop */
    int undone;                 /* this call or an enclosing one failed */
    /* Of a call that was open at a stop, otherwise zero: the instruction where
     * it stands, and the call instructions of its open Cairo functions, the
     * innermost first. frame_count is at most CVM_FRAMES: beyond that, the
     * outermost are missing. All are offsets in the code. */
    CvmWord pc;
    const CvmWord *frames;
    size_t frame_count;
    int message;                /* 1: a CvmLegacyMessage is at pc or a frame */
    const Felt *result;         /* returned words, or its own failure words */
    size_t result_count;
    CvmResources own;           /* without the calls it made */
} CvmCall;

/* A call that never started, so that it has no record. */
typedef struct {
    CvmWord kind;               /* CVM_EXTERNAL and so on. Zero: there is none */
    CvmWord via;                /* CvmSys that wanted it */
    Felt contract, class_hash;  /* zero where nothing is deployed */
    Felt selector;              /* zero for a constructor that was not found */
} CvmRefused;

/* Why and where a request without a result stopped. After CVM_RETURNED and
 * CVM_PANICKED all of it is zero. To follow the open calls outwards, start at
 * cvm_call_at(worker, call) and take parent. */
typedef struct {
    CvmReason reason;
    CvmError error;             /* for CVM_WHY_VM, WHY_HINT and WHY_LIMIT */
    const char *field;          /* the field or callback that the reason is
                                 *   about: "rules.max_events", "limits.stack",
                                 *   or NULL */
    size_t call;                /* the innermost open call, or CVM_NO_CALL */
    CvmWord depth, pc;          /* the same as in its record, */
    Felt class_hash, contract;  /*   and zero without one */
    Felt syscall;               /* its selector, zero if outside a syscall */
    CvmWord gas_left;           /* last gas counter seen, for the revert fee */
    CvmWord steps;              /* taken by steps-metered calls */
    /* The call that was wanted, for CVM_WHY_DEPTH, NO_CONTRACT, NO_CLASS and
     * ADDRESS_TAKEN, and for CONSTRUCTOR if the class has none. Also for WHY_VM
     * if the constructor of a Cairo 0 class has another name. There is none
     * for a constructor that ran and failed: that one has a record, the last
     * with call as its parent. ReplaceClass wants no call either. */
    CvmRefused refused;
    /* For CVM_WHY_ARGUMENT: which cell of the syscall's request, where 0 is the
     * selector and 1 the gas, and the felt that is wrong. The cell of a wrong
     * element is the one where its span starts. value is zero if the cell is
     * empty or has a pointer.
     * For CVM_WHY_EVENT: value is the number of keys, data felts or events that
     * is over the limit in field.
     * For CVM_WHY_NO_CLASS: value is the class hash. */
    CvmWord cell;
    Felt value;
} CvmFailure;

/* Extra detail after CVM_ENDED, for selected instruction and syscall failures.
 * A hint that fails has none. An error text can be made from it, see examples/revert_text.c. Borrowed until
 * the next call of the worker. A NULL result means no additional evidence.
 * Only program and execution pointers use stable reference coordinates.
 * A pointer uses offset in limb 0 and zeroes in the remaining limbs. The
 * comments say what value has. Values that they do not name are zero, with
 * segment -1. */
typedef enum {
    CVM_FAULT_NONE,
    CVM_FAULT_ASSERT,           /* 0: dst, 1: what it should be */
    CVM_FAULT_RETURN_PC,        /* 0: op0, 1: the address behind the call */
    CVM_FAULT_RETURN_FP,        /* 0: dst, 1: fp */
    CVM_FAULT_OP0,              /* 0: the address of the empty cell of op0 */
    CVM_FAULT_OP1,              /* 0: the address of the empty cell of op1 */
    CVM_FAULT_DST,              /* dst is empty */
    CVM_FAULT_DEREF,            /* op0 is empty, and op1 lies where it points */
    CVM_FAULT_NOT_PTR,          /* the same, but op0 is a felt */
    CVM_FAULT_IMMEDIATE,        /* an immediate that is not the next word */
    CVM_FAULT_MUL,              /* 0: op0, 1: op1, not both felts */
    CVM_FAULT_JUMP,             /* a relative jump by a pointer */
    /* Of a syscall. The wrong felt is in CvmFailure.value: */
    CVM_FAULT_DOMAIN,           /* a storage domain that is not zero */
    CVM_FAULT_KEY,              /* a storage key or address of 2^251 or more */
    CVM_FAULT_DEPLOY,           /* deploy_from_zero is not 0 or 1 */
    CVM_FAULT_PARITY,           /* the parity of y is not 0 or 1 */
    CVM_FAULT_GAS,              /* the gas has more than 64 bits */
    CVM_FAULT_BLOCK,            /* the block number has more than 64 bits */
    CVM_FAULT_L1                /* the receiver of a message is no L1 address */
} CvmFaultKind;
typedef struct {
    CvmFaultKind kind;
    Felt value[2];
    int segment[2];             /* of each value: -1 for a felt, 0 for a pointer
                                 *   into the program, 1 into the stack */
} CvmFault;
const CvmFault *cvm_worker_fault(const CvmWorker *worker);

/* Lent by the worker until its next call or its destruction. After
 * CVM_RETURNED and CVM_PANICKED everything but failure is set. CVM_ENDED
 * gives status, failure, calls and the access log (all undone, apply = 0).
 * The other statuses give only status, failure and calls. */
typedef struct {
    CvmStatus status;
    CvmFailure failure;
    CvmWord gas_used, gas_left; /* of request.gas */
    const Felt *result;         /* returned words, or failure words */
    size_t result_count;
    CvmResources total;         /* every call that ran, undone ones too */
    CvmResources by_steps;      /* the steps-metered calls among them */
    size_t calls;               /* for cvm_call_at, in order of their start */
    const CvmAccess *accesses;
    size_t access_count;
    const CvmEmitted *events;   /* the ones that count, in order */
    size_t event_count;
    const CvmSent *messages;    /* the ones that count, in order */
    size_t message_count;
} CvmReceipt;

/* ---- Worker ------------------------------------------------------------ */

#define CVM_WORKER_TRACE 1UL    /* give register rows to the witness callback */
#define CVM_WORKER_CHECKED 2UL  /* use the plain reference loop */

/* What one worker may use. Zero selects the default in brackets. Going over
 * a limit gives CVM_UNSUPPORTED, never a contract failure. */
typedef struct {
    size_t bytes;               /* address space for the memory of all depths. Only
                                 *   what calls touch becomes real memory [2^32] */
    size_t steps;               /* all calls of one request [2^24] */
    size_t calls;               /* call records [1024] */
    size_t words;               /* felts kept for the receipt [2^20] */
    size_t accesses;            /* log entries [16384] */
    size_t events, messages;    /* [4096], [1024] */
    size_t points;              /* secp points of the open calls [4096] */
    /* Per call: */
    size_t segments;            /* [128] */
    size_t stack;               /* cells of the execution segment [65536] */
    size_t cells;               /* cells of every other plain segment [8192] */
    size_t builtin_cells;       /* cells of each builtin segment [32768] */
    size_t dict_keys, dict_accesses;    /* [4096], [16384] */
    size_t gates;               /* of one arithmetic circuit [4096] */
    size_t cache_pairs;         /* Pedersen results kept, a power of 2 [4096].
                                 * Table workers at 1024 or more may also keep
                                 * 64 contributions per input position. */
    CvmWord flags;
} CvmLimits;

/* The defaults fit calls of usual size. These are for calls that use all the gas or
 * steps of a transaction. A worker with them reserves about 5 GB of address space
 * per depth and keeps what its calls touched, so make one when a call needs it and
 * destroy it after. docs/host.md says how far both reach, and where they end. */
extern const CvmLimits cvm_large_limits;
/* The first limit that is out of range, or NULL if all are good. */
const char *cvm_limits_fault(const CvmLimits *limits);
/* A worker runs one call at a time. Give each thread its own. limits may be
 * NULL. CVM_OPERAND is a bad limit, CVM_LIMIT is out of memory. */
CvmError cvm_worker_create(const CvmEngine *engine, const CvmLimits *limits,
                           CvmWorker **out);
void cvm_worker_destroy(CvmWorker *worker);
/* Run one call and everything below it. Returns receipt->status. The host's
 * state is never changed: make the accesses marked apply, in order. Only
 * CVM_RETURNED has any. */
CvmStatus cvm_worker_call(CvmWorker *worker, const CvmRequest *request,
                          CvmReceipt *receipt);
/* Record i of the last call, or NULL past the end. */
const CvmCall *cvm_call_at(const CvmWorker *worker, size_t i);
#ifdef __cplusplus
}
#endif
#endif
