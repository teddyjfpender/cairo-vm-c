/* Timing includes transaction hash, validation, all calls, fee calculation
 * and transfer and committing state. CASM preparation and formatting are
 * outside the clock on both sides of this comparison. */
#define _POSIX_C_SOURCE 200809L
#include "blockifier.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define INITIAL 1000000000000000UL
typedef struct { const CvmClass *account, *token; } Classes;

static int resolve(void *ctx, const Felt *hash, BfClass *cl)
{
    Classes *c = ctx;
    memset(cl,0,sizeof *cl);
    cl->sierra = 1;
    if (hash->limb[1] || hash->limb[2] || hash->limb[3]) return 0;
    if (hash->limb[0] == 0x1111) cl->image = c->account;
    else if (hash->limb[0] == 0x2222) cl->image = c->token;
    return cl->image != NULL;
}

static Felt num(unsigned long n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

static void dump_words(const Felt *p, size_t n)
{
    size_t i;
    char hex[FELT_HEX_SIZE];
    printf("[");
    for (i = 0; i < n; ++i) {
        felt_hex(hex,p+i);
        printf("%s\"%s\"",i ? "," : "",hex);
    }
    printf("]");
}

static void dump(size_t index, const BfReceipt *r)
{
    char hex[FELT_HEX_SIZE];
    size_t i;
    const BfEvent *event;
    BfGas g = r->bill.gas, d = r->bill.da;
    felt_hex(hex,&r->hash);
    printf("{\"tx\":%lu,\"hash\":\"%s\",\"reverted\":%s,\"fee\":%lu,",
           (unsigned long)index,hex,r->status == BF_REVERTED ? "true" : "false",r->bill.fee.limb[0]);
    printf("\"gas\":[%lu,%lu,%lu],\"da\":[%lu,%lu,%lu],\"events\":[",
           g.l1,g.l2,g.data,d.l1,d.l2,d.data);
    for (i = 0; i < r->nevents; ++i) {
        event = r->events+i;
        felt_hex(hex,&event->contract);
        printf("%s[\"%s\",",i ? "," : "",hex);
        dump_words(event->keys,event->nkeys);
        printf(",");
        dump_words(event->data,event->ndata);
        printf("]");
    }
    puts("]}");
}

static unsigned long now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) abort();
    return (unsigned long)t.tv_sec*1000000000UL+(unsigned long)t.tv_nsec;
}

static BfInput *prepare(BfBlock *block, Felt args[2][6], Felt keys[3], size_t count)
{
    BfBlock b;
    BfInput *inputs;
    BfTx *t;
    Felt one, a;
    size_t i;
    memset(&b,0,sizeof b);
    b.strk = num(0x400);
    b.eth = num(0x500);
    b.sequencer = num(0x300);
    b.chain_id = num(0x534e5f4d41494eUL);
    b.number = 10000;
    b.timestamp = 1700000000;
    b.blob = 1;
    strcpy(b.version,"0.14.4");
    one = num(1);
    b.strk_prices.l1 = b.strk_prices.l2 = b.strk_prices.data = one;
    b.eth_prices = b.strk_prices;
    assert(count && count <= 100000);
    inputs = calloc(count,sizeof *inputs);
    assert(inputs);
    for (i = 0; i < 3; ++i) {
        a = num(0x100*(i+1));
        assert(bf_balance_key(keys+i,&a));
    }
    args[0][0] = b.strk;
    assert(bf_selector(&args[0][1],"transfer"));
    args[0][2] = num(3);
    args[0][3] = num(0x200);
    args[0][4] = num(7);
    args[0][5] = num(0);
    memcpy(args[1],args[0],sizeof args[0]);
    args[1][4] = num(INITIAL+1);
    if (getenv("BF_TEST_UNDEPLOYED")) args[1][0] = num(0x777);
    for (i = 0; i < count; ++i) {
        t = &inputs[i].tx;
        t->kind = BF_INVOKE;
        t->version = 3;
        t->sender = num(0x100);
        t->nonce = num(i);
        t->calldata = args[i%4 == 3];
        t->calldata_len = 6;
        t->bounds.l1 = t->bounds.data = 100000;
        t->bounds.l2 = 100000000;
        t->max_prices = b.strk_prices;
    }
    *block = b;
    return inputs;
}

int bf_compare(const CvmEngine *engine, const CvmClass *account, const CvmClass *token,
               size_t count, size_t rounds)
{
    BfLimits limits;
    BfBlock b;
    Classes classes;
    BfReceipt r;
    BfState *state;
    BfExecutor *e;
    BfInput *inputs;
    BfCounts diff;
    BfStatus s;
    Felt args[2][6], keys[3], a, value, nonce, high, one, balances[3];
    size_t i, j;
    unsigned long start, ns, fees;
    classes.account = account;
    classes.token = token;
    bf_limits(&limits);
    one = num(1);
    inputs = prepare(&b,args,keys,count);
    a = inputs[0].tx.sender;
    for (j = 0; j <= rounds; ++j) {
        state = bf_state_create(NULL,NULL);
        assert(state);
        value = num(0x1111);
        assert(bf_state_seed(state,BF_CLASS_HASH,&a,NULL,&value));
        value = num(0x2222);
        assert(bf_state_seed(state,BF_CLASS_HASH,&b.strk,NULL,&value));
        value = num(INITIAL);
        assert(bf_state_seed(state,BF_STORAGE,&b.strk,keys,&value));
        e = bf_create(BF_ABI_VERSION,engine,state,resolve,&classes,&b,&limits);
        assert(e);
        fees = 0;
        start = now();
        for (i = 0; i < count; ++i) {
            s = bf_execute(e,inputs+i,BF_CANDIDATE,&r);
            if (s != (i%4 == 3 ? BF_REVERTED : BF_INCLUDED)) {
                fprintf(stderr,"tx %lu status %d phase %d fee %d VM %d steps %lu syscalls %lu\n",
                        (unsigned long)i,s,r.phase,r.fee_status,r.vm_error,
                        (unsigned long)r.steps,(unsigned long)r.syscalls);
                bf_destroy(e);
                bf_state_destroy(state);
                free(inputs);
                return 1;
            }
            assert(!r.bill.fee.limb[1] && !r.nmessages && r.nevents == (i%4 == 3 ? 1U : 2U));
            fees += r.bill.fee.limb[0];
            if (!j) dump(i,&r);
        }
        ns = now()-start;
        assert(bf_state_get(state,BF_NONCE,&a,NULL,&nonce));
        assert(nonce.limb[0] == count);
        for (i = 0; i < 3; ++i) {
            assert(bf_state_get(state,BF_STORAGE,&b.strk,keys+i,balances+i));
            felt_add(&high,keys+i,&one);
            assert(bf_state_get(state,BF_STORAGE,&b.strk,&high,&value));
            assert(!(value.limb[0] | value.limb[1] | value.limb[2] | value.limb[3] |
                     balances[i].limb[1] | balances[i].limb[2] | balances[i].limb[3]));
        }
        assert(balances[1].limb[0] == 7*(count-count/4) && balances[2].limb[0] == fees);
        assert(balances[0].limb[0]+balances[1].limb[0]+fees == INITIAL);
        assert(bf_state_counts(state,0,&diff));
        assert(diff.storage_updates == 3 && diff.nonce_updates == 1 &&
               !diff.class_updates && !diff.compiled_updates && !diff.declared);
        if (!j) printf("{\"nonce\":%lu,\"balances\":[%lu,%lu,%lu]}\n",
                       nonce.limb[0],balances[0].limb[0],balances[1].limb[0],fees);
        else printf("{\"round\":%lu,\"ns\":%lu}\n",(unsigned long)j,ns);
        bf_destroy(e);
        bf_state_destroy(state);
    }
    free(inputs);
    return 0;
}
