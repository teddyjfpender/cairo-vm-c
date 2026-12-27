/* What a caller gives and what it leaves out. The input chooses the rules, the
 * block, the transaction and a small contract that asks for them. A model, a
 * page long, says how the call has to end. Promises: a forgotten or impossible
 * value is refused or named and never becomes a verdict about the contract, what
 * a contract is shown is what was given (tests/shown.c checks each cell), the gas
 * is the sum of the given prices, and all three loops agree. */
#include "contract.h"
#include "input.h"
#include "starknet_0_14_4.h"

/* What the model knows about the call. */
typedef struct {
    int rules, request;         /* is each acceptable? */
    CvmStatus status;
    CvmReason why;
    CvmWord gas, stored[16];
    size_t infos, stores, events;
} Plan;

static CvmRules rules;
static CvmPrice table[CVM_SYS_COUNT];
static CvmBlockInfo block;
static CvmTxInfo tx;
static CvmBound bounds[4];
static Felt felts[8];
static Script script, callee;

static unsigned calm;           /* of 256 numbers, this many stay as they are */

/* An ordinary number, or one near some limit. */
static CvmWord near(Input *in, CvmWord usual)
{
    static const CvmWord values[] = {
        0, 1, 2, 3, 256, 257, 9999, 10000, 0xffffffffUL, 0x100000000UL, CVM_FREE, CVM_NO_PRICE};
    unsigned k;
    k = byte(in);
    if (k < calm) return usual;
    if (k & 1) return usual+k;
    k >>= 1;
    return values[k%(sizeof values/sizeof *values)];
}

static int number_ok(CvmWord x, CvmWord most) { return x && x <= most; }

static int price_ok(CvmWord x) { return x == CVM_FREE || number_ok(x,0xffffffffUL); }

static int items(size_t sys)
{
    return sys == CVM_SYS_DEPLOY || sys == CVM_SYS_KECCAK || sys == CVM_SYS_META_TX_V0 ||
        sys == CVM_SYS_SEND_MESSAGE_TO_L1;
}

/* docs/host.md, "What zero means", for the rules. */
static int choose_rules(Input *in)
{
    static const CvmWord narrow = 0xffffffffUL;
    static const CvmBuiltinPrices others = {4051, 584, 4086, 492, 231, 605, 3335};
    size_t i;
    int ok;
    rules = starknet_0_14_4;
    if (byte(in) & 1) rules.builtins = others;
    memcpy(table,starknet_syscalls,sizeof table);
    rules.syscalls = table;
    ok = 1;
    calm = byte(in) < 200 ? 252 : 200;
    if (byte(in) == 255) { rules.syscalls = NULL; ok = 0; }
    if (byte(in) == 255) { rules.syscall_count = below(in,CVM_SYS_COUNT); ok = 0; }
#define NUMBER(x,most) rules.x = near(in,rules.x); ok &= number_ok(rules.x,most)
#define PRICE(x) rules.x = near(in,rules.x); ok &= rules.x == CVM_NO_PRICE || price_ok(rules.x)
    NUMBER(syscall_prepaid,narrow);
    NUMBER(entry,narrow);
    NUMBER(steps_call_gas,~0UL);
    PRICE(builtins.pedersen);
    PRICE(builtins.bitwise);
    PRICE(builtins.ec_op);
    PRICE(builtins.poseidon);
    PRICE(builtins.add_mod);
    PRICE(builtins.mul_mod);
    PRICE(builtins.blake);
    NUMBER(max_depth,256);
    NUMBER(max_event_keys,~0UL);
    NUMBER(max_event_data,~0UL);
    NUMBER(max_events,~0UL);
    NUMBER(block_hash_lag,~0UL);
    NUMBER(validate_block_unit,~0UL);
    NUMBER(validate_time_unit,~0UL);
    NUMBER(call_execute,2);
    NUMBER(validate_deploy,2);
    NUMBER(any_l1_address,2);
#undef NUMBER
#undef PRICE
    for (i = 0; i < CVM_SYS_COUNT; ++i) {
        if (byte(in) < calm) continue;
        if (byte(in) & 1) table[i].base = CVM_NO_PRICE;
        else table[i].base = near(in,table[i].base);
        if (byte(in) & 1) table[i].item = near(in,table[i].item);
        else if (byte(in) & 1) table[i].item = 0;
    }
    for (i = 0; i < CVM_SYS_COUNT; ++i) {
        ok &= table[i].base == CVM_NO_PRICE ||
            (table[i].base >= rules.syscall_prepaid && table[i].base <= narrow);
        ok &= items(i) ? price_ok(table[i].item) : !table[i].item;
    }
    return ok;
}

static Felt field(Input *in, CvmWord usual, int *ok)
{
    unsigned k;
    k = byte(in);
    if (k < 200) return small(usual);
    if (k < 230) return small(0);
    if (k < 254) return value(in);
    *ok = 0;                                    /* not a felt */
    felts[0].limb[3] = ~0UL;
    return felts[0];
}

/* A list that is there, empty, or has a count but no elements. */
static const Felt *list(Input *in, size_t *n, int *ok)
{
    unsigned k;
    k = byte(in);
    *n = k%5;
    if (k < 250) return *n || k & 64 ? felts+1+k%3 : NULL;
    *ok &= !*n;
    return NULL;
}

static int zero(const Felt *x)
{
    return !(x->limb[0] | x->limb[1] | x->limb[2] | x->limb[3]);
}

/* "Transactions" there. */
static int choose_tx(Input *in, CvmTxInfo *t)
{
    CvmWord v;
    size_t i;
    int ok, form;
    memset(t,0,sizeof *t);
    ok = 1;
    v = byte(in);
    v = v < 240 ? v%4 : v-236;
    t->version = small(v);
    i = byte(in);
    if (i & 1) t->version.limb[2] = i < 250 ? 1 : i;
    if (i > 252) t->version.limb[i-252] = 1;
    ok = v <= 3 && !t->version.limb[1] && t->version.limb[2] <= 1 && !t->version.limb[3];
    form = byte(in);
    form = form < 230 ? v == 3 : form & 1;      /* one with bounds? */
    ok &= form == (v == 3);
    t->account = field(in,31,&ok);
    if (!form || byte(in) > 230) t->max_fee = field(in,32,&ok);
    t->signature = list(in,&t->signature_count,&ok);
    t->hash = field(in,33,&ok);
    t->chain_id = field(in,34,&ok);
    t->nonce = field(in,35,&ok);
    ok &= !zero(&t->chain_id) && (!form || zero(&t->max_fee));
    if (form) {
        i = byte(in);
        t->bounds = bounds;
        t->bound_count = i < 230 ? 2+(i & 1) : i%4;
        ok &= t->bound_count >= 2;
    } else if (byte(in) < 230) return ok;
    if (!form && byte(in) > 200) {
        t->bound_count = byte(in)%2;            /* bounds that are not there */
        ok &= !t->bound_count;
    }
    t->tip = field(in,form ? 36 : 0,&ok);
    t->nonce_da_mode = field(in,form ? 37 : 0,&ok);
    t->fee_da_mode = field(in,form ? 38 : 0,&ok);
    t->paymaster = list(in,&t->paymaster_count,&ok);
    t->deployment = list(in,&t->deployment_count,&ok);
    t->proof_facts = list(in,&t->proof_fact_count,&ok);
    if (!form) ok &= zero(&t->tip) && zero(&t->nonce_da_mode) && zero(&t->fee_da_mode) &&
        !t->paymaster_count && !t->deployment_count && !t->proof_fact_count;
    return ok;
}

static void stop(Plan *p, CvmStatus status, CvmReason why)
{
    if (p->why) return;
    p->status = status;
    p->why = why;
}

/* The price of a syscall with n items, if nothing stopped the call before it. */
static int charge(Plan *p, int sys, size_t n)
{
    if (p->why) return 0;
    if (table[sys].base == CVM_NO_PRICE) {
        stop(p,CVM_UNSUPPORTED,CVM_WHY_SYSCALL);
        return 0;
    }
    p->gas += table[sys].base-rules.syscall_prepaid;
    if (items((size_t)sys) && table[sys].item != CVM_FREE) p->gas += n*table[sys].item;
    return 1;
}

static void ask_info(Plan *p, const CvmTxInfo *t)
{
    if (!charge(p,CVM_SYS_GET_EXECUTION_INFO,0)) return;
    if (!block.timestamp) stop(p,CVM_UNSUPPORTED,CVM_WHY_NO_BLOCK);
    else if (!t) stop(p,CVM_UNSUPPORTED,CVM_WHY_NO_TX);
    else ++p->infos;
}

static CvmWord price(unsigned i)
{
    CvmWord all[7];
    all[0] = rules.builtins.pedersen; all[1] = rules.builtins.bitwise;
    all[2] = rules.builtins.ec_op; all[3] = rules.builtins.poseidon;
    all[4] = rules.builtins.add_mod; all[5] = rules.builtins.mul_mod;
    all[6] = rules.builtins.blake;
    return i < 7 ? all[i] : CVM_NO_PRICE;
}

/* The contract and, at the same time, what must come of it. A block without
 * a time stands for no block. */
static void choose_contract(Input *in, Plan *p, int validate, int flags_ok, const CvmTxInfo *own)
{
    CvmWord n, keys, data;
    unsigned i, count, k;
    int fails;
    memset(&script,0,sizeof script);
    entry(&script,CVM_EXTERNAL,num(1));
    count = 1+below(in,8);
    p->gas = rules.entry;
    for (i = 0; i < count; ++i) switch (below(in,8)) {
    case 0: case 1:
        ask(&script,"GetExecutionInfo");
        answer(&script,2,1);
        ask_info(p,own);
        break;
    case 2:
        n = byte(in) & 1 ? 990 : 0;
        fails = block.number < rules.block_hash_lag || n > block.number-rules.block_hash_lag;
        ask(&script,"GetBlockHash");
        word(&script,n);
        answer(&script,3,fails ? 2 : 1);
        if (!charge(p,CVM_SYS_GET_BLOCK_HASH,0)) break;
        if (!block.timestamp) stop(p,CVM_UNSUPPORTED,CVM_WHY_NO_BLOCK);
        else if (!block.number) stop(p,CVM_UNSUPPORTED,CVM_WHY_NO_BLOCK);
        else if (fails && validate) stop(p,CVM_ENDED,CVM_WHY_VALIDATE);
        break;
    case 3:                                     /* store a builtin price */
        k = below(in,9);
        if (p->stores == 16) break;
        ask(&script,"StorageWrite");
        word(&script,0);
        word(&script,50+p->stores);
        load_price(&script,k);
        store_at(&script,script.cursor++);
        answer(&script,5,0);
        if (price(k) == CVM_NO_PRICE) stop(p,CVM_UNSUPPORTED,CVM_WHY_PRICE);
        if (charge(p,CVM_SYS_STORAGE_WRITE,0))
            p->stored[p->stores++] = price(k) == CVM_FREE ? 0 : price(k);
        break;
    case 4:
        keys = below(in,4);
        data = below(in,4);
        ask(&script,"EmitEvent");
        args(&script,0,keys);
        args(&script,1,1+data);
        answer(&script,6,0);
        if (!charge(p,CVM_SYS_EMIT_EVENT,0)) break;
        if (p->events >= rules.max_events || keys > rules.max_event_keys ||
            data > rules.max_event_data) stop(p,CVM_ENDED,CVM_WHY_EVENT);
        else ++p->events;
        break;
    case 5:
        n = below(in,4);
        fails = byte(in) & 1;                   /* the first felt that is no address */
        ask(&script,"SendMessageToL1");
        put(&script,fails ? hex("0x10000000000000000000000000000000000000000") : num(9));
        args(&script,2,2+n);
        answer(&script,5,0);
        if (charge(p,CVM_SYS_SEND_MESSAGE_TO_L1,n) && fails &&
            rules.any_l1_address == CVM_FORBIDDEN) stop(p,CVM_ENDED,CVM_WHY_ARGUMENT);
        break;
    case 6:
        ask(&script,"GetClassHashAt");
        word(&script,2);
        answer(&script,3,1);
        if (charge(p,CVM_SYS_GET_CLASS_HASH_AT,0) && validate)
            stop(p,CVM_ENDED,CVM_WHY_VALIDATE);
        break;
    default:                                    /* another contract asks for the info */
        ask(&script,"CallContract");
        word(&script,validate ? 1 : 2);
        word(&script,2);
        args(&script,0,0);
        answer(&script,6,2);
        if (!charge(p,CVM_SYS_CALL_CONTRACT,0)) break;
        if (rules.max_depth < 2) stop(p,CVM_ENDED,CVM_WHY_DEPTH);
        else if (!validate && !flags_ok) stop(p,CVM_HOST_FAILED,CVM_WHY_HOST_FAIL);
        else {
            p->gas += rules.entry;
            ask_info(p,own);
        }
    }
    leave(&script,0,ARGS,0,0);
    /* The one that is called, in both classes. */
    entry(&script,CVM_EXTERNAL,num(2));
    ask(&script,"GetExecutionInfo");
    answer(&script,2,1);
    leave(&script,0,ARGS,0,0);
    if (p->why) return;
    p->status = CVM_RETURNED;
}

/* With FUZZ_STATS: how the calls ended, so that nobody trusts a target whose
 * calls are all refused. */
static unsigned long ends[CVM_WHY_BUSY+1];

static void report(void)
{
    int i;
    for (i = 0; i <= CVM_WHY_BUSY; ++i)
        if (ends[i]) printf("%8lu %s\n",ends[i],i ? cvm_reason_text((CvmReason)i) : "returned");
}

static void check(World *w, const Plan *p, const char *loop)
{
    const CvmReceipt *r;
    size_t i, k;
    r = &w->r;
    if (r->status != p->status || r->failure.reason != p->why) {
        fprintf(stderr,"%s loop: status %d, reason %d, field %s, but the model says %d, %d\n",loop,
                r->status,r->failure.reason,r->failure.field ? r->failure.field : "none",
                p->status,p->why);
        PROMISE(0,"the call ends as the model says");
    }
    PROMISE((r->status != CVM_BAD_REQUEST && r->status != CVM_HOST_FAILED) || r->failure.field,
            "a mistake has a name");
    PROMISE(w->infos == p->infos,"every answer about block and transaction was compared");
    if (r->status != CVM_RETURNED) return;
    PROMISE(r->gas_used == p->gas,"the gas is the sum of the given prices");
    PROMISE(r->event_count == p->events,"each event counts");
    for (i = k = 0; i < r->access_count; ++i) if (r->accesses[i].kind == CVM_ACCESS_WRITE) {
        PROMISE(k < p->stores && same(&r->accesses[i].value,small(p->stored[k])),
                "the contract reads the prices that were given");
        ++k;
    }
    PROMISE(k == p->stores,"each price was stored");
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static World worlds[3];
    static const char *const names[] = {"fast", "checked", "traced"};
    static const CvmWord flags[] = {0,CVM_WORKER_CHECKED,CVM_WORKER_TRACE};
    CvmLimits l;
    CvmRequest q;
    Input in;
    Plan plan;
    World *w;
    size_t i;
    unsigned k;
    int tx_ok, validate, no_gas, nameless;
    CvmWord flags_seen;
    if (!worlds[0].worker && getenv("FUZZ_STATS")) atexit(report);
    if (!worlds[0].worker) for (i = 0; i < 3; ++i) {
        memset(&l,0,sizeof l);
        l.steps = 4096;
        l.bytes = 1UL << 26;
        l.stack = 4096;
        l.cells = l.builtin_cells = l.accesses = l.events = 1024;
        l.segments = 32;
        l.dict_keys = l.dict_accesses = l.gates = l.cache_pairs = 8;
        l.flags = flags[i];
        open_world(worlds+i,&l);
    }
    in.data = data;
    in.left = size;
    memset(&plan,0,sizeof plan);
    for (i = 0; i < 8; ++i) felts[i] = small(70+i);
    for (i = 0; i < 4; ++i) {
        bounds[i].resource = small(41+i);
        bounds[i].max_amount = small(i ? 51+i : 0);
        bounds[i].max_price = small(i ? 61+i : 0);
    }
    q = worlds[0].call;
    plan.rules = choose_rules(&in);
    q.rules = &rules;
    k = byte(&in);
    validate = k & 1;
    q.mode = k < 250 ? 1+(CvmWord)validate : k-250 ? k-247 : 0;
    plan.request = k < 250;
    memset(&block,0,sizeof block);
    if (byte(&in) < 200) {
        block.number = near(&in,1000);
        block.timestamp = 1700003599;
        block.sequencer = field(&in,88,&plan.request);
        q.block = &block;
    } else q.block = NULL;
    q.tx = NULL;
    if (byte(&in) < 200) {
        tx_ok = choose_tx(&in,&tx);
        plan.request &= tx_ok;
        q.tx = &tx;
    }
    k = byte(&in);
    flags_seen = k > 150 ? k%5 : 0;             /* 4 is no flag */
    nameless = byte(&in) > 240;                 /* no selector */
    no_gas = byte(&in) > 240;
    q.gas = no_gas ? 0 : 1UL << 60;
    choose_contract(&in,&plan,validate,flags_seen < 4,q.tx);
    if (no_gas || nameless) {
        plan.status = CVM_UNSUPPORTED;
        plan.why = nameless ? CVM_WHY_NO_SELECTOR : CVM_WHY_NO_GAS;
        plan.infos = 0;
    }
    if (!plan.rules || !plan.request) {
        plan.status = CVM_BAD_REQUEST;
        plan.why = plan.rules ? CVM_WHY_REQUEST : CVM_WHY_RULES;
        plan.infos = 0;
    }
    ++ends[plan.why];
    for (i = 0; i < 3; ++i) {
        w = worlds+i;
        q.host = &w->host;
        w->call = q;
        w->shown[1] = flags_seen;
        callee = script;
        place(w,0,&script);
        place(w,1,&callee);
        run(w,0,num(nameless ? 0 : 1));
        check(w,&plan,names[i]);
        cvm_class_destroy(w->classes[0]);
        cvm_class_destroy(w->classes[1]);
        w->classes[0] = w->classes[1] = NULL;
    }
    return 0;
}
