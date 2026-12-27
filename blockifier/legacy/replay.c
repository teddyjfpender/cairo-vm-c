/* Test bridge for the authenticated, single-class genesis archive. Values
 * exposed to Python are borrowed only during a synchronous callback. */
#include "execute_internal.h"
#include <stdio.h>

static const Felt genesis_class = {{
    0x842bf3f52378f9f8UL, 0x746649b9aee7e0dUL, 0xce552f2b0fe81a88UL, 0x10455c752b86932UL
}};

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    if (!BF_EQ(hash,&genesis_class)) return 0;
    memset(out,0,sizeof *out);
    out->image = ctx;
    return 1;
}

BfExecutor *genesis_block(CvmEngine *engine, BfState *state, CvmClass *image,
                          unsigned long height, unsigned long timestamp, int direct)
{
    BfExecutor *e;
    BfLimits limits;
    BfBlock block;
    memset(&block,0,sizeof block);
    block.chain_id.limb[0] = 0x534e5f4d41494eUL;
    block.number = height;
    block.timestamp = timestamp;
    bf_limits(&limits);
    e = bf_create(BF_ABI_VERSION,engine,state,resolve,image,&block,&limits);
    /* The control keeps VM tables enabled but bypasses them for transaction
     * hashing and address derivation in this harness. */
    if (e && direct) e->cache.engine = NULL;
    return e;
}

typedef void (*Trace)(size_t parent, const Felt *address, const Felt *caller,
                      const Felt *args, size_t count, const Felt *result, size_t length);
typedef void (*Message)(const Felt *from, const Felt *to, const Felt *data, size_t count);

/* Input words are hash, salt or address, class or selector, then calldata.
 * No receipt addresses, observed messages or storage values are inputs. */
int genesis_transaction(BfExecutor *e, int deploy, const Felt *words, size_t n,
                        Trace trace, Message message, size_t *steps)
{
    BfInput in;
    BfTx *tx;
    BfReceipt r;
    const BfFailure *failure;
    const CvmCall *vm;
    const BfCall *call;
    const BfMessage *m;
    size_t i;
    if (n < 3) return 0;
    memset(&in,0,sizeof in);
    tx = &in.tx;
    tx->calldata = words+3;
    tx->calldata_len = n-3;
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
        if (!vm || call->failed || !BF_EQ(&call->class_hash,&genesis_class)) return 0;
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
