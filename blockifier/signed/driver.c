/* Signed V3 state transitions through the public executor API. */
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include "blockifier.h"
#include "vectors.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INITIAL 1000000000000000UL
#define REQUIRE(expr) do { if (!(expr)) { \
    fprintf(stderr, "signed/driver.c:%d failed %s\n", __LINE__, #expr); \
    exit(EXIT_FAILURE); \
} } while (0)

typedef struct {
    const CvmClass *account, *token;
    BfExecutor *e;
    BfState *state;
    BfBlock b;
    Felt sender, recipient, account_hash, token_hash;
    Felt owner, owner_key, keys[3], event;
    unsigned long fees;
    int json;
    const char *version;
} Ledger;

static Felt num(unsigned long n)
{
    Felt f = {{0,0,0,0}};
    f.limb[0] = n;
    return f;
}

static int same(Felt a, Felt b)
{
    return memcmp(a.limb,b.limb,sizeof a.limb) == 0;
}

static Felt hex(const char *s)
{
    Felt f;
    REQUIRE(felt_parse(&f,s));
    return f;
}

static int resolve(void *ctx, const Felt *hash, BfClass *cl)
{
    Ledger *l;
    l = ctx;
    memset(cl,0,sizeof *cl);
    if (same(*hash,l->account_hash)) cl->image = l->account;
    if (same(*hash,l->token_hash)) cl->image = l->token;
    cl->sierra = 1;
    return cl->image != NULL;
}

static void init(Ledger *l, const CvmEngine *engine)
{
    BfLimits limits;
    Felt one, funding, derived, salt, zero;
    one = num(1);
    zero = num(0);
    l->b.strk = num(0x400);
    l->b.eth = num(0x500);
    l->b.sequencer = num(0x300);
    l->b.number = 10000;
    l->b.timestamp = 1700000000;
    l->b.blob = 1;
    l->b.chain_id = hex(CHAIN);
    l->b.strk_prices.l1 = l->b.strk_prices.l2 = l->b.strk_prices.data = one;
    l->b.eth_prices = l->b.strk_prices;
    REQUIRE(!l->version || strlen(l->version) < sizeof l->b.version);
    strcpy(l->b.version,l->version ? l->version : "0.14.4");
    l->sender = hex(SENDER);
    l->recipient = num(0x200);
    l->account_hash = hex(ACCOUNT_HASH);
    l->token_hash = hex(TOKEN_HASH);
    l->owner = hex(PUBLIC_KEY);
    salt = num(42);
    REQUIRE(bf_contract_address(&derived,&zero,&salt,&l->account_hash,&l->owner,1));
    REQUIRE(same(derived,l->sender));
    REQUIRE(bf_selector(&l->owner_key,"public_key"));
    REQUIRE(bf_selector(&l->event,"Transfer"));
    REQUIRE(bf_balance_key(l->keys,&l->sender));
    REQUIRE(bf_balance_key(l->keys+1,&l->recipient));
    REQUIRE(bf_balance_key(l->keys+2,&l->b.sequencer));
    funding = num(INITIAL);
    l->state = bf_state_create(NULL,NULL);
    REQUIRE(l->state);
    REQUIRE(bf_state_seed(l->state,BF_DECLARED,&l->account_hash,NULL,&one));
    REQUIRE(bf_state_seed(l->state,BF_DECLARED,&l->token_hash,NULL,&one));
    REQUIRE(bf_state_seed(l->state,BF_CLASS_HASH,&l->b.strk,NULL,&l->token_hash));
    REQUIRE(bf_state_seed(l->state,BF_STORAGE,&l->b.strk,l->keys,&funding));
    bf_limits(&limits);
    if (l->version)
        l->e = bf_create_replay(BF_ABI_VERSION,engine,l->state,resolve,l,&l->b,&limits);
    else l->e = bf_create(BF_ABI_VERSION,engine,l->state,resolve,l,&l->b,&limits);
    REQUIRE(l->e);
}

static Felt read_state(Ledger *l, BfSpace space, Felt address, const Felt *key)
{
    Felt value;
    REQUIRE(bf_state_get(l->state,space,&address,key,&value));
    return value;
}

/* Exhaust the block diff, checking every nonzero entry via its public key
 * and the exact total number of modified leaves. No writes are permitted
 * for rejected attempts or for a failed candidate batch. */
static void snapshot(Ledger *l, size_t nonce, unsigned long paid)
{
    BfCounts diff;
    BfWeight weight;
    Felt one, high;
    unsigned long balances[3];
    size_t i;
    REQUIRE(!bf_state_depth(l->state));
    REQUIRE(bf_state_counts(l->state,0,&diff));
    REQUIRE(!diff.compiled_updates && !diff.declared);
    REQUIRE(diff.class_updates == (nonce != 0));
    REQUIRE(diff.nonce_updates == (nonce != 0));
    REQUIRE(diff.storage_updates == (nonce ? (paid ? 4U : 3U) : 0U));
    REQUIRE(same(read_state(l,BF_CLASS_HASH,l->sender,NULL),nonce ? l->account_hash : num(0)));
    REQUIRE(same(read_state(l,BF_NONCE,l->sender,NULL),num(nonce)));
    REQUIRE(same(read_state(l,BF_STORAGE,l->sender,&l->owner_key),nonce ? l->owner : num(0)));
    one = num(1);
    balances[0] = INITIAL - paid - l->fees;
    balances[1] = paid;
    balances[2] = l->fees;
    for (i = 0; i < 3; ++i) {
        REQUIRE(same(read_state(l,BF_STORAGE,l->b.strk,l->keys+i),num(balances[i])));
        felt_add(&high,l->keys+i,&one);
        REQUIRE(same(read_state(l,BF_STORAGE,l->b.strk,&high),num(0)));
    }
    weight = bf_weight(l->e);
    REQUIRE(weight.transactions == nonce);
    REQUIRE(weight.events == nonce + (paid != 0));
    if (l->json && nonce == 3)
        printf("{\"nonce\":3,\"balances\":[%lu,%lu,%lu]}\n",balances[0],balances[1],balances[2]);
}

static void event(Ledger *l, const BfEvent *ev, Felt to, Felt amount)
{
    REQUIRE(same(ev->contract,l->b.strk));
    REQUIRE(ev->nkeys == 1 && same(ev->keys[0],l->event));
    REQUIRE(ev->ndata == 4 && same(ev->data[0],l->sender) && same(ev->data[1],to));
    REQUIRE(same(ev->data[2],amount) && same(ev->data[3],num(0)));
}

static void print_words(const Felt *p, size_t n)
{
    char s[FELT_HEX_SIZE];
    size_t i;
    putchar('[');
    for (i = 0; i < n; ++i) {
        felt_hex(s,p+i);
        printf("%s\"%s\"",i ? "," : "",s);
    }
    putchar(']');
}

static void dump(unsigned long index, const BfReceipt *r)
{
    char hash[FELT_HEX_SIZE];
    size_t i;
    const BfEvent *ev;
    BfGas gas = r->bill.gas, da = r->bill.da;
    felt_hex(hash,&r->hash);
    printf("{\"tx\":%lu,\"hash\":\"%s\",\"reverted\":%s,\"fee\":%lu,",
           index,hash,r->status == BF_REVERTED ? "true" : "false",r->bill.fee.limb[0]);
    printf("\"gas\":[%lu,%lu,%lu],\"da\":[%lu,%lu,%lu],\"events\":[",
           gas.l1,gas.l2,gas.data,da.l1,da.l2,da.data);
    for (i = 0; i < r->nevents; ++i) {
        ev = r->events+i;
        felt_hex(hash,&ev->contract);
        printf("%s[\"%s\",",i ? "," : "",hash);
        print_words(ev->keys,ev->nkeys);
        putchar(',');
        print_words(ev->data,ev->ndata);
        putchar(']');
    }
    puts("]}");
}

static void run(Ledger *l, BfInput *in, BfStatus expected, BfPhase phase, const char *hash)
{
    BfReceipt r;
    BfStatus s;
    unsigned long fee, index;
    const BfCall *validation;
    Felt h;
    h = hex(hash);
    s = l->version ? bf_replay(l->e,in,&h,&r) : bf_execute(l->e,in,BF_CANDIDATE,&r);
    if (s != expected || r.phase != phase)
        fprintf(stderr,"signed status=%d phase=%d fee=%d VM=%d steps=%lu syscalls=%lu\n",
                s,r.phase,r.fee_status,r.vm_error,(unsigned long)r.steps,(unsigned long)r.syscalls);
    REQUIRE(s == expected && r.status == expected && r.phase == phase && !r.vm_error);
    REQUIRE(same(r.hash,hex(hash)) && !r.nmessages);
    if (s == BF_REJECTED) {
        REQUIRE(!r.ncalls && !r.nevents && same(r.bill.fee,num(0)));
        REQUIRE(phase == BF_NONCE_CHECK ? !r.steps : (r.steps && r.syscalls));
        return;
    }
    index = in->tx.nonce.limb[0];
    fee = r.bill.fee.limb[0];
    REQUIRE(same(r.bill.fee,num(fee)) && fee && fee < INITIAL - l->fees);
    REQUIRE(r.steps && r.syscalls);
    REQUIRE(r.ncalls == (index == 0 ? 3U : index == 1 ? 4U : 5U));
    REQUIRE(r.nevents == (index == 1 ? 2U : 1U));
    if (!index)
        REQUIRE(r.calls[0].phase == BF_CONSTRUCT && !r.calls[0].failed);
    validation = r.calls + (index ? 0 : 1);
    REQUIRE(validation->phase == BF_VALIDATE && !validation->failed && validation->steps);
    REQUIRE(validation->count == 1 && same(validation->result[0],hex("0x56414c4944")));
    if (index == 1)
        event(l,r.events,l->recipient,num(7));
    if (index == 2) {
        /* First child executed successfully, second child failed. Both
         * execute-phase effects must disappear before charging the fee. */
        REQUIRE(r.calls[1].failed && !r.calls[2].failed && r.calls[3].failed);
        if (r.calls[1].sierra) REQUIRE(r.usage.reverted_sierra);
        else REQUIRE(r.usage.reverted_steps);
    }
    REQUIRE(r.calls[r.ncalls-1].phase == BF_TRANSFER && !r.calls[r.ncalls-1].failed);
    event(l,r.events+r.nevents-1,l->b.sequencer,r.bill.fee);
    l->fees += fee;
    if (l->json) dump(index,&r);
}

static void prepare(Ledger *l, BfInput *in, Felt *signature,
                    unsigned long nonce, const Felt *args, size_t count)
{
    BfTx *t;
    memset(in,0,sizeof *in);
    t = &in->tx;
    t->kind = nonce ? BF_INVOKE : BF_DEPLOY_ACCOUNT;
    t->version = 3;
    t->nonce = num(nonce);
    t->sender = l->sender;
    if (!nonce) {
        t->class_hash = l->account_hash;
        t->salt = num(42);
    }
    t->calldata = args;
    t->calldata_len = count;
    t->signature = signature;
    t->signature_len = 2;
    t->bounds.l1 = t->bounds.data = 100000;
    t->bounds.l2 = 100000000;
    t->max_prices = l->b.strk_prices;
}

static unsigned long now(void)
{
    struct timespec t;
    REQUIRE(!clock_gettime(CLOCK_MONOTONIC,&t));
    return (unsigned long)t.tv_sec*1000000000UL+(unsigned long)t.tv_nsec;
}

/* The control cases in bf_signed_test are deliberately outside this clock.
 * Each measured ledger starts with funds and no deployed account. */
static void measure(Ledger *l, const CvmEngine *engine, BfInput *inputs, unsigned long rounds)
{
    BfReceipt receipt;
    BfStatus status;
    unsigned long start, ns, round, expected;
    size_t i;
    expected = l->fees;
    l->json = 0;
    for (round = 1; round <= rounds; ++round) {
        l->fees = 0;
        init(l,engine);
        start = now();
        for (i = 0; i < 3; ++i) {
            status = bf_execute(l->e,inputs+i,BF_CANDIDATE,&receipt);
            REQUIRE(status == (i == 2 ? BF_REVERTED : BF_INCLUDED));
            l->fees += receipt.bill.fee.limb[0];
        }
        ns = now()-start;
        REQUIRE(l->fees == expected);
        snapshot(l,3,7);
        bf_destroy(l->e);
        bf_state_destroy(l->state);
        printf("{\"round\":%lu,\"ns\":%lu}\n",round,ns);
    }
}

int bf_signed_test(const CvmEngine *engine, const CvmClass *account, const CvmClass *token,
                   int json, unsigned long rounds, const char *version)
{
    Ledger ledger;
    BfReceipt r;
    Felt selector;
    BfInput inputs[3];
    Felt signatures[6], payment[7], multi[13], one;
    size_t failed;
    memset(&ledger,0,sizeof ledger);
    ledger.account = account;
    ledger.token = token;
    ledger.json = json;
    ledger.version = version;
    init(&ledger,engine);
    one = num(1);
    signatures[0] = hex(DEPLOY_R);
    signatures[1] = hex(DEPLOY_S);
    signatures[2] = hex(PAY_R);
    signatures[3] = hex(PAY_S);
    signatures[4] = hex(REVERT_R);
    signatures[5] = hex(REVERT_S);
    payment[0] = one;
    payment[1] = ledger.b.strk;
    REQUIRE(bf_selector(payment+2,"transfer"));
    payment[3] = num(3);
    payment[4] = ledger.recipient;
    payment[5] = num(7);
    payment[6] = num(0);
    multi[0] = num(2);
    memcpy(multi+1,payment+1,6*sizeof(Felt));
    memcpy(multi+7,payment+1,6*sizeof(Felt));
    multi[5] = num(13);
    multi[11] = num(INITIAL+1);
    prepare(&ledger,inputs,signatures,0,&ledger.owner,1);
    prepare(&ledger,inputs+1,signatures+2,1,payment,7);
    prepare(&ledger,inputs+2,signatures+4,2,multi,13);

    if (version) {
        /* No path from a replay-only schedule to unauthenticated execution. */
        REQUIRE(!rounds);
        REQUIRE(bf_execute(ledger.e,inputs,BF_CANDIDATE,&r) == BF_UNSUPPORTED);
        REQUIRE(bf_execute(ledger.e,inputs,BF_REPLAY,&r) == BF_UNSUPPORTED);
        REQUIRE(bf_replay(ledger.e,inputs,&one,&r) == BF_REJECTED);
        snapshot(&ledger,0,0);
        run(&ledger,inputs,BF_INCLUDED,BF_CAPACITY,DEPLOY_HASH);
        snapshot(&ledger,1,0);
        run(&ledger,inputs+1,BF_INCLUDED,BF_CAPACITY,PAY_HASH);
        snapshot(&ledger,2,7);
        run(&ledger,inputs+2,BF_REVERTED,BF_CAPACITY,REVERT_HASH);
        snapshot(&ledger,3,7);
        bf_destroy(ledger.e);
        bf_state_destroy(ledger.state);
        return 0;
    }

    /* A rejected deploy must also undo the successful constructor. */
    felt_add(signatures+1,signatures+1,&one);
    run(&ledger,inputs,BF_REJECTED,BF_VALIDATE,DEPLOY_HASH);
    snapshot(&ledger,0,0);
    signatures[1] = hex(DEPLOY_S);
    /* Roll back an entire candidate after its second envelope fails. */
    felt_add(signatures+3,signatures+3,&one);
    REQUIRE(bf_candidate(ledger.e,inputs,2,NULL,NULL,&failed) == BF_REJECTED);
    REQUIRE(failed == 1);
    snapshot(&ledger,0,0);
    run(&ledger,inputs,BF_INCLUDED,BF_CAPACITY,DEPLOY_HASH);
    snapshot(&ledger,1,0);

    /* The gas bounds, nonce, balances and account are valid for all three
     * attempts. A changed signature and changed calldata fail in Cairo. */
    REQUIRE(bf_execute(ledger.e,inputs+1,BF_PREFLIGHT,&r) == BF_REJECTED);
    run(&ledger,inputs+1,BF_REJECTED,BF_VALIDATE,PAY_HASH);
    snapshot(&ledger,1,0);
    signatures[3] = hex(PAY_S);
    payment[5] = num(8);
    run(&ledger,inputs+1,BF_REJECTED,BF_VALIDATE,CHANGED_HASH);
    snapshot(&ledger,1,0);
    payment[5] = num(7);
    REQUIRE(bf_execute(ledger.e,inputs+1,BF_PREFLIGHT,&r) == BF_INCLUDED);
    REQUIRE(r.ncalls == 1 && r.calls->phase == BF_VALIDATE && !r.nevents);
    snapshot(&ledger,1,0);
    run(&ledger,inputs+1,BF_INCLUDED,BF_CAPACITY,PAY_HASH);
    snapshot(&ledger,2,7);
    run(&ledger,inputs+1,BF_REJECTED,BF_NONCE_CHECK,PAY_HASH);
    snapshot(&ledger,2,7);
    run(&ledger,inputs+2,BF_REVERTED,BF_CAPACITY,REVERT_HASH);
    REQUIRE(bf_selector(&selector,"balance_of"));
    REQUIRE(bf_view(ledger.e,&ledger.b.strk,&selector,&ledger.recipient,1,&r) == BF_INCLUDED);
    REQUIRE(r.ncalls && r.calls->count == 2 && same(r.calls->result[0],num(7)));
    REQUIRE(same(r.calls->result[1],num(0)));
    snapshot(&ledger,3,7);
    bf_destroy(ledger.e);
    bf_state_destroy(ledger.state);
    measure(&ledger,engine,inputs,rounds);
    return 0;
}
