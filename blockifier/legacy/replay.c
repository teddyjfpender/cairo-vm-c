/* Test bridge for the authenticated genesis archive and its continuation. Values
 * exposed to Python are borrowed only during a synchronous callback. */
#include "execute_internal.h"
#include <stdio.h>

/* The Python driver verifies the pinned class identities before passing
 * any image here. Unused slots are NULL, including on the original run. */
typedef struct {
    Felt hashes[3];
    CvmClass *images[3];
} GenesisClasses;

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    const GenesisClasses *classes = ctx;
    size_t i;
    for (i = 0; i < 3; ++i) {
        if (classes->images[i] && BF_EQ(hash,classes->hashes+i)) {
            memset(out,0,sizeof *out);
            out->image = classes->images[i];
            return 1;
        }
    }
    return 0;
}

BfExecutor *genesis_block_cached(CvmEngine *engine, BfState *state, GenesisClasses *classes,
                          unsigned long height, unsigned long timestamp, int direct,
                          BfScratch *scratch)
{
    BfExecutor *e;
    BfLimits limits;
    BfBlock block;
    memset(&block,0,sizeof block);
    block.chain_id.limb[0] = 0x534e5f4d41494eUL;
    block.number = height;
    block.timestamp = timestamp;
    /* Genesis has no version in its header. The rules of 0.14.4 stand in for its
     * own, which no table has, and the harness compares nothing that they decide. */
    strcpy(block.version,"0.14.4");
    bf_limits(&limits);
    e = bf_create_cached(BF_ABI_VERSION,engine,state,resolve,classes,&block,&limits,scratch);
    /* The control keeps VM tables enabled but bypasses them for transaction
     * hashing and address derivation in this harness. */
    if (e && direct) e->cache.engine = NULL;
    return e;
}

BfExecutor *genesis_block(CvmEngine *engine, BfState *state, GenesisClasses *classes,
                          unsigned long height, unsigned long timestamp, int direct)
{
    return genesis_block_cached(engine,state,classes,height,timestamp,direct,NULL);
}

typedef void (*Trace)(size_t parent, const Felt *address, const Felt *caller,
                      const Felt *args, size_t count, const Felt *result, size_t length);
typedef void (*Message)(const Felt *from, const Felt *to, const Felt *data, size_t count);

/* Input words are hash, salt or address, class or selector, calldata
 * and signature. No receipt address, message or storage value is an input. */
int genesis_transaction(BfExecutor *e, int deploy, const Felt *words, size_t n,
                        size_t signature_count,
                        Trace trace, Message message, size_t *steps)
{
    BfInput in;
    BfTx *tx;
    BfReceipt r;
    const BfFailure *failure;
    const CvmCall *vm;
    const BfCall *call;
    BfClass known;
    const BfMessage *m;
    size_t i;
    if (n < 3 || signature_count > n-3) return 0;
    memset(&in,0,sizeof in);
    tx = &in.tx;
    tx->calldata = words+3;
    tx->calldata_len = n-3-signature_count;
    if (signature_count) tx->signature = words+n-signature_count;
    tx->signature_len = signature_count;
    if (deploy) {
        tx->kind = BF_DEPLOY;
        tx->salt = words[1];
        tx->class_hash = words[2];
        if (!bf_cached_address(&e->cache,&tx->sender,&bf_zero,&tx->salt,&tx->class_hash,
                               tx->calldata,tx->calldata_len)) return 0;
    } else {
        tx->kind = BF_INVOKE;
        tx->sender = words[1];
        tx->selector = words[2];
    }
    if (bf_replay(e,&in,words,&r) != BF_INCLUDED) {
        failure = bf_failure(e);
        fprintf(stderr,"status %d phase %d reason %d pc %lu %s\n",r.status,r.phase,
                failure ? (int)failure->detail.reason : 0,
                failure ? failure->detail.pc : 0UL,
                failure && failure->text ? failure->text : "");
        return 0;
    }
    if (!BF_EQ(&r.hash,words) || !BF_ZERO(&r.bill.fee) || r.bill.gas.l1 || r.bill.gas.l2 ||
        r.bill.gas.data || r.nevents || !r.ncalls) return 0;
    for (i = 0; i < r.ncalls; ++i) {
        call = r.calls+i;
        /* This profile has only one VM request per transaction. The VM
         * still owns its calldata until another transaction starts. */
        vm = cvm_call_at(e->worker,i);
        if (!vm || call->failed || !resolve(e->ctx,&call->class_hash,&known)) return 0;
        trace(call->parent,&call->contract,&call->caller,vm->args,vm->count,
              call->result,call->count);
    }
    for (i = 0; i < r.nmessages; ++i) {
        m = r.messages+i;
        message(&m->from,&m->to,m->payload,m->count);
    }
    *steps = r.steps;
    return 1;
}
