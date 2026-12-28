/* Synthetic Cairo 0 program. Inputs are native structs. No serialized
 * witness, transaction simulator or mock VM is used in this test. */
#include "dispatch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"test_dispatch:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define F(x) {SNOS_FP,x,0}
#define I(x) {SNOS_INTEGER,x,0}
#define P(x,y) {SNOS_FP_INDIRECT,x,y}
#define SITE(pc,op,...) {pc,SNOS_##op,{__VA_ARGS__}}
#define ZERO(pc,op) {pc,SNOS_##op,{{0}}}

static SnosSite sites[] = {
    SITE(0,DEFAULT_DICT_NEW,I(9)),
    SITE(0,DICT_WRITE,F(0),I(2),I(7)),
    SITE(0,CHAIN,P(0,0),P(0,2)),
    SITE(0,N_BLOCKS,F(1)),
    SITE(0,N_TXS,F(2)),
    SITE(0,ENTER_LOOP,I(2)),
    ZERO(0,ENTER_SCOPE), ZERO(0,EXIT_SCOPE),
    SITE(0,CONTINUE_LOOP,F(3)), SITE(0,CONTINUE_LOOP,F(4)), ZERO(0,EXIT_SCOPE),
    SITE(0,BLOCK_INFO,F(5)),
    SITE(0,OLD_HASH,I(90),F(6)),
    SITE(0,LOAD_NEXT_TX,F(7)),
    ZERO(0,START_TX),
    SITE(0,TX_VERSION,F(8)), SITE(0,CONTRACT,F(9)), SITE(0,NONCE,F(10)),
    SITE(0,TX_CALLDATA,F(11),F(12)), SITE(0,SIGNATURE,F(13),F(14)),
    SITE(0,ACCOUNT_DEPLOYMENT,F(15),F(16)), SITE(0,PROOF_FACTS,F(17),F(18)),
    SITE(0,CHECK_TX_HASH,P(11,0)),
    SITE(0,IS_REVERTED,F(19)), SITE(0,FEE,F(20)), ZERO(0,END_TX),
    SITE(0,KEY_SMALL,I(127),F(21)), SITE(0,CHECK_KEY,I(128)),
    SITE(0,ADDRESS_SMALL,I(16),F(22)), SITE(0,ALIAS_COUNTER,F(23)),
    SITE(4,DICT_UPDATE,F(60),I(0),I(9),I(1)),
    SITE(4,OUTPUT_MODE,P(0,3),P(0,5)),
    SITE(6,DICT_READ,F(61),I(2),F(24)),
    SITE(6,CHAIN,P(0,6),P(0,8)),
    SITE(6,SQUASH,F(0),I(9),I(3),F(25),F(26)),
    SITE(6,SQUASH_FIRST,F(27)), SITE(6,SQUASH_SKIP,F(28)),
    ZERO(6,SQUASH_ASSERT_EMPTY), SITE(6,SQUASH_USED,I(1)),
    SITE(6,SQUASH_NEXT,F(29)), SITE(6,SQUASH_FIRST,F(30)),
    SITE(6,SQUASH_CONTINUE,F(31)), SITE(6,SQUASH_DELTA,F(32)),
    SITE(6,SQUASH_CONTINUE,F(33)), SITE(6,SQUASH_USED,I(2)), ZERO(6,SQUASH_DONE),
    SITE(8,DICT_COPY,{SNOS_AP,-1,0}), ZERO(8,DICT_NEW),
    SITE(8,DICT_UPDATE_PTR,F(63),F(63)),
    SITE(8,DICT_READ,F(63),I(0),F(34)), ZERO(8,EXIT_SCOPE),
    ZERO(10,ADD_SEGMENT),
    SITE(51,CHECK_BLOCK_HASH,P(-13,5))
};
#define COUNT (sizeof sites/sizeof *sites)
static SnosInput input = {.height=100, .historical_hash={{66}}, .block_hash={{123}}, .count=1};
static BfBlock block = {.number=100, .timestamp=234, .sequencer={{22}}, .chain_id={{2}}, .strk={{7}}};
static Felt data[] = {{{77}},{{88}}};
static BfInput tx = {.tx={.version=3, .kind=BF_INVOKE, .sender={{55}}, .nonce={{6}},
                      .calldata=data, .calldata_len=2, .signature=data+1, .signature_len=1}};
static SnosExpected want = {.hash={{77}}, .fee={{12}}, .status=BF_REVERTED};
static SnosExecution receipt = {.receipt={.hash={{77}}, .bill.fee={{12}}, .status=BF_REVERTED}};
static SnosRead aliases[2] = {{.space=BF_STORAGE, .address={{2}}, .value={{132}}}};
static SnosDecoded decoded = {.request={.version="0.14.4", .block=&block, .old_hash=&input.historical_hash,
                              .count=1, .inputs=&tx, .expected=&want}};
static SnosCapture capture = {.transactions=&receipt, .count=1, .nos=1, .os_reads=aliases};
static Felt code[96];
static size_t cap[] = {0,128,13,0,0,0,0,0,0,0,0,0,0,0,0,4,9,3,2,1,0,0,3,0,0};
static SnosMap map = {.plan={.code=code, .capacity=cap, .segments=24, .max_steps=100},
                      .sites=sites, .count=COUNT, .scope_limit=3, .key_limit=4,
                      .squash_limit=3, .read_limit=2, .hint_limit=COUNT};

static void emit(unsigned long insn)
{
    code[map.plan.words++].limb[0] = insn;
}

static void program(void)
{
    emit(0x040780017fff7fffUL); emit(60); /* reserve locals */
    for (int i = 1; i <= 3; ++i) {
        emit(0x4826800180008000UL); emit(3*i); /* [ap++] = [fp] + 3*i */
    }
    emit(0x040780017fff7fffUL); emit(1); /* dict copy */
    emit(0x040780017fff7fffUL); emit(1); /* extra segment */
    const unsigned long out[] = {0,0,99,100,0,123,0,0,0,1,0,0,0};
    for (size_t i = 0; i < 13; ++i) {
        if (i < 6) map.plan.expected[i].limb[0] = out[i];
        emit(0x480680017fff8000UL); emit(out[i]);
        emit(0x400280007ff37fffUL + (i<<32)); /* [ap-1] = [[fp-13]+i] */
    }
    emit(0x482680017ff38000UL); emit(13);
    for (size_t i = 1; i < 11; ++i) emit(0x480a7ff37fff8000UL + (i<<32));
    emit(0x208b7fff7fff7ffeUL);
    cap[0] = map.plan.words;
}

static void cell(SnosRun *r, long seg, unsigned long off, unsigned long n)
{
    CvmValue x = snos_read(r,(CvmAddr){seg,off});
    CHECK(x.kind == CVM_FELT && x.as.f.limb[0] == n &&
          !(x.as.f.limb[1] | x.as.f.limb[2] | x.as.f.limb[3]));
}

static void pointer(SnosRun *r, long seg, unsigned long off, long target)
{
    CvmValue x = snos_read(r,(CvmAddr){seg,off});
    CHECK(x.kind == CVM_PTR && x.as.p.seg == target && !x.as.p.off);
}

static SnosRun *execute(SnosDispatch *d, CvmError expected, int complete)
{
    SnosProvider p = snos_dispatch_provider(d);
    SnosPlan plan;
    SnosHints hints;
    SnosRun *r = NULL;
    SnosStats stats;
    CHECK(!p.prepare(d,&input,&decoded,&capture,&plan,&hints));
    CvmError err = snos_execute(&plan,&hints,&r,&stats);
    SnosProgress progress = snos_dispatch_progress(d);
    if (err != expected)
        fprintf(stderr,"site=%zu pc=%lu got %s expected %s\n",progress.site,
                stats.registers.pc.off,cvm_error(err),cvm_error(expected));
    CHECK(err == expected);
    if (err) {
        CHECK(!r && progress.site < map.count);
        return NULL;
    }
    CHECK(r && (!p.finish(d,r)) == complete);
    CHECK(p.finish(d,r));
    return r;
}

static void run(SnosDispatch *d, CvmError expected, int complete)
{
    SnosRun *r = execute(d,expected,complete);
    if (!r) return;
    SnosProgress progress = snos_dispatch_progress(d);
    if (complete && !input.count) {
        CHECK(progress.executed == map.count && progress.keys == 4 && progress.segments == 8);
        for (int i = 0; i < 3; ++i) {
            long entry = 17+2*i;
            pointer(r,1,14+i,entry);
            cell(r,entry,0,101+i);
            pointer(r,entry,1,entry-1);
            cell(r,entry,2,11+i);
        }
        cell(r,1,17,801);
        cell(r,1,18,132);
    } else if (complete) {
        CHECK(progress.executed == map.count && progress.keys == 4 &&
              progress.segments == (capture.witnesses ? 10u : 8u));
        if (capture.witnesses) {
            pointer(r,1,48,22); cell(r,1,49,2); cell(r,22,0,77); cell(r,22,1,88);
            pointer(r,1,50,23); cell(r,1,51,1); cell(r,23,0,88);
            cell(r,1,52,BF_EXECUTE); cell(r,1,53,CVM_EXTERNAL);
            cell(r,1,54,0); cell(r,1,55,1);
            cell(r,1,56,31); cell(r,1,57,1); cell(r,1,58,0);
        }
        CHECK(progress.transactions == 1 && progress.depth == 1);
        cell(r,16,1,9);
        cell(r,17,0,100); cell(r,17,1,234); cell(r,17,2,22);
        cell(r,18,0,77); cell(r,18,1,88); cell(r,19,0,88);
        cell(r,1,14,1); cell(r,1,15,1); cell(r,1,16,1); cell(r,1,17,0);
        cell(r,1,19,66); cell(r,1,21,3); cell(r,1,22,55); cell(r,1,23,6);
        cell(r,1,25,2); cell(r,1,27,1); cell(r,1,29,0); cell(r,1,31,0);
        const unsigned long results[] = {1,12,1,0,132,7,0,0,1,1,2,0,1,1,0,1};
        for (size_t i = 0; i < sizeof results/sizeof *results; ++i) cell(r,1,32+i,results[i]);
    }
    snos_free(r);
}

static void expect(CvmError expected)
{
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    run(d,expected,0);
    snos_dispatch_free(d);
}

static void replace(SnosOp op, SnosSite bad, CvmError code)
{
    size_t i = 0;
    while (i < COUNT && sites[i].kind != op) ++i;
    CHECK(i < COUNT);
    SnosSite original = sites[i];
    sites[i] = bad;
    expect(code);
    sites[i] = original;
}


static void invalid(SnosSite bad)
{
    SnosSite original = sites[0];
    sites[0] = bad;
    SnosDispatch *d;
    CHECK(snos_dispatch_new(&map,&d) == CVM_HINT && !d);
    sites[0] = original;
}

static void transaction_fields(void)
{
    SnosMap saved = map;
    BfTx original = tx.tx;
    SnosSite fields[] = {
        SITE(0,LOAD_NEXT_TX,F(0)),
        SITE(0,LOAD_COMMON_TX_FIELDS,F(2),F(3),F(4),F(5),F(6),F(7)),
        SITE(0,PREPARE_CONSTRUCTOR,F(8),F(9),F(10),F(11)),
        SITE(0,CHECK_TX_HASH,I(77)), ZERO(0,START_TX), ZERO(0,END_TX),
        SITE(0,INITIAL_GE_REQUIRED_GAS,I(20),I(20),F(14)),
        SITE(0,INITIAL_GE_REQUIRED_GAS,I(20),P(7,8),F(15)),
        SITE(0,GAS_LT_INITIAL_BUDGET,I(9999),F(16)),
        SITE(0,GAS_LT_INITIAL_BUDGET,I(10000),F(17)),
        SITE(0,BLOCK_HASH_IN_BUFFER,I(90),I(100),F(18)),
        SITE(0,BLOCK_HASH_IN_BUFFER,I(91),I(100),F(19)),
        SITE(0,REMAINING_GAS_GT_MAX,I(20),I(20),F(20)),
        SITE(0,REMAINING_GAS_GT_MAX,P(7,8),I(20),F(21)),
        SITE(51,CHECK_BLOCK_HASH,P(-13,5))
    };
    size_t capacities[20] = {cap[0],128,13,[15]=4,2,9,2,1};
    map.plan.capacity = capacities;
    map.plan.segments = 19;
    map.count = sizeof fields/sizeof *fields;
    map.sites = fields;
    tx.tx.kind = BF_DEPLOY_ACCOUNT;
    tx.tx.class_hash = (Felt){{777}};
    tx.tx.salt = (Felt){{888}};
    tx.tx.tip = ULONG_MAX;
    tx.tx.bounds = (BfGas){11,22,33};
    tx.tx.max_prices = (BfPrices){ {{44}}, {{55}}, {{66,1}} };
    tx.tx.paymaster_data = data;
    tx.tx.paymaster_data_len = 2;
    tx.tx.fee_da_mode = 1;
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosRun *r = execute(d,CVM_OK,1);
    cell(r,1,15,ULONG_MAX);
    pointer(r,1,16,16); cell(r,1,17,2); cell(r,16,0,77); cell(r,16,1,88);
    cell(r,1,18,0); cell(r,1,19,1); pointer(r,1,20,17);
    cell(r,17,0,0x4c315f474153UL); cell(r,17,1,11); cell(r,17,2,44);
    cell(r,17,3,0x4c325f474153UL); cell(r,17,4,22); cell(r,17,5,55);
    cell(r,17,6,0x4c315f44415441UL); cell(r,17,7,33);
    CvmValue price = snos_read(r,(CvmAddr){17,8});
    CHECK(price.kind == CVM_FELT && price.as.f.limb[0] == 66 && price.as.f.limb[1] == 1);
    cell(r,1,21,888); cell(r,1,22,777); pointer(r,1,23,18); cell(r,1,24,2);
    cell(r,18,0,77); cell(r,18,1,88);
    const unsigned long comparisons[] = {1,0,1,0,0,1,0,1};
    for (size_t i = 0; i < sizeof comparisons/sizeof *comparisons; ++i)
        cell(r,1,27+i,comparisons[i]);
    snos_free(r);
    --capacities[17]; run(d,CVM_LIMIT,0); ++capacities[17];
    tx.tx.l1_only = 1; run(d,CVM_HINT,0); tx.tx.l1_only = 0;
    tx.tx.fee_da_mode = 2; run(d,CVM_OPERAND,0); tx.tx.fee_da_mode = 0;
    tx.tx.max_prices.l2.limb[2] = 1; run(d,CVM_OPERAND,0); tx.tx.max_prices.l2.limb[2] = 0;
    tx.tx.paymaster_data = NULL; run(d,CVM_OPERAND,0);
    tx.tx.paymaster_data_len = 0;
    tx.tx.kind = BF_DECLARE; run(d,CVM_HINT,0);
    snos_dispatch_free(d);
    fields[2] = (SnosSite)SITE(0,DECLARE_TX_FIELDS,F(8),F(9),F(10),F(11),F(12));
    tx.tx.account_deployment_data = data;
    tx.tx.account_deployment_data_len = 2;
    tx.tx.compiled_class_hash = (Felt){{999}};
    tx.tx.calldata = NULL;
    tx.tx.calldata_len = 0;
    tx.tx.salt = (Felt){{0}};
    capacities[16] = 0;
    map.plan.segments = 20;
    CHECK(!snos_dispatch_new(&map,&d));
    r = execute(d,CVM_OK,1);
    pointer(r,1,16,16); cell(r,1,17,0);
    cell(r,1,21,55); pointer(r,1,22,18); cell(r,1,23,2);
    cell(r,18,0,77); cell(r,18,1,88); pointer(r,1,24,19); cell(r,19,0,777);
    cell(r,1,25,999);
    snos_free(r);
    tx.tx.kind = BF_INVOKE; run(d,CVM_HINT,0);
    snos_dispatch_free(d);
    tx.tx = original;
    map = saved;
}

static void call_witness(void)
{
    SnosSite extra[] = {
        SITE(0,CHECK_CALL,I(0),I(11),I(12),I(13),I(14)),
        SITE(0,CALL_INPUT,I(0),F(35),F(36)),
        SITE(0,CALL_RESULT,I(0),F(37),F(38)),
        SITE(0,CALL_INFO,I(0),F(39),F(40),F(41),F(42)),
        SITE(0,NEXT_ACCESS,I(0),I(CVM_ACCESS_READ),I(12),I(6),F(43)),
        SITE(0,ACCESS_FLAGS,F(44),F(45))
    };
    enum { EXTRA = sizeof extra/sizeof *extra };
    SnosSite combined[COUNT+EXTRA];
    size_t n = 0;
    for (size_t i = 0; i < COUNT; ++i) {
        if (sites[i].kind == SNOS_END_TX)
            for (size_t j = 0; j < EXTRA; ++j) combined[n++] = extra[j];
        combined[n++] = sites[i];
    }
    CHECK(n == COUNT+EXTRA);
    SnosMap saved = map;
    size_t capacities[27] = {0};
    for (size_t i = 0; i < 22; ++i) capacities[i] = cap[i];
    capacities[22] = 2;
    capacities[23] = 1;
    capacities[24] = 3;
    map.plan.capacity = capacities;
    map.plan.segments = 26;
    map.count = map.hint_limit = n;
    map.sites = combined;
    BfCall call = {.parent=BF_ROOT,.caller={{11}},.contract={{12}},.class_hash={{13}},
                   .selector={{14}},.phase=BF_EXECUTE,.kind=CVM_EXTERNAL,.failed=1,
                   .result=data+1,.count=1};
    BfCalldata args = {data,2};
    CvmAccess log[] = {
        {.kind=CVM_ACCESS_READ,.contract={{12}},.key={{6}},.value={{31}},.undone=1},
        {.kind=CVM_ACCESS_WRITE,.contract={{12}},.key={{6}},.value={{3}},.undone=1}
    };
    BfWitness w = {&args,1,log,1};
    receipt.receipt.ncalls = 1;
    receipt.receipt.calls = &call;
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    run(d,CVM_HINT,0);
    capture.witnesses = &w;
    run(d,CVM_OK,1);
    ++call.selector.limb[1]; run(d,CVM_IDENTITY,0); --call.selector.limb[1];
    ++log[0].key.limb[2]; run(d,CVM_IDENTITY,0); --log[0].key.limb[2];
    log[0].call = 1; run(d,CVM_IDENTITY,0); log[0].call = 0;
    w.naccesses = 2; run(d,CVM_HINT,0); w.naccesses = 1;
    w.ncalls = 0; run(d,CVM_OPERAND,0); w.ncalls = 1;
    args.args = NULL; run(d,CVM_OPERAND,0); args.args = data;
    run(d,CVM_OK,1);
    snos_dispatch_free(d);
    map = saved;
    expect(CVM_HINT); /* EndTx with an unconsumed witness */
    capture.witnesses = NULL;
    receipt.receipt.ncalls = 0;
    receipt.receipt.calls = NULL;
}

/* Seed a single contract syscall request using the calldata span. The
 * program computes its end pointer and a three-cell RC96 stop pointer. */
static void storage_syscalls(void)
{
    SnosMap saved = map;
    BfTx original = tx.tx;
    SnosSite sequence[] = {
        SITE(0,LOAD_NEXT_TX,F(2)), SITE(0,TX_CALLDATA,F(0),F(1)),
        SITE(0,CHECK_TX_HASH,I(77)), ZERO(0,START_TX),
        SITE(0,CHECK_CALL,I(0),I(11),I(12),I(13),I(14)),
        SITE(0,SET_SYSCALL_PTR,I(0),F(0)), SITE(0,STORAGE_SYSCALL,F(0)),
        SITE(0,N_BLOCKS,P(-5,1)),
        SITE(8,CHECK_SYSCALL_END,F(62)), ZERO(8,END_TX),
        SITE(8,FILL_RC96,F(60)),
        SITE(51,CHECK_BLOCK_HASH,P(-13,5))
    };
    size_t capacities[18] = {cap[0],128,13,[10]=3,[15]=4,9,1};
    map.plan.capacity = capacities;
    map.plan.segments = 17;
    map.sites = sequence;
    map.count = sizeof sequence/sizeof *sequence;
    Felt request[5] = {{{0}},{{14080}},{{0}},{{6}},{{31}}};
    CHECK(felt_parse(request,"0x53746f7261676552656164")); /* StorageRead */
    tx.tx.calldata = request;
    tx.tx.calldata_len = 4;
    BfCall call = {.parent=BF_ROOT,.caller={{11}},.contract={{12}},.class_hash={{13}},
                   .selector={{14}},.phase=BF_EXECUTE,.kind=CVM_EXTERNAL,.gas=50000,.failed=1};
    BfCalldata args = {request,4};
    CvmAccess access = {.kind=CVM_ACCESS_READ,.contract={{12}},.key={{6}},.value={{31}},.undone=1};
    BfWitness w = {&args,1,&access,1};
    receipt.receipt.ncalls = 1;
    receipt.receipt.calls = &call;
    capture.witnesses = &w;
    code[2].limb[0] = 0x482680017ffb8000UL; /* [ap++] = [fp-5] + 3 */
    code[7].limb[0] = 7;
    size_t stop = map.plan.words-4;
    CHECK(code[stop].limb[0] == 0x480a7ffb7fff8000UL);
    code[stop].limb[0] = 0x480a803c7fff8000UL; /* return [fp+60] */
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosRun *r = execute(d,CVM_OK,1);
    cell(r,16,4,10); cell(r,16,5,0); cell(r,16,6,31);
    cell(r,10,0,0); cell(r,10,1,1); cell(r,10,2,0);
    snos_free(r);
    --code[7].limb[0]; run(d,CVM_IDENTITY,0); ++code[7].limb[0];
    ++request[0].limb[1]; run(d,CVM_HINT,0); --request[0].limb[1];
    ++request[2].limb[0]; run(d,CVM_OPERAND,0); --request[2].limb[0];
    ++access.key.limb[2]; run(d,CVM_IDENTITY,0); --access.key.limb[2];
    ++access.call; run(d,CVM_IDENTITY,0); --access.call;
    ++access.contract.limb[1]; run(d,CVM_IDENTITY,0); --access.contract.limb[1];
    w.naccesses = 0; run(d,CVM_MISSING,0); w.naccesses = 1;
    CHECK(felt_parse(request,"0x53746f726167655772697465")); /* StorageWrite */
    tx.tx.calldata_len = args.count = 5;
    request[1].limb[0] = 49970;
    access.kind = CVM_ACCESS_WRITE;
    ++access.value.limb[3]; run(d,CVM_IDENTITY,0); --access.value.limb[3];
    r = execute(d,CVM_OK,1);
    cell(r,16,5,0); cell(r,16,6,0);
    snos_free(r);
    snos_dispatch_free(d);
    sequence[8] = (SnosSite)ZERO(8,END_TX); expect(CVM_HINT);
    sequence[8] = (SnosSite)SITE(8,CHECK_SYSCALL_END,F(62));
    sequence[10] = (SnosSite)SITE(8,FILL_RC96,F(0)); expect(CVM_ADDRESS);
    sequence[10] = (SnosSite)SITE(8,FILL_RC96,F(60));
    map.plan.segments = 18;
    code[7].limb[0] = 9;
    w.naccesses = 0;
    --request[1].limb[0];
    CHECK(!snos_dispatch_new(&map,&d));
    r = execute(d,CVM_OK,1);
    cell(r,16,5,49969); cell(r,16,6,1); pointer(r,16,7,17);
    CvmValue end = snos_read(r,(CvmAddr){16,8});
    CHECK(end.kind == CVM_PTR && end.as.p.seg == 17 && end.as.p.off == 1);
    CvmValue error = snos_read(r,(CvmAddr){17,0});
    CHECK(error.kind == CVM_FELT && error.as.f.limb[0] == 0x74206f6620676173UL &&
          error.as.f.limb[1] == 0x4f75);
    snos_free(r);
    snos_dispatch_free(d);
    code[2].limb[0] = 0x4826800180008000UL;
    code[stop].limb[0] = 0x480a7ffb7fff8000UL;
    capture.witnesses = NULL;
    receipt.receipt.ncalls = 0;
    receipt.receipt.calls = NULL;
    tx.tx = original;
    map = saved;
}

/* One real Cairo frame writes the packet end before returning. Use
 * independently encoded selectors and the pinned 0.14.4 debit vectors. */
static void system_calls(void)
{
    SnosMap saved = map;
    BfTx original = tx.tx;
    BfReceipt saved_receipt = receipt.receipt;
    SnosSite sequence[] = {
        SITE(0,LOAD_NEXT_TX,F(2)), SITE(0,TX_CALLDATA,F(0),F(1)),
        SITE(0,CHECK_TX_HASH,I(77)), ZERO(0,START_TX),
        SITE(0,CHECK_CALL,I(0),I(11),I(12),I(13),I(14)),
        SITE(0,SET_SYSCALL_PTR,I(0),F(0)), SITE(0,SYSTEM_CALL,F(0)),
        SITE(8,CHECK_SYSCALL_END,F(62)), ZERO(8,END_TX),
        SITE(51,CHECK_BLOCK_HASH,P(-13,5))
    };
    size_t capacities[19] = {cap[0],128,13,[15]=4,10,2,0};
    map.plan.capacity = capacities;
    map.plan.segments = 17;
    map.sites = sequence;
    map.count = sizeof sequence/sizeof *sequence;
    Felt request[6] = {{{0}},{{90000}},{{90}}};
    CHECK(felt_parse(request,"0x476574426c6f636b48617368"));
    tx.tx.calldata = request;
    tx.tx.calldata_len = 3;
    BfCall calls[] = {
        {.parent=BF_ROOT,.caller={{11}},.contract={{12}},.class_hash={{13}},.selector={{14}},
         .gas=90000,.sierra=1,.phase=BF_EXECUTE,.kind=CVM_EXTERNAL},
        {.parent=0,.caller={{12}},.contract={{23}},.class_hash={{24}},.selector={{25}},
         .gas=8640,.gas_left=1,.sierra=1,.phase=BF_EXECUTE,.kind=CVM_EXTERNAL,.count=1,.result=data}
    };
    BfCalldata args[2] = {{0}};
    CvmAccess access = {.kind=CVM_ACCESS_BLOCK_HASH,.key={{90}},.value={{66}}};
    BfWitness w = {args,1,&access,1};
    BfReceipt *rc = &receipt.receipt;
    rc->ncalls = rc->syscalls = 1;
    rc->calls = calls;
    capture.witnesses = &w;
    code[7].limb[0] = 6;
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosRun *r = execute(d,CVM_OK,1);
    cell(r,16,3,89190); cell(r,16,4,0); cell(r,16,5,66);
    snos_free(r);
    ++access.value.limb[2]; run(d,CVM_IDENTITY,0); --access.value.limb[2];
    ++access.key.limb[0]; run(d,CVM_IDENTITY,0); --access.key.limb[0];
    ++request[2].limb[2]; run(d,CVM_OPERAND,0); --request[2].limb[2];
    ++request[1].limb[0]; run(d,CVM_HINT,0); --request[1].limb[0];
    ++rc->syscalls; run(d,CVM_HINT,0); --rc->syscalls;
    CHECK(felt_parse(request,"0x476574436c617373486173684174"));
    access = (CvmAccess){.kind=CVM_ACCESS_CLASS_HASH,.contract={{90}},.value={{99}}};
    r = execute(d,CVM_OK,1);
    cell(r,16,3,90000); cell(r,16,4,0); cell(r,16,5,99);
    snos_free(r);
    calls->phase = BF_VALIDATE; run(d,CVM_HINT,0); calls->phase = BF_EXECUTE;
    request[2].limb[3] = 1UL<<59; run(d,CVM_OPERAND,0); request[2].limb[3] = 0;
    ++access.key.limb[0]; run(d,CVM_IDENTITY,0); --access.key.limb[0];

    CHECK(felt_parse(request,"0x456d69744576656e74"));
    w.naccesses = 0;
    tx.tx.calldata_len = 6;
    request[3] = request[2];
    code[7].limb[0] = 8;
    BfEvent event = {.contract={{12}}};
    rc->events = &event;
    rc->nevents = 1;
    r = execute(d,CVM_OK,1);
    cell(r,16,6,90000); cell(r,16,7,0);
    snos_free(r);
    ++event.call; run(d,CVM_IDENTITY,0); --event.call;
    ++event.ndata; run(d,CVM_IDENTITY,0); --event.ndata;
    ++request[5].limb[0]; run(d,CVM_ADDRESS,0); --request[5].limb[0];
    ++rc->nevents; run(d,CVM_HINT,0); rc->nevents = 0;
    run(d,CVM_MISSING,0);
    snos_dispatch_free(d);

    /* Assemble a nonempty payload [16:0,16:2) at offsets 3,4. */
    Felt save[8];
    for (size_t i = 0; i < 8; ++i) save[i] = code[2+i];
    code[3].limb[0] = 0;
    code[4].limb[0] = 0x4002800380007fffUL;
    code[5].limb[0] = 0x4826800180008000UL;
    code[6].limb[0] = 2;
    code[7].limb[0] = 0x4002800480007fffUL;
    code[8].limb[0] = 0x4826800180008000UL;
    code[9].limb[0] = 7;
    sequence[6].pc = sequence[7].pc = sequence[8].pc = 10;
    CHECK(felt_parse(request,"0x53656e644d657373616765546f4c31"));
    tx.tx.calldata_len = 3;
    Felt payload[] = {request[0],request[1]};
    BfMessage msg = {.from={{12}},.to={{90}},.count=2,.payload=payload};
    rc->messages = &msg;
    rc->nmessages = 1;
    CHECK(!snos_dispatch_new(&map,&d));
    r = execute(d,CVM_OK,1);
    cell(r,16,5,86030); cell(r,16,6,0);
    snos_free(r);
    ++payload[1].limb[2]; run(d,CVM_IDENTITY,0); --payload[1].limb[2];
    ++msg.to.limb[0]; run(d,CVM_IDENTITY,0); --msg.to.limb[0];
    request[2].limb[2] = 1UL<<32; run(d,CVM_OPERAND,0); request[2].limb[2] = 0;
    ++code[6].limb[0]; run(d,CVM_IDENTITY,0);
    ++code[6].limb[0]; run(d,CVM_OPERAND,0);
    snos_dispatch_free(d);
    for (size_t i = 0; i < 8; ++i) code[2+i] = save[i];
    sequence[6].pc = 0;
    sequence[7].pc = sequence[8].pc = 8;
    rc->nmessages = 0;

    CHECK(felt_parse(request,"0x476574426c6f636b48617368"));
    request[2].limb[0] = 91;
    map.plan.segments = 18;
    code[7].limb[0] = 7;
    CHECK(!snos_dispatch_new(&map,&d));
    r = execute(d,CVM_OK,1);
    cell(r,16,3,89190); cell(r,16,4,1); pointer(r,16,5,17);
    snos_free(r);
    calls->phase = BF_VALIDATE; run(d,CVM_HINT,0); calls->phase = BF_EXECUTE;
    snos_dispatch_free(d);

    SnosSite nested[14];
    for (size_t i = 0; i < 8; ++i) nested[i] = sequence[i];
    nested[8] = (SnosSite)SITE(8,CHECK_CALL,I(1),I(12),I(23),I(24),I(25));
    nested[9] = (SnosSite)SITE(8,CALL_INPUT,I(1),F(3),F(4));
    nested[10] = (SnosSite)SITE(8,SET_SYSCALL_PTR,I(1),F(3));
    nested[11] = (SnosSite)SITE(8,CHECK_SYSCALL_END,F(3));
    nested[12] = sequence[8]; nested[13] = sequence[9];
    map.sites = nested;
    map.count = 14;
    map.plan.segments = 19;
    rc->ncalls = w.ncalls = 2;
    tx.tx.calldata_len = 6;
    code[7].limb[0] = 10;
    CHECK(felt_parse(request,"0x43616c6c436f6e7472616374"));
    request[2].limb[0] = 23;
    request[3].limb[0] = 25;
    CHECK(!snos_dispatch_new(&map,&d));
    r = execute(d,CVM_OK,1);
    cell(r,16,6,1); cell(r,16,7,0); pointer(r,16,8,17); cell(r,17,0,77);
    snos_free(r);
    ++calls[1].gas; run(d,CVM_IDENTITY,0); --calls[1].gas;
    ++calls[1].caller.limb[2]; run(d,CVM_IDENTITY,0); --calls[1].caller.limb[2];
    ++args[1].count; run(d,CVM_IDENTITY,0); --args[1].count;
    ++calls[1].parent; run(d,CVM_MISSING,0); --calls[1].parent;
    ++calls[1].delegate; run(d,CVM_IDENTITY,0);
    snos_dispatch_free(d);

    CHECK(felt_parse(request,"0x4c69627261727943616c6c"));
    request[2].limb[0] = 24;
    calls[1].caller = calls->caller;
    calls[1].contract = calls->contract;
    calls[1].gas = 11340;
    calls[1].failed = 1;
    nested[8] = (SnosSite)SITE(8,CHECK_CALL,I(1),I(11),I(12),I(24),I(25));
    CHECK(!snos_dispatch_new(&map,&d));
    r = execute(d,CVM_OK,1);
    cell(r,16,6,1); cell(r,16,7,1); pointer(r,16,8,17); cell(r,17,0,77);
    Felt suffix;
    CHECK(felt_parse(&suffix,"0x454e545259504f494e545f4641494c4544"));
    CvmValue error = snos_read(r,(CvmAddr){17,1});
    CHECK(error.kind == CVM_FELT && !memcmp(&suffix,&error.as.f,sizeof suffix));
    snos_free(r);
    ++request[2].limb[0]; run(d,CVM_IDENTITY,0); --request[2].limb[0];
    --capacities[17]; run(d,CVM_LIMIT,0);
    snos_dispatch_free(d);
    capture.witnesses = NULL;
    code[7].limb[0] = 9;
    receipt.receipt = saved_receipt;
    tx.tx = original;
    map = saved;
}

/* Exercise the cache independently of the witness. Cairo sees current
 * values and reverts one of two writes whose keys share their low limb.
 * The immutable capture records only the other, net write. */
static void storage_updates(void)
{
    SnosMap saved = map;
    SnosCapture original = capture;
    BfBlock saved_block = block;
    block.chain_id = (Felt){{2,1}};
    block.strk = (Felt){{4,1}};
    SnosRead reads[] = {
        {BF_NONCE,{{2,1}},{{0}},{{13}}},
        {BF_STORAGE,{{2}},{{128}},{{0}}},
        {BF_STORAGE,{{2}},{{0}},{{132}}},
        {BF_CLASS_HASH,{{2,1}},{{0}},{{103}}},
        {BF_NONCE,{{1}},{{0}},{{0}}},
        {BF_CLASS_HASH,{{2}},{{0}},{{0}}},
        {BF_STORAGE,{{1}},{{90}},{{0}}},
        {BF_NONCE,{{2}},{{0}},{{0}}},
        {BF_CLASS_HASH,{{1}},{{0}},{{0}}},
        {BF_STORAGE,{{2,1}},{{4}},{{81}}},
        {BF_STORAGE,{{2,1}},{{4,1}},{{82}}}
    };
    SnosWrite writes[] = {
        {.space=BF_STORAGE,.address={{1}},.key={{90}},.after={{66}}},
        {.space=BF_STORAGE,.address={{2}},.key={{128}},.after={{132}}},
        {.space=BF_STORAGE,.address={{2}},.before={{132}},.after={{133}}},
        {.space=BF_STORAGE,.address={{2,1}},.key={{4}},.before={{81}},.after={{86}}}
    };
    SnosSite sequence[] = {
        ZERO(0,INITIALIZE_STATE_CHANGES), ZERO(0,DICT_NEW),
        SITE(0,CHAIN,P(0,0),P(0,8)),
        ZERO(8,INITIALIZE_CLASS_HASHES), ZERO(8,DICT_NEW),
        SITE(8,WRITE_OLD_BLOCK,I(90),I(66)),
        SITE(8,LOAD_NEXT_TX,F(1)), SITE(8,CHECK_TX_HASH,I(77)), ZERO(8,START_TX),
        SITE(8,CACHE_STORAGE_READ,I(1),I(90),I(66)),
        SITE(8,CACHE_STORAGE_READ,P(0,0),I(4),I(81)),
        SITE(8,WRITE_STORAGE,F(0),P(0,0),I(4),I(85),F(2),F(3)),
        SITE(8,CACHE_STORAGE_READ,P(0,0),I(4),I(85)),
        SITE(8,WRITE_STORAGE,F(0),P(0,0),I(4),I(86),F(4),F(5)),
        SITE(8,DUMMY_OUTPUTS,F(6)),
        SITE(8,WRITE_STORAGE,F(0),P(0,0),P(0,8),I(99),F(7),F(8)),
        SITE(8,PREPARE_REVERT,F(0),P(0,0),F(9)),
        SITE(8,READ_REVERT,P(0,8),F(10)), SITE(8,WRITE_REVERT,P(0,8),F(7)),
        SITE(8,CACHE_STORAGE_READ,P(0,0),P(0,8),I(82)),
        SITE(8,CACHE_STORAGE_READ,P(0,0),I(4),I(86)),
        ZERO(8,END_TX),
        SITE(8,ALIAS_COUNTER,F(11)), SITE(8,READ_ALIAS,I(128),F(12)),
        SITE(8,WRITE_ALIAS,I(128),F(11)), SITE(8,READ_ALIAS,I(128),F(13)),
        SITE(8,UPDATE_ALIAS_COUNTER,I(133)), SITE(8,ALIAS_COUNTER,F(14)),
        SITE(51,CHECK_BLOCK_HASH,P(-13,5))
    };
    capture.os_reads = reads;
    capture.nos = sizeof reads/sizeof *reads;
    capture.writes = writes;
    capture.nwrites = sizeof writes/sizeof *writes;
    map.read_limit = capture.nos;
    map.key_limit = 8; /* three contracts and five distinct slots */
    map.sites = sequence;
    map.count = sizeof sequence/sizeof *sequence;
    size_t capacities[26] = {cap[0],128,13,[15]=4,[17]=3,[19]=3,[21]=3,[22]=9,[24]=3};
    map.plan.capacity = capacities;
    map.plan.segments = 26;
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosRun *r = execute(d,CVM_OK,1);
    CHECK(snos_dispatch_progress(d).keys == map.key_limit);
    cell(r,1,15,81); pointer(r,1,16,21); cell(r,1,17,85); pointer(r,1,18,21);
    pointer(r,1,19,24); pointer(r,24,0,25); cell(r,24,1,0); cell(r,24,2,0);
    cell(r,1,20,82); pointer(r,1,21,21); pointer(r,1,22,21); cell(r,1,23,99);
    cell(r,1,24,132); cell(r,1,25,0); cell(r,1,26,132); cell(r,1,27,133);
    snos_free(r);
    CHECK(reads[2].value.limb[0] == 132 && reads[9].value.limb[0] == 81 &&
          reads[10].value.limb[0] == 82);
    ++reads[10].key.limb[1]; run(d,CVM_MISSING,0); --reads[10].key.limb[1];
    ++reads[10].value.limb[0]; run(d,CVM_IDENTITY,0); --reads[10].value.limb[0];
    ++writes[3].after.limb[1]; run(d,CVM_OK,0); --writes[3].after.limb[1];
    --capture.nwrites; run(d,CVM_OK,0); ++capture.nwrites;
    snos_free(execute(d,CVM_OK,1));
    snos_dispatch_free(d);
    --map.key_limit; expect(CVM_LIMIT); ++map.key_limit;
    map.key_limit = 65536;
    CHECK(!snos_dispatch_new(&map,&d));
    snos_free(execute(d,CVM_OK,1));
    snos_free(execute(d,CVM_OK,1));
    snos_dispatch_free(d);
    map.key_limit = 8;
    sequence[5].refs[0] = (SnosRef)I(91); expect(CVM_IDENTITY);
    sequence[5].refs[0] = (SnosRef)I(90);
    sequence[11].refs[0] = (SnosRef)F(60); expect(CVM_HINT);
    sequence[11].refs[0] = (SnosRef)F(0);
    sequence[16] = (SnosSite)ZERO(8,ENTER_SCOPE); expect(CVM_HINT);
    sequence[16] = (SnosSite)SITE(8,PREPARE_REVERT,F(0),P(0,0),F(9));
    sequence[24] = (SnosSite)ZERO(8,INITIALIZE_ALIAS_COUNTER);
    expect(CVM_ASSERT);
    /* A previously empty alias counter transitions through 128. */
    reads[2].value = writes[2].before = (Felt){{0}};
    writes[2].after = (Felt){{129}};
    writes[1].after = (Felt){{128}};
    sequence[22] = (SnosSite)ZERO(8,INITIALIZE_ALIAS_COUNTER);
    sequence[24] = (SnosSite)SITE(8,WRITE_ALIAS,I(128),I(128));
    sequence[26] = (SnosSite)SITE(8,UPDATE_ALIAS_COUNTER,I(129));
    CHECK(!snos_dispatch_new(&map,&d));
    r = execute(d,CVM_OK,1);
    cell(r,1,26,128); cell(r,1,27,129);
    snos_free(r);
    snos_dispatch_free(d);
    map = saved;
    capture = original;
    block = saved_block;
}

/* All addresses come from OS reads, including the read-only account
 * (2). The compiled class has the same numeric key as that account.
 * Another contract shares its low 64 bits. Scramble the visitor order. */
static void state_dictionaries(void)
{
    SnosRead reads[] = {
        {BF_NONCE,{{2,1}},{{0}},{{13}}},
        {BF_COMPILED_HASH,{{2}},{{0}},{{801}}},
        {BF_STORAGE,{{2}},{{0}},{{132}}},
        {BF_CLASS_HASH,{{2,1}},{{0}},{{103}}},
        {BF_NONCE,{{1}},{{0}},{{11}}},
        {BF_CLASS_HASH,{{2}},{{0}},{{102}}},
        {BF_STORAGE,{{1}},{{90}},{{0}}},
        {BF_NONCE,{{2}},{{0}},{{12}}},
        {BF_CLASS_HASH,{{1}},{{0}},{{101}}},
        {BF_STORAGE,{{2,1}},{{4}},{{81}}},
        {BF_STORAGE,{{2,1}},{{4,1}},{{82}}}
    };
    SnosWrite writes[] = {
        {.space=BF_STORAGE,.address={{1}},.key={{90}},.after={{66}}},
        {.space=BF_NONCE,.address={{2,1}},.before={{13}},.after={{14}}},
        {.space=BF_COMPILED_HASH,.address={{2}},.before={{801}},.after={{802}}}
    };
    SnosSite state_sites[] = {
        ZERO(0,INITIALIZE_STATE_CHANGES), ZERO(0,DICT_NEW),
        SITE(0,CHAIN,P(0,0),P(0,8)),
        SITE(0,STATE_ENTRY,F(0),I(1),F(1)),
        SITE(0,STATE_ENTRY,F(0),I(2),F(2)),
        SITE(0,STATE_ENTRY,F(0),P(0,0),F(3)),
        ZERO(8,INITIALIZE_CLASS_HASHES), ZERO(8,DICT_NEW),
        SITE(8,DICT_READ,F(63),I(2),F(4)),
        SITE(8,ALIAS_COUNTER,F(5)),
        SITE(51,CHECK_BLOCK_HASH,P(-13,5))
    };
    input.count = decoded.request.count = 0;
    block.chain_id = (Felt){{2,1}};
    capture = (SnosCapture){.os_reads=reads, .nos=sizeof reads/sizeof *reads,
                            .writes=writes, .nwrites=sizeof writes/sizeof *writes};
    map.read_limit = capture.nos;
    map.sites = state_sites;
    map.count = sizeof state_sites/sizeof *state_sites;
    for (int i = 16; i <= 21; ++i) cap[i] = i%2 ? 3 : 0;
    cap[22] = 9;
    cap[23] = 3;

    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    run(d,CVM_OK,1);
    for (size_t i = 0; i < capture.nos; ++i) {
        SnosRead original = reads[i];
        reads[i] = reads[(i+1)%capture.nos];
        run(d,CVM_IDENTITY,0);
        reads[i] = original;
    }
    reads[0].space = BF_DECLARED; run(d,CVM_OPERAND,0); reads[0].space = BF_NONCE;
    ++reads[0].key.limb[0]; run(d,CVM_OPERAND,0); --reads[0].key.limb[0];
    ++reads[0].address.limb[0]; run(d,CVM_MISSING,0); --reads[0].address.limb[0];
    ++reads[2].key.limb[0]; run(d,CVM_MISSING,0); --reads[2].key.limb[0];
    reads[2].key.limb[3] = 1UL<<59; run(d,CVM_OPERAND,0); reads[2].key.limb[3] = 0;
    reads[5].value.limb[3] = ~0UL; run(d,CVM_OPERAND,0); reads[5].value.limb[3] = 0;
    ++writes[0].after.limb[0]; run(d,CVM_IDENTITY,0); --writes[0].after.limb[0];
    ++writes[1].before.limb[1]; run(d,CVM_IDENTITY,0); --writes[1].before.limb[1];
    ++writes[2].address.limb[0]; run(d,CVM_MISSING,0); --writes[2].address.limb[0];
    writes[2] = writes[0]; run(d,CVM_IDENTITY,0);
    capture.nwrites = 0; run(d,CVM_MISSING,0);
    capture.nwrites = 2;
    run(d,CVM_OK,1);
    snos_dispatch_free(d);

    --map.read_limit; expect(CVM_LIMIT); ++map.read_limit;
    --map.key_limit; expect(CVM_LIMIT); ++map.key_limit;
    --cap[21]; expect(CVM_LIMIT); ++cap[21];
    state_sites[8] = (SnosSite)SITE(8,STATE_ENTRY,F(63),I(2),F(4));
    expect(CVM_HINT);
    state_sites[8] = (SnosSite)SITE(8,STATE_ENTRY,F(0),I(3),F(4));
    expect(CVM_MISSING);
    state_sites[8] = (SnosSite)SITE(8,STATE_ENTRY,F(60),I(2),F(4));
    expect(CVM_HINT);
    state_sites[8] = (SnosSite)SITE(8,DICT_READ,F(63),I(3),F(4));
    expect(CVM_MISSING);
    state_sites[6] = (SnosSite)ZERO(8,INITIALIZE_STATE_CHANGES);
    expect(CVM_HINT);
    state_sites[0] = (SnosSite)ZERO(0,INITIALIZE_CLASS_HASHES);
    expect(CVM_HINT);
}

int main(void)
{
    program();
    SnosDispatch *d;
    CHECK(snos_dispatch_new(NULL,&d) == CVM_OPERAND && !d);
    CHECK(snos_dispatch_new(&map,NULL) == CVM_OPERAND);
    map.scope_limit = 0;
    CHECK(snos_dispatch_new(&map,&d) == CVM_OPERAND && !d);
    map.scope_limit = 3;
    map.key_limit = SIZE_MAX;
    CHECK(snos_dispatch_new(&map,&d) == CVM_LIMIT && !d);
    map.key_limit = 4;
    invalid((SnosSite)ZERO(0,OP_END));
    invalid((SnosSite)ZERO(1,ENTER_SCOPE)); /* unsorted */
    invalid((SnosSite)ZERO(cap[0],ENTER_SCOPE));
    invalid((SnosSite)SITE(0,N_BLOCKS,I(3)));
    invalid((SnosSite)SITE(0,N_BLOCKS,F(32768)));
    invalid((SnosSite)SITE(0,CHECK_KEY,I(-1)));
    invalid((SnosSite)SITE(0,N_BLOCKS,F(0),F(1)));
    invalid((SnosSite)SITE(0,DICT_WRITE,F(1),I(2)));

    CHECK(!snos_dispatch_new(&map,&d));
    SnosProvider p = snos_dispatch_provider(d);
    SnosPlan plan;
    SnosHints hints;
    CHECK(p.prepare(d,NULL,&decoded,&capture,&plan,&hints));
    decoded.request.version = "0.14.3";
    CHECK(p.prepare(d,&input,&decoded,&capture,&plan,&hints));
    decoded.request.version = "0.14.4";
    ++block.number;
    CHECK(p.prepare(d,&input,&decoded,&capture,&plan,&hints));
    --block.number;
    capture.count = 0;
    CHECK(p.prepare(d,&input,&decoded,&capture,&plan,&hints));
    capture.count = 1;
    /* Prepared dispatchers own sites and must be reusable after any failure. */
    SnosSite original = sites[0];
    sites[0] = (SnosSite)ZERO(0,OP_END);
    run(d,CVM_OK,1);
    sites[0] = original;
    ++receipt.receipt.hash.limb[3]; run(d,CVM_IDENTITY,0); --receipt.receipt.hash.limb[3];
    ++want.fee.limb[0]; run(d,CVM_IDENTITY,0); --want.fee.limb[0];
    ++input.block_hash.limb[0]; run(d,CVM_IDENTITY,0); --input.block_hash.limb[0];
    ++data[0].limb[0]; run(d,CVM_IDENTITY,0); --data[0].limb[0];
    tx.tx.query=1; run(d,CVM_HINT,0); tx.tx.query=0;
    tx.tx.calldata=NULL; run(d,CVM_OPERAND,0); tx.tx.calldata=data;
    aliases[1]=aliases[0];
    capture.nos=2; run(d,CVM_IDENTITY,0);
    capture.nos=0; run(d,CVM_MISSING,0);
    capture.nos=1;
    run(d,CVM_OK,1);
    snos_dispatch_free(d);

    replace(SNOS_N_BLOCKS,(SnosSite)SITE(0,N_BLOCKS,F(-1)),CVM_ADDRESS);
    replace(SNOS_N_BLOCKS,(SnosSite)SITE(0,N_BLOCKS,P(-13,0)),CVM_ADDRESS);
    replace(SNOS_N_BLOCKS,(SnosSite)SITE(0,N_BLOCKS,F(-14)),CVM_ADDRESS);
    replace(SNOS_N_TXS,(SnosSite)SITE(0,N_BLOCKS,P(1,0)),CVM_OPERAND);
    replace(SNOS_OLD_HASH,(SnosSite)SITE(0,OLD_HASH,I(91),F(6)),CVM_IDENTITY);
    replace(SNOS_CHECK_KEY,(SnosSite)SITE(0,CHECK_KEY,I(127)),CVM_ASSERT);
    replace(SNOS_CHECK_KEY,(SnosSite)SITE(0,CHECK_KEY,F(37)),CVM_MISSING);
    replace(SNOS_START_TX,(SnosSite)ZERO(0,END_TX),CVM_HINT);
    replace(SNOS_CHECK_TX_HASH,(SnosSite)ZERO(0,END_TX),CVM_HINT);
    replace(SNOS_ENTER_LOOP,(SnosSite)ZERO(0,EXIT_SCOPE),CVM_HINT);
    replace(SNOS_ENTER_LOOP,(SnosSite)SITE(0,ENTER_LOOP,I(1)),CVM_HINT);
    replace(SNOS_ENTER_LOOP,(SnosSite)SITE(0,ENTER_LOOP,I(3)),CVM_HINT);
    replace(SNOS_DICT_UPDATE,(SnosSite)SITE(4,DICT_UPDATE,F(0),I(0),I(9),I(1)),CVM_HINT);
    replace(SNOS_DICT_UPDATE,(SnosSite)SITE(4,DICT_UPDATE,F(60),I(0),I(8),I(1)),CVM_ASSERT);
    replace(SNOS_DICT_UPDATE_PTR,(SnosSite)SITE(8,DICT_UPDATE_PTR,F(63),F(0)),CVM_HINT);
    replace(SNOS_SQUASH,(SnosSite)SITE(6,SQUASH,F(0),I(8),I(3),F(25),F(26)),CVM_ASSERT);
    replace(SNOS_SQUASH_SKIP,(SnosSite)SITE(6,SQUASH_DELTA,F(28)),CVM_HINT);
    replace(SNOS_SQUASH_USED,(SnosSite)SITE(6,SQUASH_USED,I(2)),CVM_ASSERT);
    replace(SNOS_SQUASH_DELTA,(SnosSite)ZERO(6,SQUASH_DONE),CVM_ASSERT);
    replace(SNOS_SQUASH_DELTA,(SnosSite)ZERO(6,SQUASH_ASSERT_EMPTY),CVM_ASSERT);
    --map.key_limit; expect(CVM_LIMIT); ++map.key_limit;
    --map.squash_limit; expect(CVM_LIMIT); ++map.squash_limit;
    --map.scope_limit; expect(CVM_LIMIT); ++map.scope_limit;
    --map.hint_limit; expect(CVM_LIMIT); ++map.hint_limit;
    --map.plan.segments; expect(CVM_LIMIT); ++map.plan.segments;
    --cap[18]; expect(CVM_LIMIT); ++cap[18];
    /* A clean VM return alone must not authorize consumption. */
    --map.count; expect(CVM_OK); ++map.count;
    ++map.plan.segments; expect(CVM_OK); --map.plan.segments;
    replace(SNOS_END_TX,(SnosSite)ZERO(0,ENTER_SCOPE),CVM_OK);
    replace(SNOS_END_TX,(SnosSite)SITE(0,FEE,F(20)),CVM_OK);
    /* Sparse table reset after a failure with a large reservation. */
    map.key_limit = 65536;
    CHECK(!snos_dispatch_new(&map,&d));
    run(d,CVM_OK,1);
    ++want.fee.limb[0]; run(d,CVM_IDENTITY,0); --want.fee.limb[0];
    run(d,CVM_OK,1);
    snos_dispatch_free(d);
    map.key_limit = 4;
    transaction_fields();
    call_witness();
    storage_syscalls();
    system_calls();
    storage_updates();
    state_dictionaries();
    puts("dispatch ok");
}
