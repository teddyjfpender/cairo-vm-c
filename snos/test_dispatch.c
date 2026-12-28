/* Synthetic Cairo 0 program. Inputs are native structs. No serialized
 * witness, transaction simulator or mock VM is used in this test. */
#include "dispatch.h"
#include <stdio.h>
#include <stdlib.h>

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

static void run(SnosDispatch *d, CvmError expected, int complete)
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
        CHECK(!r && progress.site < COUNT);
        return;
    }
    CHECK(r && (!p.finish(d,r)) == complete);
    CHECK(p.finish(d,r));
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
    call_witness();
    state_dictionaries();
    puts("dispatch ok");
}
