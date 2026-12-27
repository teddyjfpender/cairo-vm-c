#ifndef BF_EXECUTE_INTERNAL_H
#define BF_EXECUTE_INTERNAL_H
#include "blockifier.h"
#include "crypto.h"
#include "hash_internal.h"
#include <string.h>
struct BfExecutor {
    BfState *state;
    BfResolve resolve;
    void *ctx;
    BfLimits limits;
    BfBlock block;
    BfWeight weight;
    Felt validate, validate_deploy, validate_declare, execute, transfer, constructor;
    CvmWorker *worker;
    CvmPrice prices[CVM_SYS_COUNT];
    CvmRules rules;
    BfCurves curves;
    BfEvent *events;
    BfVisited *visited;
    BfMessage *messages;
    BfCall *calls;
    Felt *arena;
    size_t used, tx_depth;
    /* What the last call left: its gas counter and the steps it took from its
     * allowance. A failed execution pays for the difference. */
    unsigned long gas_left;
    size_t steps_taken;
    /* Steps of validation as Blockifier subtracts them from execution. */
    size_t validation_steps;
    /* An ended call wrote storage, and its log is not known. */
    int unseen_writes;
    /* Class hashes that the state gave for a contract in this call. */
    const Felt *known;
    size_t nknown;
    int active, validating, view;
    const BfInput *input;
    BfReceipt receipt;
    BfStatus fault;
    BfHashCache cache;
};
extern const Felt bf_zero, bf_one;
#define BF_EQ(x,y) (memcmp((x),(y),sizeof(Felt)) == 0)
#define BF_ZERO(x) BF_EQ((x),&bf_zero)
#define BF_MIN(x,y) ((x)<(y) ? (x) : (y))
/* Prices and protocol limits for cairo-vm-c. */
void bf_rules(BfExecutor *e);
Felt *bf_words(BfExecutor *e, size_t count);
/* Run an entry point and everything below it, then copy its receipt behind what
 * the executor has. call.gas and call.steps are its allowance. BF_INCLUDED has
 * written its changes to the state. BF_REVERTED is a contract that failed and
 * BF_REJECTED a call that a protocol rule ended. Neither changed the state. */
BfStatus bf_invoke(BfExecutor *e, BfCall call, const Felt *args, size_t count);
BfStatus bf_deploy(BfExecutor *e, BfCall call, const Felt *args, size_t count);
#endif
