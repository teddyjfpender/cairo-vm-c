#ifndef BF_EXECUTE_INTERNAL_H
#define BF_EXECUTE_INTERNAL_H
#include "blockifier.h"
#include "crypto.h"
#include "hash_internal.h"
#include <string.h>
typedef struct {
    BfExecutor *idle;
    BfFullSink full;
    struct BfLane *lane;
    BfState *overlay;
    /* The dispatcher alone uses the block and bouncer slots on lane 0. */
    BfState *block;
    BfBouncer *bouncer;
} BfScratch;

BfExecutor *bf_create_cached(unsigned long abi, const CvmEngine *engine, BfState *state,
                             BfResolve resolve, void *ctx, const BfBlock *block,
                             const BfLimits *limits, BfScratch *scratch);

/* Private to one forward pass of a candidate lane. Never retained by
 * the executor across calls, retries, fallback or block boundaries. */
typedef struct {
    size_t index, count;
    const BfInput *next;
    Felt hashes[BF_HASH_RUN];
} BfHashWindow;
/* Caller-provided windows are private executor machinery. In particular
 * the shared library must never expose a precomputed hash entry point. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((visibility("hidden")))
#endif
BfStatus bf_candidate_next(BfExecutor *, const BfInput *, size_t remaining, size_t stride,
                           BfHashWindow *, BfReceipt *);

/* Full restart, already current, or only the execute suffix must run again. */
typedef enum { BF_RESTART, BF_CURRENT, BF_RETRY_EXECUTE } BfTurn;
size_t bf_overlay_size(const BfState *);
int bf_overlay_discard_suffix(BfState *, size_t keep);

struct BfExecutor {
    BfScratch *scratch;
    BfState *state;
    BfResolve resolve;
    void *ctx;
    BfLimits limits;
    BfBlock block;
    const BfSchedule *schedule;
    int replay_only;
    BfWeight weight;
    CvmPrice prices[CVM_SYS_COUNT];
    CvmRules rules;
    size_t used, tx_depth, naccess;
    /* What the last call left: its gas counter and the steps it took from its
     * allowance. A failed execution pays for the difference. */
    unsigned long gas_left;
    size_t steps_taken;
    /* Steps of validation as Blockifier subtracts them from execution. */
    size_t validation_steps;
    /* Class hashes that the state gave for a contract in this call. */
    const Felt *known;
    size_t nknown;
    int active, validating, view, legacy_root;
    const BfInput *input;
    BfReceipt receipt;
    BfStatus fault;
    BfFailure failure;
    /* Parallel candidates validate the private snapshot and acquire the
     * ordered turn before any fee transfer or block admission. */
    BfTurn (*before_transfer)(void *, size_t validated);
    void *turn;

    /* Only the suffix below is retained across blocks. No callbacks,
     * state pointers, lengths, diagnostics or scheduler links survive. */
    size_t reserved_calls, reserved_events, reserved_messages, reserved_words;
    CvmLimits reserved_vm;
    Felt validate, validate_deploy, validate_declare, execute, transfer, constructor;
    CvmWorker *worker;
    const CvmEngine *grow; /* Only the candidate wrappers own their worker limits. */
    BfCurves curves;
    BfEvent *events;
    BfVisited *visited;
    BfMessage *messages;
    BfCall *calls;
    BfFrame *frames;
    CvmAccess *accesses;
    size_t frame_cap, access_cap;
    Felt *arena;
    /* Scratch for the full stack before Starknet's middle truncation. */
    char failure_text[98304];
    BfHashCache cache;
};
extern const Felt bf_zero, bf_one;
#define BF_EQ(x,y) (memcmp((x),(y),sizeof(Felt)) == 0)
#define BF_ZERO(x) BF_EQ((x),&bf_zero)
#define BF_MIN(x,y) ((x)<(y) ? (x) : (y))
/* Pre-0.13.4 fees merge validation and execution diffs independently. */
int bf_split_fee_counts(BfState *s, size_t depth, const Felt *token,
                        const Felt *balance, BfCounts *out);
/* Prices and protocol limits for cairo-vm-c. */
void bf_rules(BfExecutor *e);
/* The formatter from examples/revert_text.c, built under our namespace. */
size_t bf_revert_text(char *out, size_t size, const CvmWorker *w,
                      const CvmRequest *q, const CvmReceipt *r, int strip);
size_t bf_validation_text(char *out, size_t size, const CvmWorker *w, int legacy);
Felt *bf_words(BfExecutor *e, size_t count);
/* Run an entry point and everything below it, then copy its receipt behind what
 * the executor has. call.gas and call.steps are its allowance. BF_INCLUDED has
 * written its changes to the state. BF_REVERTED is a contract that failed and
 * BF_REJECTED a call that a protocol rule ended. Neither changed the state. */
BfStatus bf_invoke(BfExecutor *e, BfCall call, const Felt *args, size_t count);
BfStatus bf_deploy(BfExecutor *e, BfCall call, const Felt *args, size_t count);
#endif
