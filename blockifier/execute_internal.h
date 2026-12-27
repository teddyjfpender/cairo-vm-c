#ifndef BF_EXECUTE_INTERNAL_H
#define BF_EXECUTE_INTERNAL_H
#include "blockifier.h"
#include "hash_internal.h"
#include "frame_internal.h"
#include <string.h>
typedef struct {
    const CvmClass *image;
    const CvmEntry *entry;
    CvmWorker *worker;
    size_t *sizes;
    int busy;
} BfWorker;
struct BfExecutor {
    const CvmPedersenTable *table;
    BfState *state;
    BfResolve resolve;
    void *ctx;
    BfLimits limits;
    BfBlock block;
    BfWeight weight;
    Felt validate, validate_deploy, validate_declare, execute, transfer, constructor;
    BfWorker *pool;
    size_t evict;
    BfEvent *events;
    BfVisited *visited;
    BfMessage *messages;
    BfCall *calls;
    Felt *arena;
    size_t used, depth, validation_steps, tx_depth;
    unsigned long revert_gas;
    int active, validating, view;
    const BfInput *input;
    BfReceipt receipt;
    BfStatus fault;
    BfHashCache cache;
};
typedef struct {
    BfExecutor *e;
    size_t call, info, *sizes;
    void *crypto;
    CvmDispatch dispatch;
    CvmRegs initial;
} BfFrame;
extern const Felt bf_zero, bf_one;
#define BF_EQ(x,y) (memcmp((x),(y),sizeof(Felt)) == 0)
#define BF_ZERO(x) BF_EQ((x),&bf_zero)
#define BF_MIN(x,y) ((x)<(y) ? (x) : (y))
Felt *bf_words(BfExecutor *e, size_t count);
BfStatus bf_invoke(BfExecutor *e, BfCall call, const Felt *args, size_t count);
BfStatus bf_deploy(BfExecutor *e, BfCall call, const Felt *args, size_t count);
CvmError bf_syscall(void *ctx, Cvm *vm, CvmAddr at);
CvmError bf_measure(const Cvm *v, CvmRegs initial, size_t steps,
                    const size_t *sizes, BfVmUsage *usage);
#endif
