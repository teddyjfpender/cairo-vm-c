/* Reuse the per-transaction fixture and trace encoder. The full benchmark
 * runs the public candidate API with an immutable, in-memory parent. */
#include "../driver.c"
#include "candidate.h"

typedef struct {
    Classes classes;
    BfVmUsage costs[2];
    Felt sender_key;
    int trace;
} Parent;

static int read_parent(void *ctx, BfSpace space, const Felt *a, const Felt *key, Felt *value)
{
    Parent *p = ctx;
    *value = num(0);
    if (a->limb[1] || a->limb[2] || a->limb[3]) return 1;
    if (space == BF_CLASS_HASH) {
        if (a->limb[0] == 0x100) *value = num(0x1111);
        if (a->limb[0] == 0x400) *value = num(0x2222);
    } else if (space == BF_STORAGE && a->limb[0] == 0x400 &&
               !memcmp(key,&p->sender_key,sizeof *key)) {
        *value = num(INITIAL);
    }
    return 1;
}

static int read_class(void *ctx, const Felt *hash, BfClass *cl)
{
    Parent *p = ctx;
    if (!resolve(&p->classes,hash,cl)) return 0;
    cl->hash_resources = p->costs[hash->limb[0] == 0x2222];
    return 1;
}

static void receipt(void *ctx, size_t index, const BfReceipt *r)
{
    int reverted = index%4 == 3;
    assert(r->status == (reverted ? BF_REVERTED : BF_INCLUDED));
    assert(!(r->bill.fee.limb[1] | r->bill.fee.limb[2] | r->bill.fee.limb[3]));
    assert(!r->nmessages && r->nevents == (reverted ? 1U : 2U));
    if (((Parent *)ctx)->trace) dump(index,r);
}

static int leaf(Parent *p, int section, BfSpace space, const Felt *address,
                const Felt *key, const Felt *value)
{
    char a[FELT_HEX_SIZE], k[FELT_HEX_SIZE], v[FELT_HEX_SIZE];
    if (!p->trace) return 1;
    felt_hex(a,address);
    if (key) felt_hex(k,key);
    else strcpy(k,"0x0");
    felt_hex(v,value);
    printf("leaf %d %d %s %s %s\n",section,space,a,k,v);
    return 1;
}

#define VISITOR(name,section) \
    static int name(void *ctx, BfSpace space, const Felt *address, const Felt *key, \
                    const Felt *before, const Felt *after) \
    { \
        (void)before; \
        return leaf(ctx,section,space,address,key,after); \
    }

VISITOR(canonical,0)
VISITOR(compressed,1)
VISITOR(initial,2)

int bf_full(const CvmEngine *engine, const CvmClass *account, const CvmClass *token,
            const unsigned long costs[6], size_t count, size_t rounds)
{
    Parent parent;
    BfHost host;
    BfBlock block;
    BfSummary summary;
    BfBouncerWeights w;
    BfInput *inputs;
    BfStatus status;
    Felt args[2][6], keys[3], old = num(1);
    size_t i;
    unsigned long start, ns;
    assert(count && count <= 600 && rounds <= 10000);
    inputs = prepare(&block,args,keys,count);
    memset(&parent,0,sizeof parent);
    parent.classes.account = account;
    parent.classes.token = token;
    parent.sender_key = keys[0];
    for (i = 0; i < 2; ++i) {
        parent.costs[i].steps = costs[3*i];
        parent.costs[i].builtins[CVM_RANGE128] = costs[3*i+1];
        parent.costs[i].blake = costs[3*i+2];
    }
    memset(&host,0,sizeof host);
    host.context = &parent;
    host.read = read_parent;
    host.resolve = read_class;
    host.receipt = receipt;
    host.diff = canonical;
    host.compressed = compressed;
    host.os_reads = initial;
    for (i = 0; i <= rounds; ++i) {
        parent.trace = !i;
        start = now();
        status = bf_run_candidate(engine,&host,&block,&old,NULL,inputs,count,&summary);
        ns = now()-start;
        if (status != BF_INCLUDED) {
            fprintf(stderr,"candidate status %d at %lu\n",status,(unsigned long)summary.index);
            free(inputs);
            return 1;
        }
        assert(summary.index == count && summary.weights.n_txs == count);
        if (!i) {
            w = summary.weights;
            printf("weight %lu %lu %lu %lu %lu %lu %lu %lu\n",
                   w.l1_gas,w.message_segment_length,w.n_events,w.state_diff_size,
                   w.sierra_gas,w.n_txs,w.proving_gas,w.receipt_l2_gas);
        } else printf("ns %lu\n",ns);
    }
    free(inputs);
    return 0;
}
