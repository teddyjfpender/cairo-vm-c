/* Public Cairo 0 programs, run both by the checked VM and the class loop. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "starknet_0_14_4.h"
#include "legacy_cases.h"

#define N(x) (sizeof(x)/sizeof *(x))
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"legacy:%d: %s\n",__LINE__,#x); abort(); } } while (0)
#define BUILD(c) do { \
    CHECK(!cvm_legacy_compile(engine,c##_words,N(c##_words),c##_hints,N(c##_hints), \
          c##_entries,N(c##_entries),classes+c,NULL)); \
    CHECK(cvm_class_legacy(classes[c])); \
} while (0)

enum { test = 1, other, account, token, block, proxy, security, tx, modern, typed, end };
static CvmClass *classes[end];
static CvmWorker *worker;
static CvmRequest request;
static CvmReceipt receipt;
static CvmWord balance;
static CvmBlockInfo block_info;
static CvmTxInfo tx_info;
static Felt args[16];

static Felt word(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

static int storage(void *ctx, const Felt *contract, const Felt *key, Felt *value)
{
    (void)ctx;
    (void)key;
    *value = word(contract->limb[0] == proxy ? other : balance);
    return CVM_HOST_OK;
}

static int class_hash(void *ctx, const Felt *contract, Felt *hash)
{
    (void)ctx;
    *hash = word(contract->limb[0] < end ? contract->limb[0] : 0);
    return CVM_HOST_OK;
}

static int code(void *ctx, const Felt *hash, CvmCode *out)
{
    CvmWord i;
    (void)ctx;
    i = hash->limb[0];
    if (!i || i >= end) return CVM_HOST_NONE;
    out->image = classes[i];
    out->metering = i == modern ? CVM_BY_GAS : CVM_BY_STEPS;
    out->shown = 0;
    return CVM_HOST_OK;
}

static void setup(CvmEngine *engine)
{
    static CvmCallbacks host;
    CvmEntry entries[2];
    CvmHint hint;
    /* A Cairo 1 function that returns its calldata unchanged. */
    static const Felt echo[] = {
        {{0x480a7ffa7fff8000UL,0,0,0}}, {{0x480a7ffb7fff8000UL,0,0,0}},
        {{0x480680017fff8000UL,0,0,0}}, {{0,0,0,0}},
        {{0x480a7ffc7fff8000UL,0,0,0}}, {{0x480a7ffd7fff8000UL,0,0,0}},
        {{0x208b7fff7fff7ffeUL,0,0,0}},
        /* A second entry uses CallContract(calldata[0], calldata[1], []).
         * Forward the gas, status and result pointers from its response. */
        {{0x480680017fff8000UL,0,0,0}}, {{0x436f6e7472616374UL,0x43616c6cUL,0,0}},
        {{0x400280007ffb7fffUL,0,0,0}}, {{0x400380017ffb7ffaUL,0,0,0}},
        {{0x480280007ffc8000UL,0,0,0}}, {{0x400280027ffb7fffUL,0,0,0}},
        {{0x480280017ffc8000UL,0,0,0}}, {{0x400280037ffb7fffUL,0,0,0}},
        {{0x400380047ffb7ffdUL,0,0,0}}, {{0x400380057ffb7ffdUL,0,0,0}},
        {{0x480280067ffb8000UL,0,0,0}}, {{0x482680017ffb8000UL,0,0,0}},
        {{10,0,0,0}}, {{0x480280077ffb8000UL,0,0,0}},
        {{0x480280087ffb8000UL,0,0,0}}, {{0x480280097ffb8000UL,0,0,0}},
        {{0x208b7fff7fff7ffeUL,0,0,0}}
    };
    BUILD(test);
    BUILD(other);
    BUILD(account);
    BUILD(token);
    BUILD(block);
    BUILD(proxy);
    BUILD(security);
    BUILD(tx);
    memset(entries,0,sizeof entries);
    entries[0].selector = word(1);
    entries[1].selector = word(2);
    entries[0].kind = entries[1].kind = CVM_EXTERNAL;
    entries[1].pc = 7;
    memset(&hint,0,sizeof hint);
    hint.pc = 17;
    hint.kind = CVM_SYSCALL;
    hint.args[0].kind = CVM_ADD_IMM;
    hint.args[0].a.fp = 1;
    hint.args[0].a.offset = -5;
    CHECK(!cvm_class_compile(engine,echo,N(echo),&hint,1,entries,2,classes+modern,NULL));
    CHECK(!cvm_class_legacy(classes[modern]));
    host.storage = storage;
    host.class_hash = class_hash;
    host.class_code = code;
    host.deploy_address = cvm_deploy_address;
    request.rules = &starknet_0_14_4;
    request.host = &host;
    request.args = args;
    request.steps = 100000;
    request.gas = 1000000;
    request.caller = word(12);
    request.mode = CVM_EXECUTE;
    request.kind = CVM_EXTERNAL;
    block_info.number = 155;
    block_info.timestamp = 4343;
    block_info.sequencer = word(99);
    request.block = &block_info;
    tx_info.chain_id = word(203);
    tx_info.version = word(1);
    tx_info.hash = word(98);
    tx_info.account = word(88);
    request.tx = &tx_info;
}

static void run(int id, Felt selector, size_t n, CvmStatus status, int line)
{
    request.selector = selector;
    request.contract = request.class_hash = word((CvmWord)id);
    CHECK(code(NULL,&request.class_hash,&request.code) == CVM_HOST_OK);
    request.count = n;
    if (cvm_worker_call(worker,&request,&receipt) != status) {
        fprintf(stderr,"legacy:%d: got %d wanted %d, reason %d, error %d, pc %lu, call %lu\n",
                line,receipt.status,status,receipt.failure.reason,receipt.failure.error,
                receipt.failure.pc,receipt.failure.call);
        abort();
    }
    if (status == CVM_RETURNED && id != modern) {
        CHECK(receipt.total.steps == receipt.by_steps.steps);
        CHECK(receipt.total.steps && !receipt.gas_used);
        CHECK(receipt.total.syscall_count == CVM_SYS_WITH_LEGACY);
    }
}
#define OK(id,name,n) run(id,name,n,CVM_RETURNED,__LINE__)
#define FAIL(id,name,n) run(id,name,n,CVM_ENDED,__LINE__)
#define USED(name,n) CHECK(receipt.total.syscalls[CVM_SYS_##name].count == (n))
#define RESULT(n) CHECK(receipt.result_count == 1 && receipt.result[0].limb[0] == (n))

static void state(void)
{
    CvmWord steps;
    args[0] = word(42);
    OK(test,test_return_result,1);
    RESULT(42);
    steps = receipt.total.steps;
    request.steps = steps-1;
    FAIL(test,test_return_result,1);
    CHECK(receipt.failure.reason == CVM_WHY_STEPS);
    request.steps = steps;
    OK(test,test_return_result,1);
    request.steps = 100000;
    OK(test,test_test_builtins,0);
    CHECK(receipt.total.builtins[CVM_PEDERSEN] == 1);
    args[0] = word(81);
    OK(test,test_sqrt,1);
    args[0] = args[1] = word(15);
    OK(test,test_bitwise_and,2);
    CHECK(receipt.total.builtins[CVM_BITWISE] == 1);
    OK(test,test_test_ec_op,0);
    CHECK(receipt.total.builtins[CVM_EC_OP]);
    args[0] = word(19);
    args[1] = word(55);
    OK(test,test_test_storage_read_write,2);
    RESULT(55);
    USED(STORAGE_READ,1);
    USED(STORAGE_WRITE,1);
    OK(test,test_read_write_read,0);
    USED(STORAGE_READ,2);
    USED(STORAGE_WRITE,1);
    FAIL(test,test_write_and_revert,2);
    CHECK(receipt.failure.reason == CVM_WHY_VM);
    OK(test,test_read_write_read,0);
    args[0] = word(6);
    OK(test,test_send_message,1);
    CHECK(receipt.message_count == 1);
    CHECK(receipt.total.syscalls[CVM_SYS_SEND_MESSAGE_TO_L1].items == 2);
    args[0] = word(2);
    args[1] = word(1);
    args[2] = word(7);
    args[3] = word(1);
    args[4] = word(8);
    OK(test,test_test_emit_events,5);
    CHECK(receipt.event_count == 2);
    USED(EMIT_EVENT,2);
    args[0] = word(other);
    OK(test,test_test_replace_class,1);
    USED(REPLACE_CLASS,1);
    args[0] = word(test);
    args[1] = word(123);
    args[2] = word(2);
    args[3] = word(15);
    args[4] = word(45);
    args[5] = word(0);
    OK(test,test_test_deploy,6);
    USED(DEPLOY,1);
    USED(STORAGE_WRITE,1);
    CHECK(receipt.calls == 2 && receipt.total.syscalls[CVM_SYS_DEPLOY].items == 2);
}

static void calls(void)
{
    const CvmCall *child;
    CvmWord steps;
    args[0] = word(other);
    args[1] = other_foo;
    args[2] = word(0);
    OK(block,block___execute__,3);
    request.mode = CVM_VALIDATE;
    OK(block,block___validate__,3);
    OK(account,account___validate__,3);
    CHECK(!receipt.result_count);
    FAIL(account,account___execute__,3);
    CHECK(receipt.failure.reason == CVM_WHY_VALIDATE);
    request.mode = CVM_EXECUTE;
    OK(account,account___execute__,3);
    RESULT(234);
    USED(CALL_CONTRACT,1);
    CHECK(receipt.calls == 2);
    steps = receipt.total.steps;
    request.steps = steps-1;
    FAIL(account,account___execute__,3);
    CHECK(receipt.failure.reason == CVM_WHY_STEPS);
    request.steps = steps;
    OK(account,account___execute__,3);
    request.steps = 100000;
    OK(test,test_test_delegate_call,3);
    RESULT(234);
    USED(DELEGATE_CALL,1);
    child = cvm_call_at(worker,1);
    CHECK(child && child->contract.limb[0] == test && child->caller.limb[0] == 12);
    OK(test,test_test_library_call,3);
    RESULT(234);
    USED(LIBRARY_CALL,1);
    OK(proxy,other_foo,0);
    RESULT(234);
    USED(LIBRARY_CALL,1);
    args[1] = other_test_l1_handler_storage_write;
    args[2] = word(3);
    args[3] = word(8);
    args[4] = word(9);
    args[5] = word(10);
    OK(test,test_test_delegate_l1_handler,6);
    USED(DELEGATE_L1_HANDLER,1);
    USED(STORAGE_WRITE,1);
    OK(test,test_test_library_call_l1_handler,6);
    USED(LIBRARY_CALL_L1_HANDLER,1);
    USED(STORAGE_WRITE,1);
    request.kind = CVM_L1_HANDLER;
    OK(other,other_test_l1_handler_storage_write,3);
    USED(STORAGE_WRITE,1);
    request.kind = CVM_EXTERNAL;
    args[0] = word(modern);
    args[1] = word(1);
    args[2] = word(1);
    args[3] = word(100);
    OK(test,test_test_call_contract,4);
    RESULT(100);
    child = cvm_call_at(worker,1);
    CHECK(child && child->metering == CVM_BY_STEPS);
    args[0] = word(other);
    args[1] = other_foo;
    OK(modern,word(2),2);
    RESULT(234);
    child = cvm_call_at(worker,1);
    CHECK(child && child->metering == CVM_BY_STEPS && !child->gas_used);
    CHECK(receipt.by_steps.steps == child->own.steps && receipt.gas_used);
}

static void info(void)
{
    args[0] = request.caller;
    OK(test,test_test_get_caller_address,1);
    USED(GET_CALLER_ADDRESS,1);
    args[0] = word(test);
    OK(test,test_test_get_contract_address,1);
    USED(GET_CONTRACT_ADDRESS,1);
    args[0] = block_info.sequencer;
    OK(test,test_test_get_sequencer_address,1);
    USED(GET_SEQUENCER_ADDRESS,1);
    request.mode = CVM_VALIDATE;
    FAIL(test,test_test_get_sequencer_address,1);
    CHECK(receipt.failure.reason == CVM_WHY_VALIDATE);
    args[0] = word(100);
    OK(test,test_test_get_block_number,1);
    USED(GET_BLOCK_NUMBER,1);
    args[0] = word(3600);
    OK(test,test_test_get_block_timestamp,1);
    USED(GET_BLOCK_TIMESTAMP,1);
    request.mode = CVM_EXECUTE;
    args[0] = tx_info.version;
    args[1] = tx_info.account;
    args[2] = tx_info.max_fee;
    args[3] = tx_info.hash;
    args[4] = tx_info.chain_id;
    args[5] = tx_info.nonce;
    OK(test,test_test_get_tx_info,6);
    USED(GET_TX_INFO,1);
    USED(STORAGE_WRITE,3);
    request.kind = CVM_L1_HANDLER;
    args[0] = word(16);
    OK(tx,tx_l1_write,1);
    USED(GET_TX_SIGNATURE,1);
    USED(GET_TX_INFO,1);
    USED(STORAGE_WRITE,8);
    request.kind = CVM_EXTERNAL;
}

static void erc20(void)
{
    args[0] = word(300);
    OK(token,token_balanceOf,1);
    CHECK(receipt.result_count == 2 && !receipt.result[0].limb[0] && !receipt.result[1].limb[0]);
    balance = 2;
    args[1] = word(1);
    args[2] = word(0);
    OK(token,token_transfer,3);
    USED(EMIT_EVENT,1);
    USED(STORAGE_WRITE,4);
    balance = 0;
}

/* The first hint allocates a destination at [fp]. The others run after
 * ap += 1, with input words in calldata and nine fresh locals. Read these
 * through the public witness API: no instruction fills a missing hint result. */
typedef struct {
    CvmValue local[9], span[8];
    int seen;
} Results;

static int observe(void *ctx, const CvmWitness *w)
{
    Results *got;
    CvmAddr at = {1,6};
    CvmValue ptr;
    size_t i;
    got = ctx;
    ++got->seen;
    ptr = cvm_read(w->memory,at);
    CHECK(ptr.kind == CVM_PTR);
    for (i = 0; i < N(got->span); ++i, ++ptr.as.p.off)
        got->span[i] = cvm_read(w->memory,ptr.as.p);
    for (i = 0; i < N(got->local); ++i) {
        ++at.off;
        got->local[i] = cvm_read(w->memory,at);
    }
    return CVM_HOST_OK;
}

static CvmExpr input(int i)
{
    CvmExpr r;
    memset(&r,0,sizeof r);
    r.kind = CVM_DOUBLE;
    r.a.fp = 1;
    r.a.offset = -3;
    r.b.offset = i;
    return r;
}

static CvmExpr output(int i)
{
    CvmExpr r;
    memset(&r,0,sizeof r);
    r.kind = CVM_DEREF;
    r.a.offset = i;
    return r;
}

static CvmLegacyHint op(CvmLegacyKind kind)
{
    CvmLegacyHint h;
    memset(&h,0,sizeof h);
    h.kind = kind;
    h.pc = 2;
    return h;
}

static Results evaluate(CvmEngine *engine, CvmLegacyHint *h, size_t n, CvmStatus status, int line)
{
    static const Felt code_words[] = {
        {{0x040780017fff7fffUL,0,0,0}}, {{1,0,0,0}}, /* ap += 1 */
        {{0x040780017fff7fffUL,0,0,0}}, {{9,0,0,0}}, /* ap += 9 */
        {{0x480280007ffb8000UL,0,0,0}},              /* syscall stop */
        {{0x480280017ffb8000UL,0,0,0}},              /* range-check stop */
        {{0x480680017fff8000UL,0,0,0}}, {{0,0,0,0}}, /* empty retdata */
        {{0x480a7ffd7fff8000UL,0,0,0}}, {{0x208b7fff7fff7ffeUL,0,0,0}}
    };
    const CvmCallbacks *saved;
    CvmCallbacks callbacks;
    CvmEntry e;
    CvmLegacyHint hints[12];
    Results got;
    CHECK(n < N(hints));
    hints[0] = op(CVM_LEGACY_ALLOC);
    hints[0].pc = 0;
    memcpy(hints+1,h,n*sizeof *h);
    memset(&e,0,sizeof e);
    e.kind = CVM_EXTERNAL;
    e.selector = word(1);
    e.count = 1;
    e.builtins[0] = CVM_RANGE128;
    CHECK(cvm_legacy_compile(engine,code_words,N(code_words),hints,n+1,&e,1,
                             classes+typed,NULL) == CVM_OK);
    memset(&got,0,sizeof got);
    saved = request.host;
    callbacks = *saved;
    callbacks.context = &got;
    callbacks.witness = observe;
    request.host = &callbacks;
    run(typed,word(1),N(args),status,line);
    request.host = saved;
    CHECK(got.seen == 1);
    if (status == CVM_ENDED)
        CHECK(receipt.failure.reason == CVM_WHY_VM && receipt.failure.pc == 2);
    cvm_class_destroy(classes[typed]);
    classes[typed] = NULL;
    return got;
}

#define EVAL(h) evaluate(engine,&(h),1,CVM_RETURNED,__LINE__)
#define REJECT(h) (void)evaluate(engine,&(h),1,CVM_ENDED,__LINE__)
#define VALUE(x,y) do { Felt want_; want_ = (y); \
    CHECK((x).kind == CVM_FELT && !memcmp(&(x).as.f,&want_,sizeof want_)); } while (0)

static void dialects(CvmEngine *engine)
{
    static const Felt bound = {{0,0,1,0}};
    static const Felt largest = {{0,0,0,0x0800000000000011UL}};
    static const Felt wide = {{5,7,9,11}};
    static const Felt shift64 = {{7,9,11,0}};
    static const Felt shift128 = {{9,11,0,0}};
    static const Felt low = {{5,7,0,0}};
    static const Felt max_high = {{0,0x0800000000000011UL,0,0}};
    CvmLegacyHint h, loop[7];
    Results got;
    /* The old assert_le checks canonical order before splitting the arcs.
     * Arc indices live in the current execution scope. */
    h = op(CVM_LEGACY_ARCS);
    h.refs[0] = output(-1);
    h.refs[1] = input(0);
    h.refs[2] = input(1);
    args[0] = word(8);
    args[1] = word(3);
    REJECT(h);
    args[0] = word(3);
    args[1] = word(8);
    loop[0] = h;
    loop[1] = op(CVM_LEGACY_ENTER);
    loop[2] = op(CVM_LEGACY_ARC_LAST);
    (void)evaluate(engine,loop,3,CVM_ENDED,__LINE__);
    loop[3] = loop[2];
    loop[2] = op(CVM_LEGACY_EXIT);
    got = evaluate(engine,loop,4,CVM_RETURNED,__LINE__);
    VALUE(got.span[0],word(3));
    args[0] = args[1] = largest;
    loop[1] = op(CVM_LEGACY_ARC_FIRST);
    got = evaluate(engine,loop,2,CVM_RETURNED,__LINE__);
    VALUE(got.local[0],word(0));
    args[0] = word(0);
    loop[1] = op(CVM_LEGACY_ARC_SECOND);
    got = evaluate(engine,loop,2,CVM_RETURNED,__LINE__);
    VALUE(got.local[0],word(0));
    h = op(CVM_LEGACY_ASSERT_LE);
    h.refs[0] = input(0);
    h.refs[1] = input(1);
    args[0] = args[1] = largest;
    (void)EVAL(h);
    h.kind = CVM_LEGACY_ASSERT_LT;
    REJECT(h);
    args[0] = word(1);
    (void)EVAL(h);
    h.kind = CVM_LEGACY_ASSERT_LE_08;
    h.refs[2] = output(0);
    args[1] = bound;
    got = EVAL(h);
    VALUE(got.local[0],word(1)); /* b-a = 2^128-1 */
    args[0] = word(0);
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    args[0] = args[1] = bound;
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    args[0] = largest;
    REJECT(h);
    h.kind = CVM_LEGACY_ASSERT_LE;
    REJECT(h);
    h.kind = CVM_LEGACY_IS_LE;
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    args[0] = word(0);
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    h.kind = CVM_LEGACY_IS_ZERO;
    (void)EVAL(h);
    args[0] = largest;
    REJECT(h);
    h.kind = CVM_LEGACY_POSITIVE;
    h.refs[1] = output(0);
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    args[0] = word(0);
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    args[0] = word(17);
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    args[0] = bound;
    REJECT(h);
    felt_neg(args,&bound);
    REJECT(h);
    args[0] = wide;
    h.refs[2] = output(1);
    h.kind = CVM_LEGACY_SPLIT_64;
    got = EVAL(h);
    VALUE(got.local[0],shift64);
    VALUE(got.local[1],word(5));
    h.kind = CVM_LEGACY_SPLIT_128;
    got = EVAL(h);
    VALUE(got.local[0],shift128);
    VALUE(got.local[1],low);
    h.kind = CVM_LEGACY_SPLIT_FELT;
    args[0] = largest;
    got = EVAL(h);
    VALUE(got.local[0],max_high);
    VALUE(got.local[1],word(0));
    h.kind = CVM_LEGACY_BITS;
    got = EVAL(h);
    VALUE(got.local[0],word(252));
    args[0] = word(0);
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    h.kind = CVM_LEGACY_POW_BIT;
    args[4] = wide;
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    h.kind = CVM_LEGACY_PARITY;
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    h.kind = CVM_LEGACY_GE_2;
    args[0] = bound;
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    h.kind = CVM_LEGACY_GE_10;
    args[0] = word(9);
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    h.kind = CVM_LEGACY_SPLIT_INT;
    h.refs[1] = input(1);
    h.refs[2] = input(2);
    h.refs[3] = output(-1);
    args[1] = word(5);
    args[2] = word(5);
    got = EVAL(h);
    VALUE(got.span[0],word(4));
    args[2] = word(4);
    REJECT(h);
    args[1] = word(0);
    REJECT(h);
    loop[0] = op(CVM_LEGACY_MEMCPY);
    loop[0].refs[0] = input(0);
    loop[1] = op(CVM_LEGACY_MEMCPY);
    loop[1].refs[0] = input(1);
    loop[2] = op(CVM_LEGACY_CONTINUE);
    loop[2].refs[0] = output(0);
    loop[3] = op(CVM_LEGACY_EXIT);
    loop[4] = op(CVM_LEGACY_CONTINUE);
    loop[4].refs[0] = output(1);
    loop[5] = op(CVM_LEGACY_CONTINUE);
    loop[5].refs[0] = output(2);
    loop[6] = op(CVM_LEGACY_EXIT);
    args[0] = word(2);
    args[1] = bound;
    got = evaluate(engine,loop,N(loop),CVM_RETURNED,__LINE__);
    VALUE(got.local[0],word(1));
    VALUE(got.local[1],word(1));
    VALUE(got.local[2],word(0));
    loop[1] = op(CVM_LEGACY_ENTER);
    (void)evaluate(engine,loop,N(loop),CVM_ENDED,__LINE__);
}

static void hash_hints(CvmEngine *engine)
{
    static const Felt low = {{(2UL<<32)+1,(4UL<<32)+3,5,6}};
    static const Felt high = {{(6UL<<32)+5,(8UL<<32)+7,9,10}};
    static const Felt low_q = {{(4UL<<32)+3,5,6,0}};
    static const Felt high_q = {{(8UL<<32)+7,9,10,0}};
    CvmLegacyHint h;
    CvmExpr calldata;
    Felt x, q;
    Results got;
    int i, bits;

    calldata = input(0);
    calldata.kind = CVM_DEREF;
    h = op(CVM_LEGACY_BLAKE_LE);
    h.refs[0] = output(-1);
    h.refs[1] = input(0);
    h.refs[2] = input(1);
    args[0] = low;
    args[1] = high;
    got = EVAL(h);
    for (i = 0; i < 8; ++i) VALUE(got.span[i],word(i+1));
    h.kind = CVM_LEGACY_BLAKE_BE;
    got = EVAL(h);
    for (i = 0; i < 8; ++i) VALUE(got.span[i],word(8-i));
    h.kind = CVM_LEGACY_KECCAK_WRITE;
    got = EVAL(h);
    VALUE(got.span[0],word(low.limb[0]));
    VALUE(got.span[1],low_q);
    VALUE(got.span[2],word(high.limb[0]));
    VALUE(got.span[3],high_q);
    h.refs[0] = calldata;
    REJECT(h); /* cannot overwrite the existing input span */
    h.refs[0] = input(0);
    REJECT(h); /* a felt cannot serve as the destination pointer */

    h = op(CVM_LEGACY_BLAKE_SMALL);
    h.refs[0] = h.refs[1] = output(-1);
    got = EVAL(h); /* a pointer at the end must not be dereferenced */
    VALUE(got.local[0],word(0));
    h.refs[1] = calldata;
    args[0] = word((1UL<<63)-1);
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    args[0] = word(1UL<<63);
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    h.refs[1] = input(0);
    REJECT(h);

    h = op(CVM_LEGACY_KECCAK_INPUT_3);
    h.refs[0] = calldata;
    h.refs[1] = output(0);
    h.refs[2] = output(1);
    for (i = 1; i <= 5; ++i) {
        h.kind = (CvmLegacyKind)(CVM_LEGACY_KECCAK_INPUT_3+i-1);
        bits = 8*i;
        args[3*i] = word((0xabUL<<bits)+5);
        args[3*i].limb[3] = 1;
        q = word(0xab);
        q.limb[2] = 1UL<<(64-bits);
        got = EVAL(h);
        VALUE(got.local[0],q);
        VALUE(got.local[1],word(5));
    }
    h.refs[0] = output(-1);
    REJECT(h); /* empty input span */
    h.kind = CVM_LEGACY_KECCAK_OUTPUT;
    h.refs[0] = input(0);
    h.refs[3] = output(2);
    x = word((7UL<<56)+9);
    x.limb[3] = 11;
    args[0] = x;
    got = EVAL(h);
    VALUE(got.local[0],word(11UL<<8));
    VALUE(got.local[1],word(7));
    VALUE(got.local[2],word(9));

    for (i = 3; i <= 8; ++i) {
        args[0] = word(i);
        h.kind = CVM_LEGACY_SHA_WORD;
        got = EVAL(h);
        VALUE(got.local[0],word(i>=4));
        h.kind = CVM_LEGACY_KECCAK_WORD;
        got = EVAL(h);
        VALUE(got.local[0],word(i>=8));
        h.kind = CVM_LEGACY_KECCAK_PARTIAL;
        got = EVAL(h);
        VALUE(got.local[0],word(i<8));
    }
    h.kind = CVM_LEGACY_KECCAK_BYTES;
    args[0] = word(17);
    got = EVAL(h);
    VALUE(got.local[0],word(2));
    VALUE(got.local[1],word(1));
    args[0] = word(0);
    args[0].limb[1] = 1;
    REJECT(h); /* lengths here must fit in u64 */
    h.kind = CVM_LEGACY_KECCAK_WORD;
    got = EVAL(h);
    VALUE(got.local[0],word(1));
}

static void wide_hints(CvmEngine *engine)
{
    static const Felt max = {{ULONG_MAX,ULONG_MAX,0,0}};
    static const Felt sign_bit = {{0,1UL<<63,0,0}};
    static const Felt over = {{0,0,1,0}};
    CvmLegacyHint h;
    Results got;
    size_t i, j;
    int n;
    h = op(CVM_LEGACY_CARRY_LOW);
    h.refs[0] = input(0);
    h.refs[1] = input(2);
    h.refs[2] = output(0);
    args[0] = args[1] = max;
    args[2] = word(1);
    args[3] = word(0);
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    CHECK(got.local[1].kind == CVM_EMPTY);
    h.kind = CVM_LEGACY_CARRY_128;
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    h.kind = CVM_LEGACY_CARRY;
    h.refs[3] = output(1);
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    VALUE(got.local[1],word(1));
    h.kind = CVM_LEGACY_SUB_256;
    args[0] = args[1] = word(0);
    got = EVAL(h);
    VALUE(got.local[0],max);
    VALUE(got.local[1],max);
    args[0] = word(8);
    args[3] = over;
    got = EVAL(h);
    VALUE(got.local[0],word(7));
    VALUE(got.local[1],word(0));
    h.kind = CVM_LEGACY_NN_256;
    args[1] = sign_bit;
    got = EVAL(h);
    VALUE(got.local[0],word(0));
    h.kind = CVM_LEGACY_NN_384;
    got = EVAL(h);
    VALUE(got.local[0],word(1));
    h.kind = CVM_LEGACY_SQRT_256;
    h.refs[1] = output(0);
    args[0] = args[1] = max;
    got = EVAL(h);
    VALUE(got.local[0],max);
    VALUE(got.local[1],word(0));
    h.kind = CVM_LEGACY_SQRT_256_FELT;
    got = EVAL(h);
    VALUE(got.local[0],max);
    CHECK(got.local[1].kind == CVM_EMPTY);
    args[1] = over;
    REJECT(h);
    h.refs[2] = output(0);
    for (i = 0; i < N(divisions); ++i) {
        n = divisions[i].n;
        h.kind = divisions[i].kind;
        h.refs[1] = input(n);
        h.refs[3] = output(n);
        memcpy(args,divisions[i].in,sizeof divisions[i].in);
        got = EVAL(h);
        for (j = 0; j < (size_t)n+(n == 2 ? 2 : 3); ++j)
            VALUE(got.local[j],divisions[i].out[j]);
    }
    memset(args,0,sizeof args);
    REJECT(h);
    h.refs[1] = input(9); /* a single cell, missing the upper divisor limbs */
    REJECT(h);
}

/* Code that no compiler made, and a return shape that no rule covers. Then there is
 * no verdict. */
static void shapes(CvmEngine *engine)
{
    static const Felt good[] = {
        {{0x480280007ffb8000UL,0,0,0}},                 /* the syscall pointer */
        {{0x480680017fff8000UL,0,0,0}}, {{0,0,0,0}},    /* no result */
        {{0x480a7ffd7fff8000UL,0,0,0}}, {{0x208b7fff7fff7ffeUL,0,0,0}}
    };
    static const Felt above[] = {                       /* [ap+5] = 1 and return */
        {{0x480280007ffb8000UL,0,0,0}}, {{0x480680017fff8000UL,0,0,0}}, {{0,0,0,0}},
        {{0x480a7ffd7fff8000UL,0,0,0}}, {{0x400680017fff8005UL,0,0,0}}, {{1,0,0,0}},
        {{0x208b7fff7fff7ffeUL,0,0,0}}
    };
    static const Felt jumps[] = {                       /* jmp abs [fp-1], fp stays */
        {{0x480280007ffb8000UL,0,0,0}}, {{0x480680017fff8000UL,0,0,0}}, {{0,0,0,0}},
        {{0x480a7ffd7fff8000UL,0,0,0}}, {{0x008b7fff7fff7fffUL,0,0,0}}
    };
    static const struct { const Felt *code; size_t n; CvmReason reason; } cases[] = {
        {good,N(good),CVM_WHY_NOTHING}, {above,N(above),CVM_WHY_RETURN},
        {jumps,N(jumps),CVM_WHY_RETURN}, {good,N(good),CVM_WHY_HINT}
    };
    CvmLegacyHint first;
    CvmEntry e;
    size_t i;
    memset(&e,0,sizeof e);
    e.kind = CVM_EXTERNAL;
    e.selector = word(1);
    /* This hint asks for an arc that no hint before it has split. */
    first = op(CVM_LEGACY_ARC_FIRST);
    first.pc = 0;
    for (i = 0; i < N(cases); ++i) {
        CHECK(!cvm_legacy_compile(engine,cases[i].code,cases[i].n,&first,
                                  cases[i].reason == CVM_WHY_HINT,&e,1,classes+typed,NULL));
        run(typed,word(1),0,cases[i].reason ? CVM_UNSUPPORTED : CVM_RETURNED,__LINE__);
        CHECK(receipt.failure.reason == cases[i].reason);
        cvm_class_destroy(classes[typed]);
        classes[typed] = NULL;
    }
}

static void refusals(CvmEngine *engine)
{
    CvmClass *rejected;
    CvmClassError wrong;
    CvmLegacyHint h;
    CvmEntry e;
    int i;
    h = test_hints[0];
    h.kind = (CvmLegacyKind)12345;
    CHECK(cvm_legacy_compile(engine,test_words,N(test_words),&h,1,test_entries,
                              N(test_entries),&rejected,&wrong) == CVM_HINT);
    CHECK(!rejected && wrong.pc == h.pc);
    h = op(CVM_LEGACY_NN);
    for (i = 0; i < 4; ++i) {
        h.refs[0] = output(0);
        if (i == 0) h.refs[0].kind = CVM_ADD_IMM;       /* an expression that nobody resolved */
        else if (i == 1) h.refs[0].kind = (CvmExprKind)99;
        else if (i == 2) h.refs[0].a.offset = 32768;
        else h.refs[0].a.fp = 2;
        CHECK(cvm_legacy_compile(engine,test_words,N(test_words),&h,1,test_entries,
                                  N(test_entries),&rejected,&wrong) == CVM_HINT);
        CHECK(!rejected && wrong.reason && !strcmp(wrong.reason,"bad Cairo 0 reference"));
    }
    e = test_entries[0];
    e.builtins[0] = CVM_RANGE96;
    CHECK(cvm_legacy_compile(engine,test_words,N(test_words),NULL,0,&e,1,
                              &rejected,&wrong) == CVM_BUILTIN);
    CHECK(!rejected);
    /* Blockifier's Cairo 0 entry_point_test cases. Each must fail in
     * execution, never by asking the caller to enlarge a VM limit. */
    FAIL(security,security_test_exit_main_scope,0);
    FAIL(security,security_test_unknown_memory,0);
    FAIL(security,security_test_nonrelocatable_syscall_ptr,0);
    FAIL(security,security_test_subtraction_between_relocatables,0);
    FAIL(security,security_test_relocatables_addition_failure,0);
    FAIL(security,security_test_op0_unknown_double_dereference,0);
    FAIL(security,security_test_write_to_program_segment,0);
    FAIL(security,security_test_missing_exit_scope,0);
    FAIL(security,security_test_out_of_bound_memory_value,0);
    FAIL(security,security_test_non_relocatable_memory_address,0);
    FAIL(security,security_test_bad_expr_eval,0);
    FAIL(security,security_test_bad_pedersen_values,0);
    FAIL(security,security_test_bad_range_check_values,0);
    FAIL(security,security_test_missing_signature_hint,0);
    FAIL(security,security_test_signature_hint_on_wrong_segment,0);
    FAIL(security,security_test_ec_op_invalid_input,0);
    FAIL(security,security_test_ec_op_point_not_on_curve,0);
    FAIL(security,security_test_bad_call_address,0);
    FAIL(security,security_test_bad_syscall_request_arg_type,0);
    FAIL(security,security_test_bad_deploy_from_zero_field,0);
    FAIL(security,security_test_builtin_hole,0);
    FAIL(security,security_test_missing_pedersen_values,0);
    FAIL(security,security_test_bad_builtin_stop_ptr,0);
    FAIL(security,security_test_access_after_syscall_stop_ptr,0);
    FAIL(security,security_test_bad_syscall_stop_ptr,0);
    FAIL(security,security_test_out_of_bounds_write_to_signature_segment,0);
    FAIL(security,security_test_out_of_bounds_write_to_tx_info_segment,0);
    FAIL(security,security_test_write_to_call_contract_return_value,0);
    args[0] = word(0);
    FAIL(security,security_test_read_bad_address,1);
    FAIL(security,security_test_relocatable_storage_address,1);
    args[0] = args[1] = word(1);
    FAIL(security,security_test_read_bad_address,1);
    FAIL(security,security_test_relocatable_storage_address,1);
    FAIL(security,security_test_out_of_bounds_write_to_calldata_segment,2);
}

int main(void)
{
    CvmEngine *engine;
    CvmLimits limits;
    int i;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,&engine));
    setup(engine);
    for (i = 0; i < 2; ++i) {
        memset(&limits,0,sizeof limits);
        limits.flags = i ? CVM_WORKER_TRACE | CVM_WORKER_CHECKED : 0;
        limits.steps = 100000;
        CHECK(!cvm_worker_create(engine,&limits,&worker));
        state();
        calls();
        info();
        erc20();
        refusals(engine);
        shapes(engine);
        dialects(engine);
        hash_hints(engine);
        wide_hints(engine);
        cvm_worker_destroy(worker);
    }
    for (i = 1; i < end; ++i) cvm_class_destroy(classes[i]);
    cvm_engine_destroy(engine);
    puts("Cairo 0: public classes, 18 syscalls, mixed calls and checked execution");
    return 0;
}
