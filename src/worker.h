#ifndef CVM_WORKER_H
#define CVM_WORKER_H
/* What the files of the embedding interface share. engine.c makes engines,
 * classes and workers, rules.c and info.c check what the caller gives, state.c
 * keeps the state changes and asks the host, call.c runs calls and syscall.c
 * answers their packets. */
#include "engine.h"
#include "slot.h"
#include "touch.h"

/* Fails to compile if the condition is false. */
#define ENSURE(name,condition) typedef char name[(condition) ? 1 : -1]

/* Deepest call that rules may allow: calls recurse on the C stack. */
#define CVM_DEPTHS 256
/* Builtins that a contract can have at once. */
#define CVM_CONTRACT_BUILTINS 9
#define CVM_PRICES (sizeof(CvmBuiltinPrices)/sizeof(CvmWord))

struct CvmEngine {
    CvmPedersenTable *pedersen;
    CvmCurveTable *curve;
    Felt names[CVM_SYS_WITH_LEGACY];  /* syscall selectors */
};

struct CvmClass {
    const CvmEngine *engine;
    CvmProgram *program;
    CvmHints *hints;
    CvmLegacyKind *legacy;      /* indexed by hint, NULL for CASM */
    CvmEntry *entries;
    CvmLegacyMessage *messages;
    size_t count, message_count;
};

typedef struct {
    Felt n;
    int has_n, outer_arc;
} LegacyScope;

/* The VM of one depth. It serves one call after another. */
typedef struct {
    Cvm *vm;
    CvmRegs *rows;              /* registers of the steps not yet marked */
    CvmTouch touch;
    SignedPair *signatures;     /* grow on Cairo 0 ECDSA, reusable */
    size_t signature_cap;
    LegacyScope *scopes;        /* Cairo 0 memcpy/memset, excluded arc */
    size_t scope_cap;
    CvmWord frames[CVM_FRAMES]; /* of the call that was open here at a stop */
} Machine;

typedef struct { Felt hash; CvmCode code; int found; } KnownClass;
typedef struct { CvmSecpPoint at; int curve; } KnownPoint;
typedef struct { CvmWord builtins[CVM_MUL_MOD+1]; CvmUsage syscalls[CVM_SYS_WITH_LEGACY]; } Counts;

struct CvmWorker {
    const CvmEngine *engine;
    CvmLimits limits;
    CvmCache *cache;
    CvmBases *bases;            /* recurring public EC_OP bases, private to this worker */
    int busy;
    size_t bytes, machine_bytes, row_count, *caps;
    Machine *machines[CVM_DEPTHS];

    /* The running request. */
    const CvmRequest *request;
    const CvmCallbacks *host;
    CvmStatus status;           /* CVM_RETURNED until something stops it */
    CvmFailure failure;
    CvmFault fault;
    CvmWord gas_left;           /* basis for the revert fee */
    CvmWord spent, spent_by_steps;
    CvmWord drawn;              /* random points handed out */

    /* State changes, see state.c. */
    Bucket *table;
    /* Seeded probes point to stable, densely numbered journal rows.
     * Each initialized slot is zero or the row number plus one. */
    size_t *slots, table_size, max_slots, taken_count;
    Undo *undo;
    size_t written, emitted, sent;
    CvmAccess *accesses;
    size_t access_count;
    CvmEmitted *events;
    CvmSent *messages;

    Felt *words;                /* arguments, results, events, messages */
    size_t word_count;
    KnownClass *classes;
    size_t class_count;
    KnownPoint *points;
    size_t point_count;
    CvmCall *calls;
    Counts *counts;             /* one per call, then total and by_steps */
    size_t call_count;

    /* Owned snapshot of the last successfully validated rules. */
    CvmRules checked;
    CvmPrice prices[CVM_SYS_COUNT];
};

/* One running call. */
typedef struct {
    CvmHost host;               /* next_segment and the syscall handler */
    CvmWorker *w;
    Cvm *vm;
    Machine *machine;
    size_t call;                /* index of the record */
    const CvmTxInfo *tx;        /* of the request, or of the MetaTxV0 around it */
    CvmWord shown;              /* CvmCode.shown of the class */
    const CvmClass *image;
    size_t signature_segment, scope_count;
    CvmAddr system;             /* where the next packet starts */
    size_t done, base, seen;    /* steps: this run, earlier runs, accounted */
    size_t info, sha[2], secp;  /* segments, zero until needed */
    size_t first_point, points;
    int sys;                    /* CvmSys being answered, or -1 */
    int cut;                    /* a syscall ran calls, which took of the steps */
    int refused;                /* Cairo 0 wrote behind an array that Starknet locks */
} Frame;

/* The segment with the builtin prices comes right before the syscalls. */
#define PRICES(f) ((f)->system.seg-1)

/* What a syscall or the host asks call.c to run. */
typedef struct {
    CvmWord kind, via;
    Felt caller, contract, class_hash, selector;
    const Felt *args;           /* in w->words */
    size_t count;
    CvmWord gas;
    const CvmTxInfo *tx;        /* NULL: the one of the caller or request */
    const CvmCode *code;        /* NULL: ask for class_hash */
} Target;

/* ---- engine.c ---- */
int cvm_same(const Felt *a, const Felt *b);
int cvm_zero(const Felt *x);
int cvm_deploy_with_table(const CvmPedersenTable *table, const CvmDeploy *d, Felt *contract);
/* A short string as Cairo packs it, at most 31 characters. */
void cvm_text(Felt *out, const char *s);
/* The machine for a depth, made on first use. NULL after stopping the request. */
Machine *cvm_machine(CvmWorker *w, const CvmProgram *p, size_t depth);

/* ---- rules.c ---- */
/* What keeps a request from running: the name of a field, or NULL. If a price
 * is at fault, *sys is its syscall, else CVM_SYS_COUNT. */
const char *cvm_rules_fault(const CvmRules *r, size_t *sys);
const char *cvm_worker_rules_fault(CvmWorker *w, const CvmRules *r, size_t *sys);
const char *cvm_request_fault(const CvmRequest *r, const CvmEngine *e);
const char *cvm_code_fault(const CvmCode *code, const CvmEngine *e);
/* Fill the price segment. A price that the rules lack stays an empty cell. */
void cvm_prices_write(CvmValue *cells, const CvmRules *r);
/* Is a in the price segment, where the rules have no price? */
int cvm_price_lacks(const Frame *f, CvmAddr a);
/* Has the program put a value there? */
int cvm_price_invented(const Frame *f);
/* After a failure: could the cause be a price that the rules lack? */
int cvm_price_missed(const Frame *f, const CvmHints *h);

/* ---- info.c ---- */
/* The field for which a transaction cannot be shown, or NULL. */
const char *cvm_tx_fault(const CvmTxInfo *tx);
/* What a class with these CVM_SHOW_ flags sees of it. */
CvmTxInfo cvm_tx_shown(const CvmTxInfo *tx, CvmWord shown);
/* Cells for block, transaction and call, or 0 if they are more than limit. */
size_t cvm_info_size(const CvmTxInfo *tx, size_t limit);
void cvm_info_write(CvmValue *cells, long seg, const CvmBlockInfo *block,
                    const CvmTxInfo *tx, const CvmCall *call);

/* ---- state.c ---- */
/* Stop the whole request. The first reason wins. Always returns an error. */
CvmError cvm_stop(CvmWorker *w, CvmReason why, CvmError error);
/* Stop because of this field of CvmLimits, or NULL if memory ran out. */
CvmError cvm_over(CvmWorker *w, const char *name);
/* The same because t cannot start. */
CvmError cvm_refuse(CvmWorker *w, const Target *t, CvmReason why);
void cvm_state_clear(CvmWorker *w);
Mark cvm_state_mark(const CvmWorker *w);
void cvm_state_close(CvmWorker *w, int failed, Mark m, size_t first_access);
CvmError cvm_storage_read(CvmWorker *w, size_t call, const Felt *key, Felt *value);
CvmError cvm_storage_write(CvmWorker *w, size_t call, const Felt *key, const Felt *value);
/* The class of a contract now, zero if none. */
CvmError cvm_class_at(CvmWorker *w, const Felt *contract, Felt *hash);
CvmError cvm_set_class(CvmWorker *w, size_t call, CvmWord kind, const Felt *contract,
                       const Felt *hash);
CvmError cvm_block_hash(CvmWorker *w, size_t call, CvmWord number, Felt *hash);
CvmError cvm_log_access(CvmWorker *w, size_t call, CvmWord kind, const Felt *contract,
                        const Felt *key, const Felt *value);
/* Code of a class. Not declared ends the request. call: what wanted to run it,
 * or NULL. */
CvmError cvm_code_of(CvmWorker *w, const Felt *hash, const Target *call,
                     const CvmCode **code);
/* Room for n more felts, or NULL after stopping the request. */
Felt *cvm_words(CvmWorker *w, size_t n);
CvmError cvm_add_event(CvmWorker *w, size_t call, const Felt *keys, size_t key_count,
                       const Felt *data, size_t data_count);
CvmError cvm_add_message(CvmWorker *w, size_t call, const Felt *to,
                         const Felt *payload, size_t count);
/* Before a callback: a value that no answer can have, so that one that writes
 * nothing is noticed. */
void cvm_unanswered(Felt *x);
/* Turn the answer of a callback into an error. none: NONE is an answer. */
CvmError cvm_answer(CvmWorker *w, const char *name, int code, int none);
/* Stop because of this callback. */
CvmError cvm_blame(CvmWorker *w, const char *name, CvmReason why);

/* ---- call.c ---- */
/* Run a call below f, or the outermost one if f is NULL. CVM_OK means that
 * the record tells how it ended, an error that the request has stopped. */
CvmError cvm_invoke(CvmWorker *w, const Frame *f, const Target *t, size_t *index);
/* Take the price of a syscall with n items from the counter, or leave it. */
int cvm_pay(CvmWord *gas, const CvmPrice *price, CvmWord prepaid, size_t n);
/* Bring w->spent up to date and check the step limits. */
CvmError cvm_count_steps(Frame *f);

/* ---- syscall.c ---- */
void cvm_syscall_names(Felt names[CVM_SYS_WITH_LEGACY]);
/* Does it have items with a price of their own? */
int cvm_syscall_items(size_t sys);
CvmError cvm_answer_syscall(void *frame, Cvm *v, CvmAddr at);

CvmError cvm_legacy_syscall(void *frame, Cvm *v, CvmAddr at);

/* ---- sha2.c ---- */
void cvm_sha256_block(CvmWord state[8], const CvmWord block[16]);
void cvm_sha512_block(CvmWord state[8], const CvmWord block[16]);
#endif
