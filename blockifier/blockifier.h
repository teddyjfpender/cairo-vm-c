#ifndef BLOCKIFIER_H
#define BLOCKIFIER_H
#include "engine.h"
#include "state.h"
#include "tx.h"
#include "bouncer.h"

#define BF_ABI_VERSION 2UL
/* Status and diagnostics are separate. Only INCLUDED and REVERTED commit.
 * A caller must abort a candidate on LOCAL, LIMIT, VM_ERROR or UNSUPPORTED. */
typedef enum {
    BF_INCLUDED, BF_REVERTED, BF_REJECTED, BF_FULL, BF_LOCAL, BF_LIMIT,
    BF_VM_ERROR, BF_UNSUPPORTED, BF_INVALID
} BfStatus;
typedef enum {
    BF_INPUT, BF_NONCE_CHECK, BF_PRECHECK, BF_CONSTRUCT, BF_VALIDATE,
    BF_EXECUTE, BF_POSTCHECK, BF_TRANSFER, BF_CAPACITY
} BfPhase;

typedef struct {
    const CvmClass *image;
    Felt compiled_hash;
    size_t code_bytes;
    /* Set for Sierra >= 1.7.0. Older Cairo 1 contracts use CairoSteps. */
    int sierra;
    /* Required for bouncer admission. Set migrate for a pending V1 to V2
     * conversion and include both hash algorithms in migration_resources.
     * Replay of V3 declares on 0.14.1+ also requires the authenticated
     * compiled_hash_v2 even when no migration is pending. */
    BfVmUsage hash_resources, migration_resources;
    int migrate;
    Felt compiled_hash_v2;
} BfClass;
/* Resolve an authenticated, immutable class by hash. Return 0 on a reader
 * fault, 1 on success. Classes stay alive until bf_destroy. Supplying a
 * class for DECLARE does not make it executable until declared in state. */
typedef int (*BfResolve)(void *ctx, const Felt *hash, BfClass *out);
typedef struct {
    Felt chain_id, sequencer, strk, eth;
    BfPrices strk_prices, eth_prices;
    unsigned long number, timestamp;
    int blob;
} BfBlock;

typedef struct {
    Felt contract;
    size_t call, nkeys, ndata;
    const Felt *keys, *data;
} BfEvent;
typedef struct {
    Felt from, to;
    size_t call, count;
    const Felt *payload;
} BfMessage;
typedef struct {
    Felt caller, contract, selector, class_hash;
    unsigned long kind, gas, gas_left;
    size_t parent, steps, count;
    const Felt *result;
    BfPhase phase;
    int failed, delegate, sierra;
} BfCall;
#define BF_ROOT ((size_t)-1)
typedef struct {
    BfStatus status;
    BfPhase phase;
    BfFeeStatus fee_status;
    CvmError vm_error;
    Felt hash;
    BfBill bill;
    BfUsage usage;
    size_t steps, syscalls, ncalls, nevents, nmessages;
    const BfCall *calls;
    const BfEvent *events;
    const BfMessage *messages;
    /* Raw executed primitives exclude transfer. Visits include transfer. */
    BfVmUsage primitives;
    size_t nvisited;
    const BfVisited *visited;
} BfReceipt;

/* Check a transaction in isolation, then its marginal contribution to the
 * block. BF_INCLUDED advances the bouncer, all other outcomes leave it intact. */
BfStatus bf_bouncer_try(BfBouncer *b, BfState *state, size_t depth,
                        const BfReceipt *receipt, int blob,
                        BfResolve resolve, void *ctx);
typedef struct {
    size_t transactions, events, message_words, steps;
    BfGas gas;
} BfWeight;
/* Optional synchronous policy. Inspect tentative state at depth and the
 * complete receipt. Return BF_INCLUDED, BF_FULL, BF_REJECTED or BF_LOCAL.
 * No mutations, reentry or publication from callbacks. */
typedef BfStatus (*BfAdmit)(void *, BfState *, size_t, const BfReceipt *);
/* vm is what one worker of cairo-vm-c may use. bf_limits serves calls of usual
 * size. A second executor on the same state with vm = cvm_large_limits runs the
 * largest ones after BF_LIMIT, for about 5 GB of address space per depth. The
 * other sizes are of the receipts of one transaction. */
typedef struct {
    CvmLimits vm;
    size_t calls, events, messages, words, depth;
    BfWeight capacity;
    BfBouncer *bouncer; /* Optional. Borrowed for this block. */
    BfAdmit admit;
    void *admit_ctx;
} BfLimits;
typedef struct BfExecutor BfExecutor;
void bf_limits(BfLimits *limits);
BfExecutor *bf_create(unsigned long abi, const CvmEngine *engine, BfState *state,
                      BfResolve resolve, void *ctx, const BfBlock *block,
                      const BfLimits *limits);
/* Bind a replay-only executor to an authenticated header's exact schedule.
 * Use bf_replay with a transaction hash. No candidate, unverified replay,
 * query, preflight, view or modern bouncer may use this executor.
 * The host authenticates the block and verifies any proofs before replay.
 * Replay checks SNOS proof facts. It does not verify proofs. */
BfExecutor *bf_create_replay(unsigned long abi, const CvmEngine *engine, BfState *state,
                             BfResolve resolve, void *ctx, const BfBlock *block,
                             const BfLimits *limits, const BfSchedule *schedule);
void bf_destroy(BfExecutor *e);
BfWeight bf_weight(const BfExecutor *e);
/* Last available rejection, failed VM request, validation result or
 * fee postcheck, or NULL. Nonce, proof-fact and redeclaration errors
 * have CVM_RETURNED, BF_ROOT and no VM detail.
 * BF_VALIDATE with CVM_RETURNED means invalid validation retdata.
 * BF_POSTCHECK has status CVM_RETURNED, first_call BF_ROOT and no VM
 * detail. A successful fee transfer preserves the original failure. first_call
 * is the base of VM call indices within the transaction (detail.call is
 * relative to it). detail applies to CVM_ENDED and infrastructure errors.
 * text is NULL if no Starknet spelling is available. See failure.md.
 * Borrowed until the next attempt on e or its destruction. */
typedef struct {
    BfPhase phase;
    CvmStatus status;
    size_t first_call;
    CvmFailure detail;
    const char *text;
    size_t length;
} BfFailure;
const BfFailure *bf_failure(const BfExecutor *e);
/* Execution borrows all inputs. Returned arrays expire at the next attempt.
 * Account validation and fee transfer are mandatory for account transactions.
 * Candidate mode admits V3 accounts and paid v0 L1 handlers. The caller
 * authenticates L1 message origin, payment, nonce and ordering. Query
 * simulates without commit, including the query version bit. */
/* PREFLIGHT checks a V3 Invoke through its validation receipt. It
 * simulates DeployAccount and Declare through fee transfer. It never
 * publishes writes, charges a fee or reserves block capacity. */
typedef enum { BF_CANDIDATE, BF_REPLAY, BF_QUERY, BF_PREFLIGHT } BfMode;
typedef struct {
    BfTx tx;
} BfInput;
BfStatus bf_execute(BfExecutor *e, const BfInput *input, BfMode mode, BfReceipt *out);
/* Replay with a mandatory transaction hash from the block. Verify it before
 * touching state and expose that exact hash to the contract. This includes
 * historical hash variants accepted by bf_tx_matches_archive. */
BfStatus bf_replay(BfExecutor *e, const BfInput *input, const Felt *hash, BfReceipt *out);
/* Bounded external view with zero caller. All writes are discarded. Read result
 * words from calls[0] on success. GetExecutionInfo uses Blockifier's
 * default version-zero transaction with three resource bounds. */
BfStatus bf_view(BfExecutor *e, const Felt *address, const Felt *selector,
                 const Felt *calldata, size_t count, BfReceipt *out);
/* Optional session output alongside the compact receipt. Frames have exactly
 * the same indices as receipt->calls. Keep the original VM gas (step-mode
 * roots may have a different transaction allowance). Counts are local,
 * before OS charges. Gas-metered holes may be CVM_NOT_COUNTED. */
typedef struct {
    const Felt *args;
    size_t count;
    unsigned long initial_gas, via;
    BfVmUsage own;
    size_t nsys;
    CvmUsage sys[35]; /* ABI v2 modern and legacy selectors */
    int undone, panicked;
} BfFrame;
typedef void (*BfFullSink)(void *, size_t, const BfFrame *, size_t,
                           const CvmAccess *, size_t);

typedef void (*BfSink)(void *, size_t, const BfReceipt *);
/* Optional additional sink after each ordered BF_REVERTED receipt. The
 * diagnostic is borrowed for the callback and may be NULL. Stage these
 * in the same context as receipts and discard them on any block failure. */
typedef void (*BfRevertSink)(void *, size_t, const BfFailure *);
/* A fixed payload is atomic. Keep all inputs and pointed-to arrays
 * immutable until return, including from callbacks. Workers may hash
 * independent inputs ahead. The sink receives tentative receipts in order.
 * Discard them all unless BF_INCLUDED is returned. failed receives count on
 * success or the failing index. Reverted transactions are valid inclusions. */
BfStatus bf_candidate(BfExecutor *e, const BfInput *inputs, size_t count,
                      BfSink sink, void *ctx, size_t *failed);
BfStatus bf_candidate_with_reverts(BfExecutor *e, const BfInput *inputs, size_t count,
                                   BfSink sink, BfRevertSink revert, void *ctx, size_t *failed);
#endif
