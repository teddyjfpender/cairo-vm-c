/* Deterministic CASM frames. The execute body from tests/frame.c writes,
 * reads and emits. Validation returns the first calldata word. The token
 * stub echoes the transfer, real balance conservation is tested separately
 * in oracle/ against the upstream ERC20 contract. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "blockifier.h"

static const CvmWord code[] = {
    0x480680017fff8000UL, 0,       /* StorageWrite */
    0x400280007ffb7fffUL,          /* system[0] = [ap-1] */
    0x400380017ffb7ffaUL,          /* system[1] = [fp-6] (gas) */
    0x480680017fff8000UL, 0,       /* domain */
    0x400280027ffb7fffUL,
    0x480280007ffc8000UL,          /* calldata[0] = key */
    0x400280037ffb7fffUL,
    0x480280017ffc8000UL,          /* calldata[1] = value */
    0x400280047ffb7fffUL,
    0x480680017fff8000UL, 0,       /* PC 11, StorageRead */
    0x400280077ffb7fffUL,
    0x480280057ffb8000UL,          /* prior response gas */
    0x400280087ffb7fffUL,
    0x480680017fff8000UL, 0,
    0x400280097ffb7fffUL,
    0x480280007ffc8000UL,
    0x4002800a7ffb7fffUL,
    0x480680017fff8000UL, 0,       /* PC 21, EmitEvent */
    0x4002800e7ffb7fffUL,
    0x4802800b7ffb8000UL,
    0x4002800f7ffb7fffUL,
    0x400380107ffb7ffcUL,          /* keys = calldata */
    0x400380117ffb7ffdUL,
    0x482680017ffb8000UL, 13,      /* data = system[13..14] */
    0x400280127ffb7fffUL,
    0x482680017ffb8000UL, 14,
    0x400280137ffb7fffUL,
    0x480280147ffb8000UL,          /* PC 34, final gas */
    0x482680017ffb8000UL, 22,      /* final system pointer */
    0x480680017fff8000UL, 0,       /* success flag */
    0x482680017ffb8000UL, 13,      /* result span */
    0x482680017ffb8000UL, 14,
    0x208b7fff7fff7ffeUL
};

#define LENGTH (sizeof code / sizeof *code)

static const CvmWord echo[] = {
    0x480a7ffa7fff8000UL, 0x480a7ffb7fff8000UL,
    0x480680017fff8000UL, 0, 0x480a7ffc7fff8000UL,
    0x482680017ffc8000UL, 1, 0x208b7fff7fff7ffeUL
};
static const Felt valid = {{0x56414c4944UL,0,0,0}}, zero = {{0,0,0,0}}, one = {{1,0,0,0}};
static const Felt sender = {{42,0,0,0}}, token = {{43,0,0,0}}, hash = {{45,0,0,0}};
typedef struct {
    BfClass image;
    CvmClass *owned, *legacy;
    int fail;
} Registry;

static int resolve(void *ctx, const Felt *key, BfClass *out)
{
    Registry *registry = ctx;
    assert(!memcmp(key,&hash,sizeof hash) || !memcmp(key,&valid,sizeof valid));
    if (registry->fail) return 0;
    *out = registry->image;
    if (registry->legacy && !memcmp(key,&valid,sizeof valid)) {
        memset(out,0,sizeof *out);
        out->image = registry->legacy;
    }
    return 1;
}

static void install(CvmEngine *engine, Registry *reg, int panic, int transfer_fail)
{
    static const char *const names[] = {
        "__execute__", "__validate__", "__validate_deploy__", "__validate_declare__",
        "transfer", "handle"
    };
    size_t i, pcs[] = {11,21,34};
    CvmHint h[3];
    CvmEntry entries[6];
    Felt words[LENGTH+16];
    memset(reg,0,sizeof *reg);
    memset(words,0,sizeof words);
    memset(h,0,sizeof h);
    memset(entries,0,sizeof entries);
    for (i = 0; i < LENGTH; ++i) words[i].limb[0] = code[i];
    for (i = 0; i < 16; ++i) words[LENGTH+i].limb[0] = echo[i%8];
    words[38].limb[0] = panic;
    words[LENGTH+11].limb[0] = transfer_fail;
    assert(felt_parse(words+1,"0x53746f726167655772697465"));
    assert(felt_parse(words+12,"0x53746f7261676552656164"));
    assert(felt_parse(words+22,"0x456d69744576656e74"));
    for (i = 0; i < 3; ++i) {
        h[i].pc = pcs[i];
        h[i].kind = CVM_SYSCALL;
        h[i].args[0].kind = CVM_ADD_IMM;
        h[i].args[0].a.fp = 1;
        h[i].args[0].a.offset = -5;
        h[i].args[0].imm.limb[0] = 7*i;
    }
    for (i = 0; i < 6; ++i) {
        assert(bf_selector(&entries[i].selector,names[i]));
        entries[i].kind = i == 5 ? CVM_L1_HANDLER : CVM_EXTERNAL;
        entries[i].pc = i == 0 || i == 5 ? 0 : i == 4 ? LENGTH+8 : LENGTH;
    }
    assert(!cvm_class_compile(engine,words,LENGTH+16,h,3,entries,6,&reg->owned,NULL));
    reg->image.image = reg->owned;
    reg->image.sierra = 1;
    reg->image.compiled_hash = one;
    reg->image.code_bytes = sizeof words;
    assert(bf_casm_resources(words,LENGTH+16,entries,6,NULL,0,&reg->image.hash_resources,
                             &reg->image.migration_resources));
}

static int read_fault(void *ctx, BfSpace space, const Felt *addr, const Felt *key, Felt *out)
{
    (void)addr;
    if (*(int *)ctx && space == BF_STORAGE && !memcmp(&valid,key,sizeof valid)) return 0;
    *out = zero;
    return 1;
}

static void expect(BfState *state, BfSpace space, const Felt *a, const Felt *k,
                   const Felt *expected)
{
    Felt x;
    assert(bf_state_get(state,space,a,k,&x));
    assert(!memcmp(&x,expected,sizeof x));
}

static void fund(BfState *s, const Felt *account)
{
    Felt key, funds = {{2000000000,0,0,0}};
    assert(bf_balance_key(&key,account));
    assert(bf_state_seed(s,BF_STORAGE,&token,&key,&funds));
}

static void exercise(CvmEngine *engine, BfBlock *b, BfInput *in, int panic, int fee_fail)
{
    BfBouncerConfig cfg;
    BfLimits l;
    Registry reg;
    BfReceipt r;
    BfState *s;
    BfExecutor *e;
    BfInput batch[2], tx;
    Felt data[2], selector;
    size_t i;
    int fault = 0;
    install(engine,&reg,panic,fee_fail);
    bf_limits(&l);
    bf_bouncer_defaults(&cfg);
    cfg.capacity.n_txs = 1;
    l.bouncer = bf_bouncer_create(&cfg);
    assert(l.bouncer);
    s = bf_state_create(read_fault,&fault);
    assert(s && bf_state_seed(s,BF_CLASS_HASH,&sender,NULL,&hash));
    assert(bf_state_seed(s,BF_CLASS_HASH,&token,NULL,&hash));
    fund(s,&sender);
    e = bf_create(BF_ABI_VERSION,engine,s,resolve,&reg,b,&l);
    assert(e);
    tx = *in;
    tx.tx.nonce = one;
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED && r.phase == BF_NONCE_CHECK);
    assert(bf_failure(e) && bf_failure(e)->phase == BF_NONCE_CHECK &&
           bf_failure(e)->first_call == BF_ROOT && bf_failure(e)->status == CVM_RETURNED);
    assert(!strcmp(bf_failure(e)->text,"Invalid transaction nonce of contract at address "
        "0x000000000000000000000000000000000000000000000000000000000000002a. Account nonce: "
        "0x0000000000000000000000000000000000000000000000000000000000000000; got: "
        "0x0000000000000000000000000000000000000000000000000000000000000001."));
    tx.tx.nonce.limb[3] = 0x401;
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED);
    assert(bf_failure(e) && strstr(bf_failure(e)->text,"got: 0x0000000000000401"));
    tx = *in;
    tx.tx.bounds.l2 = 1;
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED && r.phase == BF_PRECHECK);
    assert(!bf_failure(e));
    tx = *in;
    data[0] = one;
    data[1] = zero;
    tx.tx.calldata = data;
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED && r.phase == BF_VALIDATE);
    assert(bf_failure(e) && bf_failure(e)->status == CVM_RETURNED);
    assert(bf_failure(e)->phase == BF_VALIDATE && !bf_failure(e)->first_call);
    assert(bf_failure(e)->text && !strcmp(bf_failure(e)->text,
           "The `validate` entry point should return `VALID`. Got Retdata([0x1])."));
    reg.fail = 1;
    assert(bf_execute(e,in,BF_CANDIDATE,&r) == BF_LOCAL);
    reg.fail = 0;
    fault = 1;
    assert(bf_execute(e,in,BF_CANDIDATE,&r) == BF_LOCAL && r.phase == BF_EXECUTE);
    fault = 0;
    assert(!bf_state_depth(s) && !bf_weight(e).transactions);
    assert(bf_selector(&selector,"__execute__"));
    assert(bf_view(e,&sender,&selector,NULL,1,&r) == BF_INVALID);
    assert(bf_view(e,&sender,&selector,in->tx.calldata,2,&r) ==
           (panic ? BF_REVERTED : BF_INCLUDED));
    assert(r.ncalls == 1 && r.calls[0].gas == 100000000UL);
    assert(r.calls[0].count == 1 && r.calls[0].result[0].limb[0] == 77);
    assert(!bf_state_depth(s) && !bf_weight(e).transactions);
    expect(s,BF_STORAGE,&sender,&valid,&zero);
    assert(bf_execute(e,in,BF_PREFLIGHT,&r) == BF_INCLUDED);
    assert(r.ncalls == 1 && r.calls[0].phase == BF_VALIDATE && !r.nevents);
    expect(s,BF_NONCE,&sender,NULL,&zero);
    if (fee_fail) {
        assert(bf_execute(e,in,BF_CANDIDATE,&r) == BF_REJECTED && r.phase == BF_TRANSFER);
        assert(!r.ncalls && !r.nevents && !r.bill.fee.limb[0]);
        expect(s,BF_NONCE,&sender,NULL,&zero);
        expect(s,BF_STORAGE,&sender,&valid,&zero);
    } else {
        tx = *in;
        tx.tx.query = 1;
        assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED);
        assert(bf_execute(e,&tx,BF_QUERY,&r) == (panic ? BF_REVERTED : BF_INCLUDED));
        assert(!bf_weight(e).transactions && !bf_bouncer_weights(l.bouncer).n_txs);
        if (!panic) {
            char expected[128];
            const BfFailure *failure;
            tx.tx.bounds.data = r.bill.gas.data-1;
            sprintf(expected,"Insufficient max L1DataGas: max amount: %lu, actual used: %lu.",
                    tx.tx.bounds.data,r.bill.gas.data);
            assert(bf_execute(e,&tx,BF_QUERY,&r) == BF_REVERTED);
            failure = bf_failure(e);
            assert(failure && failure->phase == BF_POSTCHECK && failure->status == CVM_RETURNED);
            assert(failure->text && !strcmp(failure->text,expected));
            assert(failure->length == strlen(expected) && r.fee_status == BF_FEE_BOUNDS);
            assert(!r.nevents && r.calls[2].phase == BF_TRANSFER);
            assert(bf_execute(e,in,BF_QUERY,&r) == BF_INCLUDED && !bf_failure(e));
        }
        batch[0] = batch[1] = *in;
        assert(bf_candidate(e,batch,2,NULL,NULL,&i) == BF_REJECTED && i == 1);
        assert(!bf_weight(e).transactions && !bf_bouncer_weights(l.bouncer).n_txs);
        expect(s,BF_NONCE,&sender,NULL,&zero);
        expect(s,BF_STORAGE,&sender,&valid,&zero);
        assert(bf_execute(e,in,BF_CANDIDATE,&r) == (panic ? BF_REVERTED : BF_INCLUDED));
        assert(r.ncalls == 3 && r.syscalls == 3 && r.bill.fee.limb[0]);
        assert(r.calls[1].failed == panic && r.calls[2].phase == BF_TRANSFER);
        assert(r.calls[1].result->limb[0] == 77);
        if (panic) assert(!r.nevents && !r.nvisited && r.usage.reverted_sierra == 74040);
        else assert(r.nevents == 1 && r.events[0].data->limb[0] == 77 && r.nvisited == 2);
        tx = *in;
        tx.tx.nonce = one;
        assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_FULL && !r.nevents);
        assert(bf_weight(e).transactions == 1 && bf_bouncer_weights(l.bouncer).n_txs == 1);
        expect(s,BF_NONCE,&sender,NULL,&one);
        expect(s,BF_STORAGE,&sender,&valid,panic ? &zero : in->tx.calldata+1);
    }
    bf_destroy(e);
    bf_bouncer_destroy(l.bouncer);
    bf_state_destroy(s);
    cvm_class_destroy(reg.owned);
}

static void variants(CvmEngine *engine, BfBlock *b, BfInput *in)
{
    Registry reg;
    BfLimits l;
    BfInput tx;
    BfReceipt r;
    BfState *s;
    BfExecutor *e;
    Felt address;
    install(engine,&reg,0,0);
    bf_limits(&l);
    s = bf_state_create(NULL,NULL);
    assert(s && bf_state_seed(s,BF_CLASS_HASH,&sender,NULL,&hash));
    assert(bf_state_seed(s,BF_CLASS_HASH,&token,NULL,&hash));
    fund(s,&sender);
    assert(bf_contract_address(&address,&zero,&one,&valid,NULL,0));
    fund(s,&address);
    e = bf_create(BF_ABI_VERSION,engine,s,resolve,&reg,b,&l);
    assert(e);
    tx = *in;
    tx.tx.kind = BF_DECLARE;
    tx.tx.class_hash = valid;
    tx.tx.calldata = NULL;
    tx.tx.calldata_len = 0;
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED);
    tx.tx.compiled_class_hash = one;
    assert(bf_execute(e,&tx,BF_PREFLIGHT,&r) == BF_INCLUDED);
    expect(s,BF_DECLARED,&valid,NULL,&zero);
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_INCLUDED);
    expect(s,BF_DECLARED,&valid,NULL,&one);
    expect(s,BF_COMPILED_HASH,&valid,NULL,&one);
    tx.tx.nonce = one;
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED);
    assert(bf_failure(e) && bf_failure(e)->phase == BF_EXECUTE &&
           bf_failure(e)->first_call == BF_ROOT && !strcmp(bf_failure(e)->text,
           "Class with hash 0x00000000000000000000000000000000000000000000000000000056414c4944 is already declared."));
    expect(s,BF_NONCE,&sender,NULL,&one);
    tx.tx.kind = BF_DEPLOY_ACCOUNT;
    tx.tx.nonce = zero;
    tx.tx.compiled_class_hash = zero;
    tx.tx.sender = address;
    tx.tx.salt = one;
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_INCLUDED);
    expect(s,BF_NONCE,&address,NULL,&one);
    expect(s,BF_CLASS_HASH,&address,NULL,&valid);
    assert(r.calls[0].phase == BF_CONSTRUCT && r.calls[1].phase == BF_VALIDATE);
    memset(&tx,0,sizeof tx);
    tx.tx.kind = BF_L1_HANDLER;
    tx.tx.calldata = in->tx.calldata;
    tx.tx.calldata_len = 2;
    tx.tx.sender = sender;
    assert(bf_selector(&tx.tx.selector,"handle"));
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_REJECTED);
    assert(bf_execute(e,&tx,BF_REPLAY,&r) == BF_REJECTED);
    expect(s,BF_STORAGE,&sender,&valid,&zero);
    tx.tx.paid_fee_on_l1 = one;
    assert(bf_execute(e,&tx,BF_REPLAY,&r) == BF_INCLUDED);
    assert(r.ncalls == 1 && !r.bill.fee.limb[0] && r.nevents == 1);
    expect(s,BF_STORAGE,&sender,&valid,in->tx.calldata+1);
    assert(felt_parse(&address,"0x1A7820094FEAF82D53F53F214B81292D717E7BB9A92BB2488092CD306F3993F"));
    assert(bf_state_set(s,BF_CLASS_HASH,&sender,NULL,&address));
    assert(bf_execute(e,&tx,BF_REPLAY,&r) == BF_REVERTED);
    assert(!r.ncalls && !r.nevents && !r.steps);
    bf_destroy(e);
    bf_state_destroy(s);
    cvm_class_destroy(reg.owned);
}

typedef struct {
    int panic;
    size_t receipts;
    Felt expected_hash;
} Mixed;

static void mixed_receipt(void *ctx, size_t index, const BfReceipt *r)
{
    Mixed *m = ctx;
    assert(index == m->receipts++);
    assert(r->status == (m->panic ? BF_REVERTED : BF_INCLUDED));
    if (index != 1) {
        assert(r->calls[0].phase == BF_VALIDATE && r->calls[r->ncalls-1].phase == BF_TRANSFER);
        return;
    }
    assert(!memcmp(&r->hash,&m->expected_hash,sizeof r->hash));
    assert(!memcmp(&r->bill.fee,&zero,sizeof zero));
    assert(r->usage.kind == BF_FEE_L1_HANDLER && r->usage.calldata == 1);
    if (!m->panic) {
        assert(r->ncalls == 1 && r->calls[0].kind == CVM_L1_HANDLER);
        assert(r->calls[0].phase == BF_EXECUTE && r->calls[0].gas == 100000000);
        assert(r->nevents == 1 && r->steps && r->syscalls);
    } else {
        assert(!r->ncalls && !r->nevents && !r->nmessages && !r->nvisited);
        assert(!r->steps && !r->syscalls && !r->usage.sierra && !r->primitives.steps);
        assert(!r->usage.reverted_sierra && !r->usage.reverted_steps);
        assert(r->bill.gas.l1 == 14643 && r->bill.gas.l2 == 165120 && !r->bill.gas.data);
    }
}

static void mixed_handlers(CvmEngine *engine, BfBlock *block, BfInput *account, int panic)
{
    Registry reg;
    BfBouncerConfig cfg;
    BfBouncerWeights weights;
    BfExecutor *e;
    BfState *s;
    BfLimits l;
    BfInput batch[3];
    BfReceipt r;
    Felt data[2], two = {{2,0,0,0}};
    size_t failed;
    Mixed m;
    install(engine,&reg,panic,0);
    bf_limits(&l);
    bf_bouncer_defaults(&cfg);
    l.bouncer = bf_bouncer_create(&cfg);
    assert(l.bouncer);
    s = bf_state_create(NULL,NULL);
    assert(s && bf_state_seed(s,BF_CLASS_HASH,&sender,NULL,&hash));
    assert(bf_state_seed(s,BF_CLASS_HASH,&token,NULL,&hash));
    fund(s,&sender);
    e = bf_create(BF_ABI_VERSION,engine,s,resolve,&reg,block,&l);
    assert(e);
    batch[0] = batch[2] = *account;
    batch[2].tx.nonce = one;
    memset(batch+1,0,sizeof batch[1]);
    batch[1].tx.kind = BF_L1_HANDLER;
    batch[1].tx.sender = sender;
    batch[1].tx.nonce = hash; /* Independent L1 message nonce, no account increment. */
    data[0] = two;
    data[1] = one;
    batch[1].tx.calldata = data;
    batch[1].tx.calldata_len = 2;
    assert(bf_selector(&batch[1].tx.selector,"handle"));
    /* Even a panicking handler cannot enter a candidate without payment.
     * Discard the tentative account nonce and capacity before retrying. */
    assert(bf_candidate(e,batch,3,NULL,NULL,&failed) == BF_REJECTED && failed == 1);
    assert(!bf_weight(e).transactions && !bf_bouncer_weights(l.bouncer).n_txs);
    expect(s,BF_NONCE,&sender,NULL,&zero);
    batch[1].tx.paid_fee_on_l1 = one;
    assert(bf_execute(e,batch+1,BF_PREFLIGHT,&r) == BF_REJECTED);
    m.panic = panic;
    m.receipts = 0;
    assert(bf_tx_hash(&m.expected_hash,&batch[1].tx,&block->chain_id));
    assert(bf_candidate(e,batch,3,mixed_receipt,&m,&failed) == BF_INCLUDED);
    assert(m.receipts == 3 && failed == 3);
    expect(s,BF_NONCE,&sender,NULL,&two);
    expect(s,BF_STORAGE,&sender,&two,panic ? &zero : &one);
    weights = bf_bouncer_weights(l.bouncer);
    assert(weights.n_txs == 3 && weights.message_segment_length == 6);
    assert(weights.l1_gas == 6*512 + 5000 + 5*375 + 4*256);
    assert(weights.n_events == (panic ? 0UL : 3UL));
    if (!panic) {
        /* The payload alone can exceed the L1 bound even though the
         * contract returned normally. Revert its write and event. */
        Felt large[48];
        memset(large,0,sizeof large);
        large[0] = two;
        large[1] = two;
        batch[1].tx.nonce = two;
        batch[1].tx.calldata = large;
        batch[1].tx.calldata_len = sizeof large/sizeof *large;
        assert(bf_execute(e,batch+1,BF_CANDIDATE,&r) == BF_REVERTED);
        assert(r.fee_status == BF_FEE_BOUNDS && r.usage.calldata == 47);
        assert(!r.ncalls && !r.steps && !r.nevents && !r.nvisited);
        assert(!memcmp(&r.bill.fee,&zero,sizeof zero) && r.bill.gas.l1 > 40000);
        assert(bf_failure(e) && bf_failure(e)->phase == BF_POSTCHECK);
        assert(bf_failure(e)->text && strstr(bf_failure(e)->text,"max amount: 40000,"));
        expect(s,BF_STORAGE,&sender,&two,&one);
        expect(s,BF_NONCE,&sender,NULL,&two);
        assert(bf_bouncer_weights(l.bouncer).message_segment_length == 6+5+47);
    }
    bf_destroy(e);
    bf_state_destroy(s);
    bf_bouncer_destroy(l.bouncer);
    cvm_class_destroy(reg.owned);
}

/* A zero-entry Cairo 0 class has no CASM hash and no constructor.
 * Declare and Deploy have distinct state effects, even for the same class. */
static void historical(CvmEngine *engine, BfBlock *block)
{
    Registry reg;
    BfLimits l;
    BfInput tx;
    BfReceipt r;
    BfState *state;
    BfExecutor *e;
    Felt address, h;
    unsigned long version;
    install(engine,&reg,0,0);
    assert(!cvm_legacy_compile(engine,NULL,0,NULL,0,NULL,0,NULL,0,&reg.legacy,NULL));
    assert(cvm_class_legacy(reg.legacy) && !cvm_class_legacy(reg.owned));
    bf_limits(&l);
    for (version = 0; version < 2; ++version) {
        state = bf_state_create(NULL,NULL);
        assert(state && bf_state_seed(state,BF_CLASS_HASH,&sender,NULL,&hash));
        assert(bf_state_seed(state,BF_CLASS_HASH,&token,NULL,&hash));
        fund(state,&sender);
        e = bf_create(BF_ABI_VERSION,engine,state,resolve,&reg,block,&l);
        assert(e);
        memset(&tx,0,sizeof tx);
        tx.tx.kind = BF_DECLARE;
        tx.tx.version = version;
        tx.tx.sender = sender;
        if (version) tx.tx.max_fee.limb[0] = 100000000;
        tx.tx.class_hash = hash;          /* Cairo 1 cannot be declared by v0/v1. */
        assert(bf_execute(e,&tx,BF_REPLAY,&r) == BF_REJECTED);
        tx.tx.class_hash = valid;
        assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_UNSUPPORTED);
        assert(bf_execute(e,&tx,BF_QUERY,&r) == BF_INCLUDED);
        expect(state,BF_DECLARED,&valid,NULL,&zero);
        assert(bf_tx_hash(&h,&tx.tx,&block->chain_id));
        assert(bf_replay(e,&tx,NULL,&r) == BF_INVALID);
        assert(bf_replay(e,&tx,&zero,&r) == BF_REJECTED);
        expect(state,BF_NONCE,&sender,NULL,&zero);
        assert(bf_replay(e,&tx,&h,&r) == BF_INCLUDED);
        assert(!memcmp(&r.hash,&h,sizeof h) && r.ncalls == 2*version);
        assert((r.bill.fee.limb[0] != 0) == (version != 0));
        expect(state,BF_NONCE,&sender,NULL,version ? &one : &zero);
        expect(state,BF_DECLARED,&valid,NULL,&one);
        expect(state,BF_COMPILED_HASH,&valid,NULL,&zero);
        tx.tx.nonce = version ? one : zero;
        assert(bf_execute(e,&tx,BF_REPLAY,&r) == BF_REJECTED);
        bf_destroy(e);
        bf_state_destroy(state);
    }
    state = bf_state_create(NULL,NULL);
    e = bf_create(BF_ABI_VERSION,engine,state,resolve,&reg,block,&l);
    assert(e);
    memset(&tx,0,sizeof tx);
    tx.tx.kind = BF_DEPLOY;
    tx.tx.salt = one;
    tx.tx.class_hash = valid;
    tx.tx.calldata = &one;
    tx.tx.calldata_len = 1;
    assert(bf_contract_address(&tx.tx.sender,&zero,&one,&valid,&one,1));
    assert(bf_execute(e,&tx,BF_REPLAY,&r) == BF_REJECTED);
    expect(state,BF_CLASS_HASH,&tx.tx.sender,NULL,&zero);
    tx.tx.calldata = NULL;
    tx.tx.calldata_len = 0;
    assert(bf_contract_address(&address,&zero,&one,&valid,NULL,0));
    tx.tx.sender = address;
    assert(bf_tx_hash(&h,&tx.tx,&block->chain_id));
    assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_UNSUPPORTED);
    assert(bf_execute(e,&tx,BF_QUERY,&r) == BF_INCLUDED);
    expect(state,BF_CLASS_HASH,&address,NULL,&zero);
    assert(bf_replay(e,&tx,&h,&r) == BF_INCLUDED);
    assert(!r.bill.fee.limb[0] && r.ncalls == 1 && r.calls->phase == BF_CONSTRUCT);
    expect(state,BF_CLASS_HASH,&address,NULL,&valid);
    expect(state,BF_DECLARED,&valid,NULL,&zero);
    expect(state,BF_NONCE,&address,NULL,&zero);
    assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED);
    bf_destroy(e);
    bf_state_destroy(state);
    cvm_class_destroy(reg.legacy);
    cvm_class_destroy(reg.owned);
}

/* These program hashes and version markers come from the pinned OS constants.
 * Config hashes are from OsChainInfo::compute_virtual_os_config_hash(1,43). */
static void proof_replay(CvmEngine *engine, const BfBlock *block, const BfInput *base)
{
    static const char *const versions[] = {"0.14.2","0.14.3","0.14.4","0.14.5"};
    static const char *const programs[] = {
        "0x3e98c2d7703b03a7edb73ed7f075f97f1dcbaa8f717cdf6e1a57bf058265473",
        "0x53f6c9fcfd31d27279ff7d7e422b44623550a732b59fe193354a7316a96daa1",
        "0x1c7be3225dfb33359b3ba9ffbe1542b7da27879b6d89f47b967e512463fd324",
        "0x2135d45d915ff19029624644b35b8a463b525099c9a7f7a00d1bbac3fbaa87"
    };
    static const char *const configs[] = {
        "0x3dc3a03a5507f79144faebaa8d7fb22e746e173bf6e8a8cde91d85981c7255f",
        "0x14eb28992167e2fd6f955b37ac5a611e3378237d9fb14d9579ddbcf67034aff"
    };
    Registry reg;
    BfBlock b = *block, old;
    BfInput tx = *base;
    BfLimits l;
    BfReceipt r;
    BfState *s;
    BfExecutor *e;
    Felt p[9], saved, h;
    size_t i, j;
    b.number = 100;
    tx.tx.proof_facts = p;
    tx.tx.proof_facts_len = 9;
    install(engine,&reg,0,0);
    bf_limits(&l);
    assert(felt_parse(p+1,"0x5649525455414c5f534e4f53"));
    assert(felt_parse(p+3,"0x5649525455414c5f534e4f5330"));
    p[4] = zero;
    p[4].limb[0] = 90;
    p[5] = hash;
    p[7] = one;
    p[8] = valid;
    for (i = 0; i < sizeof versions / sizeof *versions; ++i) {
        p[0] = zero;
        p[0].limb[0] = 0x50524f4f4630UL+(i < 2 ? i : 2);
        assert(felt_parse(p+2,programs[i]));
        assert(felt_parse(p+6,configs[i != 0]));
        s = bf_state_create(NULL,NULL);
        assert(s && bf_state_seed(s,BF_CLASS_HASH,&sender,NULL,&hash));
        assert(bf_state_seed(s,BF_CLASS_HASH,&token,NULL,&hash));
        assert(bf_state_seed(s,BF_STORAGE,&one,p+4,p+5));
        /* Even a matching stored hash must fail inside the retention window. */
        ++p[4].limb[0];
        assert(bf_state_seed(s,BF_STORAGE,&one,p+4,p+5));
        --p[4].limb[0];
        fund(s,&sender);
        e = bf_create(BF_ABI_VERSION,engine,s,resolve,&reg,&b,&l);
        assert(e && bf_tx_hash(&h,&tx.tx,&b.chain_id));
        assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_UNSUPPORTED);
        assert(bf_execute(e,&tx,BF_REPLAY,&r) == BF_UNSUPPORTED);
        assert(bf_replay(e,&tx,&h,&r) == BF_UNSUPPORTED);
        bf_destroy(e);
        old = b;
        strcpy(old.version,"0.14.1");
        e = bf_create_replay(BF_ABI_VERSION,engine,s,resolve,&reg,&old,&l);
        assert(e && bf_replay(e,&tx,&h,&r) == BF_REJECTED);
        bf_destroy(e);
        strcpy(old.version,versions[i]);
        e = bf_create_replay(BF_ABI_VERSION,engine,s,resolve,&reg,&old,&l);
        assert(e);
        tx.tx.proof_facts_len = 6;
        assert(bf_tx_hash(&h,&tx.tx,&b.chain_id));
        assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED && r.phase == BF_PRECHECK);
        assert(bf_failure(e) && !strcmp(bf_failure(e)->text,
               "Invalid proof facts: ProofFacts parse error: SNOS proof facts is too small with 6 fields"));
        tx.tx.proof_facts_len = 1;
        assert(bf_tx_hash(&h,&tx.tx,&b.chain_id));
        assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED && bf_failure(e));
        assert(strstr(bf_failure(e)->text,"at least 2 fields, got 1"));
        tx.tx.proof_facts_len = 9;
        for (j = 0; j < 7; ++j) {
            saved = p[j];
            if (!j) p[j].limb[0] = 0x50524f4f4630UL+(i == 0);
            else ++p[j].limb[0];
            assert(bf_tx_hash(&h,&tx.tx,&b.chain_id));
            assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED && r.phase == BF_PRECHECK);
            assert(!r.ncalls);
            assert(bf_failure(e) && bf_failure(e)->phase == BF_PRECHECK &&
                   bf_failure(e)->first_call == BF_ROOT && bf_failure(e)->text &&
                   bf_failure(e)->length == strlen(bf_failure(e)->text));
            if (j == 4) assert(!strcmp(bf_failure(e)->text,
                "Invalid proof facts: The proof block number 91 is too recent. "
                "The maximum allowed block number is 90."));
            if (j == 5) assert(!strcmp(bf_failure(e)->text,
                "Invalid proof facts: Block hash mismatch for block 90. Proof block hash: 46, stored block hash: 45."));
            p[j] = saved;
        }
        ++p[4].limb[1];
        assert(bf_tx_hash(&h,&tx.tx,&b.chain_id));
        assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED);
        assert(bf_failure(e) && strstr(bf_failure(e)->text,"not a valid u64: 18446744073709551706"));
        --p[4].limb[1];
        saved = p[2];
        p[2] = zero;
        p[2].limb[3] = 1;
        assert(bf_tx_hash(&h,&tx.tx,&b.chain_id));
        assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED && bf_failure(e));
        assert(strstr(bf_failure(e)->text,"6277101735386680763835789423207666416102355444464034512896 is not allowed"));
        p[2] = saved;
        assert(bf_tx_hash(&h,&tx.tx,&b.chain_id));
        p[8] = zero;
        assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED);
        assert(!bf_failure(e));
        p[8] = valid;
        expect(s,BF_NONCE,&sender,NULL,&zero);
        assert(bf_replay(e,&tx,&h,&r) == BF_INCLUDED);
        assert(r.usage.proof && r.usage.calldata == 11 && r.bill.gas.l2 >= 75000000UL);
        expect(s,BF_NONCE,&sender,NULL,&one);
        bf_destroy(e);
        bf_state_destroy(s);
    }
    cvm_class_destroy(reg.owned);
}

/* A block chooses its rules by the exact name in its header. A version without
 * rules is refused by both ways in, and the refusal names it. */
static void versions(CvmEngine *engine, const BfBlock *block)
{
    static const char *const refused[] = {
        "", "0.14.6", "0.15.0", "0.14", "0.14.4 ", "0.14.4.0", "0.12.3", "v0.14.4"
    };
    static const char *const old[] = {"0.13.0","0.13.6","0.14.2","0.14.3"};
    static const char *const live[] = {"0.14.4","0.14.5"};
    BfBlock b = *block;
    BfLimits l;
    BfState *s;
    BfExecutor *e;
    char text[160];
    size_t i;
    s = bf_state_create(NULL,NULL);
    assert(s);
    bf_limits(&l);
    for (i = 0; i < sizeof refused / sizeof *refused; ++i) {
        memset(b.version,0,sizeof b.version);
        strcpy(b.version,refused[i]);
        assert(!bf_create(BF_ABI_VERSION,engine,s,resolve,NULL,&b,&l));
        assert(!bf_create_replay(BF_ABI_VERSION,engine,s,resolve,NULL,&b,&l));
        assert(bf_version_fault(&b,0,text) == text && bf_version_fault(&b,1,text) == text);
        if (*refused[i]) assert(!strncmp(text,"blockifier-c has no rules to replay blocks of Starknet ",55));
        else assert(strstr(text,"and it is empty"));
        if (i == 1) assert(!strcmp(text+55,"0.14.6"));
    }
    for (i = 0; i < sizeof old / sizeof *old; ++i) {
        strcpy(b.version,old[i]);
        assert(!bf_create(BF_ABI_VERSION,engine,s,resolve,NULL,&b,&l));
        assert(bf_version_fault(&b,0,text) == text && strstr(text,old[i]));
        assert(!strncmp(text,"blockifier-c has no rules for new blocks of Starknet ",53));
        assert(!bf_version_fault(&b,1,text));
        e = bf_create_replay(BF_ABI_VERSION,engine,s,resolve,NULL,&b,&l);
        assert(e);
        bf_destroy(e);
    }
    for (i = 0; i < sizeof live / sizeof *live; ++i) {
        strcpy(b.version,live[i]);
        assert(!bf_version_fault(&b,0,text) && !bf_version_fault(&b,1,text));
        e = bf_create(BF_ABI_VERSION,engine,s,resolve,NULL,&b,&l);
        assert(e);
        bf_destroy(e);
    }
    /* No zero at the end, and bytes that no log should show. */
    memset(b.version,'9',sizeof b.version);
    b.version[2] = '\n';
    assert(!bf_create(BF_ABI_VERSION,engine,s,resolve,NULL,&b,&l));
    assert(bf_version_fault(&b,0,text) == text && !strcmp(text+53,"99?9999999999999..."));
    assert(bf_version_fault(NULL,0,text) && bf_version_fault(&b,0,NULL));
    bf_state_destroy(s);
}

static void class_replay(CvmEngine *engine, const BfBlock *block, const BfInput *base)
{
    Registry reg;
    BfBlock b = *block;
    BfInput tx = *base;
    BfLimits l;
    BfReceipt r;
    BfState *s;
    BfExecutor *e;
    Felt h;
    size_t i;
    install(engine,&reg,0,0);
    bf_limits(&l);
    tx.tx.kind = BF_DECLARE;
    tx.tx.class_hash = valid;
    tx.tx.compiled_class_hash = one;
    tx.tx.calldata = NULL;
    tx.tx.calldata_len = 0;
    assert(bf_tx_hash(&h,&tx.tx,&block->chain_id));
    for (i = 0; i < 2; ++i) {
        s = bf_state_create(NULL,NULL);
        assert(s && bf_state_seed(s,BF_CLASS_HASH,&sender,NULL,&hash));
        assert(bf_state_seed(s,BF_CLASS_HASH,&token,NULL,&hash));
        fund(s,&sender);
        strcpy(b.version,i ? "0.14.1" : "0.14.0");
        assert(!bf_create(BF_ABI_VERSION,engine,s,resolve,&reg,&b,&l));
        e = bf_create_replay(BF_ABI_VERSION,engine,s,resolve,&reg,&b,&l);
        assert(e && bf_execute(e,&tx,BF_REPLAY,&r) == BF_UNSUPPORTED);
        assert(bf_execute(e,&tx,BF_CANDIDATE,&r) == BF_UNSUPPORTED);
        if (i) {
            reg.image.migrate = 1;
            assert(bf_replay(e,&tx,&h,&r) == BF_UNSUPPORTED && r.phase == BF_VALIDATE);
            reg.image.migrate = 0;
            assert(bf_replay(e,&tx,&h,&r) == BF_UNSUPPORTED && r.phase == BF_EXECUTE);
            reg.image.compiled_hash_v2 = hash;
            assert(bf_replay(e,&tx,&h,&r) == BF_REJECTED && r.phase == BF_EXECUTE);
            reg.image.compiled_hash_v2 = one;
        }
        expect(s,BF_NONCE,&sender,NULL,&zero);
        expect(s,BF_DECLARED,&valid,NULL,&zero);
        assert(bf_replay(e,&tx,&h,&r) == BF_INCLUDED);
        expect(s,BF_NONCE,&sender,NULL,&one);
        expect(s,BF_COMPILED_HASH,&valid,NULL,&one);
        bf_destroy(e);
        bf_state_destroy(s);
    }
    cvm_class_destroy(reg.owned);
}

int main(void)
{
    CvmEngine *engine;
    BfInput in;
    BfBlock b;
    Felt data[2];
    memset(&in,0,sizeof in);
    memset(&b,0,sizeof b);
    assert(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine));
    data[0] = valid;
    data[1] = zero;
    data[1].limb[0] = 77;
    b.strk = b.eth = token;
    b.sequencer = one;
    b.strk_prices.l1 = b.strk_prices.data = b.strk_prices.l2 = one;
    b.eth_prices = b.strk_prices;
    b.chain_id = one;
    b.blob = 1;
    strcpy(b.version,"0.14.4");
    in.tx.kind = BF_INVOKE;
    in.tx.version = 3;
    in.tx.sender = sender;
    in.tx.bounds.l1 = in.tx.bounds.data = 100000UL;
    in.tx.bounds.l2 = 100000000UL;
    in.tx.max_prices = b.strk_prices;
    in.tx.calldata = data;
    in.tx.calldata_len = 2;
    versions(engine,&b);
    exercise(engine,&b,&in,0,0);
    exercise(engine,&b,&in,1,0);
    exercise(engine,&b,&in,0,1);
    variants(engine,&b,&in);
    mixed_handlers(engine,&b,&in,0);
    mixed_handlers(engine,&b,&in,1);
    historical(engine,&b);
    proof_replay(engine,&b,&in);
    class_replay(engine,&b,&in);
    cvm_engine_destroy(engine);
    puts("Blockifier admission, execution, paid revert, capacity, rollback and transaction types passed");
    return 0;
}
