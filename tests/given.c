/* What happens if the caller leaves something out. The rule: a field that is
 * not given is refused, or named when a contract asks for it, and never turns
 * into a verdict about the contract. Every field of every struct that a caller
 * fills is here with the answer for zero. */
#include <stddef.h>
#include "contract.h"
#include "starknet_0_14_4.h"

#define COUNT(x) (sizeof (x)/sizeof *(x))
#define WAYS 4                  /* fast, checked, traced, counting holes */

static Script script;

static void open_way(World *w, int way)
{
    CvmLimits l;
    memset(&l,0,sizeof l);
    l.steps = 4096;
    if (way == 1) l.flags = CVM_WORKER_CHECKED;
    if (way == 2) l.flags = CVM_WORKER_TRACE;
    open_world(w,&l);
    if (way == 3) w->call.flags = CVM_COUNT_HOLES;
}

/* ---- Builtin prices ---------------------------------------------------- */

/* How a program can come to a price. LOAD is what compiled code does. */
enum { LOAD, WRITE, HINT, STATE, MESSAGE, OUTPUT, EVENT, SHA, JUMP, TOUCHES };
#define OFFSETS 9               /* seven prices and two cells after them */

static size_t trailers[TOUCHES*OFFSETS];

/* [ap-1] = pointer to the prices, found as compiled code finds it: a call gives
 * the pc, and the pointer lies behind the return that Starknet adds after the
 * last instruction. */
static void price_pointer(size_t k)
{
    op(&script,0x1104800180018000UL); op(&script,4);    /* call the load */
    op(&script,0x010780017fff7fffUL); op(&script,4);    /* jump over it */
    trailers[k] = script.n;
    op(&script,0);                                      /* filled in at the end */
    op(&script,0x208b7fff7fff7ffeUL);
}

static CvmWord selector_of(int how, CvmWord off) { return 1+(CvmWord)how*OFFSETS+off; }

/* The program touches the price at off. LOAD also returns it. */
static void touch(int how, CvmWord off)
{
    CvmHint *h;
    CvmWord high;
    entry(&script,CVM_EXTERNAL,num(selector_of(how,off)));
    price_pointer((size_t)how*OFFSETS+off);
    high = off << 32;
    switch (how) {
    case LOAD:
        op(&script,0x480080007fff8000UL+high);          /* [ap] = [[ap-1]+off] */
        op(&script,0x480a7ffa7fff8000UL);
        op(&script,0x480a7ffb7fff8000UL);
        push(&script,num(0));
        op(&script,0x482480017ffb8000UL); op(&script,off);
        op(&script,0x482480017ffa8000UL); op(&script,off+1);
        op(&script,0x208b7fff7fff7ffeUL);
        return;
    case WRITE:
        push(&script,num(5));
        op(&script,0x400080007ffe7fffUL+high);          /* [[ap-2]+off] = 5 */
        break;
    case HINT:
        push(&script,num(0));
        h = script.hints+script.hint_count++;
        memset(h,0,sizeof *h);
        h->pc = script.n;
        h->kind = CVM_LT;
        h->args[0].kind = CVM_DOUBLE;
        h->args[0].a.offset = -2;
        h->args[0].b.offset = (int)off;
        h->args[1].kind = CVM_IMM;
        h->args[1].imm = num(1000000);
        h->out[0].offset = 0;
        op(&script,0x480680017fff8000UL); op(&script,1);
        break;
    case STATE: case MESSAGE: case OUTPUT:
        op(&script,0x482480017fff8000UL); op(&script,off);  /* [ap-1] = the price */
        push(&script,num(64));
        op(&script,0x402480017ffe8000UL); op(&script,0);    /* [ap] = [ap-2] */
        /* A Blake step: counter [ap-1], output [ap], and state and message at
         * [ap-2] or at the arguments. */
        script.code[script.n].limb[0] = 0x8810000000000000UL+0x7fffUL+
            ((how == STATE ? 0x7ffeUL : 0x7ffbUL) << 16)+
            ((how == MESSAGE ? 0x7ffeUL : 0x7ffbUL) << 32);
        if (how != STATE) script.code[script.n].limb[0] |= 2UL << 48;
        ++script.n;
        break;
    case EVENT:
        op(&script,0x482480017fff8000UL); op(&script,off);
        op(&script,0x482480017fff8000UL); op(&script,1);
        op(&script,0x400280027ffb7ffeUL);               /* the keys' span */
        op(&script,0x400280037ffb7fffUL);
        script.cursor = 0;
        ask(&script,"EmitEvent");
        script.cursor = 4;
        args(&script,0,0);
        answer(&script,6,0);
        break;
    case SHA:
        op(&script,0x482480017fff8000UL); op(&script,off);
        op(&script,0x400280027ffb7fffUL);               /* the state */
        script.cursor = 0;
        ask(&script,"Sha256ProcessBlock");
        script.cursor = 3;
        arg(&script,0);
        answer(&script,4,1);
        break;
    case JUMP:
        op(&script,0x482480017fff8000UL); op(&script,off);
        op(&script,0x00937fff7fff7fffUL);
        break;
    }
    leave(&script,0,ARGS,0,0);
}

static void price_programs(World *w)
{
    CvmWord off;
    size_t i;
    int how;
    memset(&script,0,sizeof script);
    for (how = 0; how < TOUCHES; ++how) for (off = 0; off < OFFSETS; ++off) touch(how,off);
    for (i = 0; i < COUNT(trailers); ++i)
        script.code[trailers[i]] = num(0x480080007fff8000UL+
            ((CvmWord)(script.n+1-(trailers[i]-2)) << 32));
    place(w,0,&script);
}

/* Different primes, in the order in which Starknet's compiler looks: the table
 * core::gas::withdraw_gas_all of Cairo names the builtins like this. */
static const CvmBuiltinPrices primes = {100003, 100019, 100043, 100049, 100057, 100069, 100103};
static const CvmWord in_order[7] = {100003, 100019, 100043, 100049, 100057, 100069, 100103};
static const char *const price_names[7] = {
    "rules.builtins.pedersen", "rules.builtins.bitwise", "rules.builtins.ec_op",
    "rules.builtins.poseidon", "rules.builtins.add_mod", "rules.builtins.mul_mod",
    "rules.builtins.blake"};

static CvmWord *price(CvmRules *r, size_t i)
{
    CvmWord *all[7];
    all[0] = &r->builtins.pedersen; all[1] = &r->builtins.bitwise;
    all[2] = &r->builtins.ec_op; all[3] = &r->builtins.poseidon;
    all[4] = &r->builtins.add_mod; all[5] = &r->builtins.mul_mod;
    all[6] = &r->builtins.blake;
    return all[i];
}

static void ask_price(World *w, CvmWord off, int there)
{
    int how;
    run(w,0,num(selector_of(LOAD,off)));
    if (there) assert(is(w,CVM_RETURNED,CVM_WHY_NOTHING) && w->r.result_count == 1 &&
                      same(w->r.result,num(in_order[off])));
    else assert(is(w,CVM_UNSUPPORTED,CVM_WHY_PRICE) && !w->r.result);
    if (there) return;
    for (how = 1; how < TOUCHES; ++how) {
        run(w,0,num(selector_of(how,off)));
        assert(is(w,CVM_UNSUPPORTED,CVM_WHY_PRICE));
    }
}

static void prices(void)
{
    World w;
    CvmRules mine;
    size_t n, i;
    int way;
    for (way = 0; way < WAYS; ++way) {
        open_way(&w,way);
        price_programs(&w);
        mine = starknet_0_14_4;
        mine.builtins = primes;
        w.call.rules = &mine;
        for (i = 0; i < OFFSETS; ++i) ask_price(&w,i,i < 7);
        /* A real mistake of the contract keeps its verdict: overwriting a price
         * that is there. */
        for (i = 0; i < 7; ++i) {
            run(&w,0,num(selector_of(WRITE,i)));
            assert(is(&w,CVM_ENDED,CVM_WHY_VM));
        }
        /* Tables with the first n prices, then with one missing. */
        for (n = 0; n < 7; ++n) {
            mine.builtins = primes;
            for (i = n; i < 7; ++i) *price(&mine,i) = CVM_NO_PRICE;
            for (i = 0; i < 7; ++i) ask_price(&w,i,i < n);
            for (i = n; i < 7; ++i) *price(&mine,i) = 0;
            run(&w,0,num(1));
            assert(is(&w,CVM_BAD_REQUEST,CVM_WHY_RULES) &&
                   !strcmp(w.r.failure.field,price_names[n]));
            mine.builtins = primes;
            *price(&mine,n) = CVM_NO_PRICE;
            for (i = 0; i < 7; ++i) ask_price(&w,i,i != n);
            *price(&mine,n) = 0;
            run(&w,0,num(1+n));
            assert(is(&w,CVM_BAD_REQUEST,CVM_WHY_RULES) &&
                   !strcmp(w.r.failure.field,price_names[n]));
        }
        close_world(&w);
    }
}

/* The four syscalls that run another contract, at prices that are other primes.
 * syscalls.c does the same for the rest. */
static void prime_calls(void)
{
    static const struct { const char *name; CvmSys sys; CvmWord args; } calls[] = {
        {"CallContract", CVM_SYS_CALL_CONTRACT, 0}, {"LibraryCall", CVM_SYS_LIBRARY_CALL, 0},
        {"Deploy", CVM_SYS_DEPLOY, 3}, {"MetaTxV0", CVM_SYS_META_TX_V0, 5}};
    static const char execute[] =
        "0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad";
    static CvmPrice table[CVM_SYS_COUNT];
    static Script other;
    World w;
    CvmRules mine;
    CvmPrice *p;
    size_t i, k, result;
    open_way(&w,0);
    memset(&script,0,sizeof script);
    memset(&other,0,sizeof other);
    entry(&other,CVM_CONSTRUCTOR,num(0));
    leave(&other,0,ARGS,0,0);
    entry(&other,CVM_EXTERNAL,hex(execute));
    leave(&other,0,ARGS,0,0);
    memcpy(table,starknet_syscalls,sizeof table);
    mine = starknet_0_14_4;
    mine.syscalls = table;
    mine.syscall_prepaid = 9973;
    mine.entry = 10007;
    mine.call_execute = CVM_ALLOWED;
    w.call.rules = &mine;
    for (i = 0; i < COUNT(calls); ++i) {
        entry(&script,CVM_EXTERNAL,num(1+i));
        ask(&script,calls[i].name);
        word(&script,i == 1 || i == 2 ? 101 : 2);       /* class 101, contract 2 */
        if (i == 2) word(&script,900); else put(&script,hex(execute));
        args(&script,0,calls[i].args);
        if (i == 2) word(&script,0);
        if (i == 3) args(&script,0,0);
        result = answer(&script,script.cursor,i == 2 ? 3 : 2);
        leave(&script,0,SPAN,result+(i == 2 ? 3 : 2),0);
    }
    place(&w,0,&script);
    place(&w,1,&other);
    for (i = 0; i < COUNT(calls); ++i) {
        p = table+calls[i].sys;
        for (k = 0; k < 2; ++k) {
            p->base = k ? 70001 : 60013;
            if (calls[i].args) p->item = k ? 4513 : 4519;
            assert(run(&w,0,num(1+i)) == CVM_RETURNED && w.r.calls == 2);
            assert(w.r.gas_used == 2*10007+(k ? 70001UL : 60013UL)-9973+
                   calls[i].args*(k ? 4513UL : 4519UL));
        }
    }
    close_world(&w);
}

/* ---- Every field, one at a time ---------------------------------------- */

typedef struct {
    const char *name;
    size_t at, size;
    CvmStatus status;           /* the answer if the field is all zero */
    CvmReason why;
    const char *blamed;         /* failure.field */
} Field;

#define AT(type,x) offsetof(type,x), sizeof ((type *)0)->x
#define REFUSED CVM_BAD_REQUEST, CVM_WHY_REQUEST
#define NO_RULE CVM_BAD_REQUEST, CVM_WHY_RULES
#define FINE CVM_RETURNED, CVM_WHY_NOTHING, NULL    /* zero can be true, and is shown */
#define RULE(x) {#x, AT(CvmRules,x), NO_RULE, "rules." #x}

static const Field rule_fields[] = {
    RULE(syscalls), RULE(syscall_count), RULE(syscall_prepaid), RULE(entry),
    RULE(steps_call_gas), RULE(builtins.pedersen), RULE(builtins.bitwise),
    RULE(builtins.ec_op), RULE(builtins.poseidon), RULE(builtins.add_mod),
    RULE(builtins.mul_mod), RULE(builtins.blake), RULE(max_depth), RULE(max_event_keys),
    RULE(max_event_data), RULE(max_events), RULE(block_hash_lag), RULE(validate_block_unit),
    RULE(validate_time_unit), RULE(call_execute), RULE(validate_deploy), RULE(any_l1_address)
};

static const Field request_fields[] = {
    {"rules", AT(CvmRequest,rules), NO_RULE, "rules"},
    {"host", AT(CvmRequest,host), CVM_UNSUPPORTED, CVM_WHY_NO_CALLBACK, "host.storage"},
    {"code.image", AT(CvmRequest,code.image), REFUSED, "code.image"},
    {"code.metering", AT(CvmRequest,code.metering), REFUSED, "code.metering"},
    {"code.tx", AT(CvmRequest,code.tx), FINE},
    {"class_hash", AT(CvmRequest,class_hash), FINE},
    {"mode", AT(CvmRequest,mode), REFUSED, "mode"},
    {"kind", AT(CvmRequest,kind), REFUSED, "kind"},
    /* The contract has no entry point zero, and says so as on any Cairo VM. */
    {"selector", AT(CvmRequest,selector), CVM_PANICKED, CVM_WHY_NOTHING, NULL},
    {"caller", AT(CvmRequest,caller), FINE},
    {"contract", AT(CvmRequest,contract), REFUSED, "contract"},
    {"args", AT(CvmRequest,args), REFUSED, "args"},
    {"count", AT(CvmRequest,count), FINE},
    {"gas", AT(CvmRequest,gas), CVM_UNSUPPORTED, CVM_WHY_NO_GAS, "gas"},
    {"steps", AT(CvmRequest,steps), FINE},          /* see steps() */
    {"block", AT(CvmRequest,block), CVM_UNSUPPORTED, CVM_WHY_NO_BLOCK, "block"},
    {"tx", AT(CvmRequest,tx), CVM_UNSUPPORTED, CVM_WHY_NO_TX, "tx"},
    {"flags", AT(CvmRequest,flags), FINE},
    {"seed", AT(CvmRequest,seed), FINE}             /* see random_points in syscalls.c */
};

static const Field block_fields[] = {
    /* Each can be zero, and contract.c checks that the contract saw the zero. */
    {"number", AT(CvmBlockInfo,number), FINE},
    {"timestamp", AT(CvmBlockInfo,timestamp), FINE},
    {"sequencer", AT(CvmBlockInfo,sequencer), FINE}
};

static const Field bound_fields[] = {
    {"resource", AT(CvmBound,resource), REFUSED, "tx.bounds"},
    {"max_amount", AT(CvmBound,max_amount), FINE},
    {"max_price", AT(CvmBound,max_price), FINE}
};

/* A version 3 transaction, then the fields that differ in a version 1. */
static const Field tx_fields[] = {
    {"version", AT(CvmTxInfo,version), REFUSED, "tx.version"},
    {"account", AT(CvmTxInfo,account), FINE},
    {"max_fee", AT(CvmTxInfo,max_fee), FINE},
    {"signature", AT(CvmTxInfo,signature), REFUSED, "tx.signature"},
    {"signature_count", AT(CvmTxInfo,signature_count), FINE},
    {"hash", AT(CvmTxInfo,hash), FINE},
    {"chain_id", AT(CvmTxInfo,chain_id), REFUSED, "tx.chain_id"},
    {"nonce", AT(CvmTxInfo,nonce), FINE},
    {"bounds", AT(CvmTxInfo,bounds), REFUSED, "tx.bounds"},
    {"bound_count", AT(CvmTxInfo,bound_count), REFUSED, "tx.bounds"},
    {"tip", AT(CvmTxInfo,tip), FINE},
    {"paymaster", AT(CvmTxInfo,paymaster), REFUSED, "tx.paymaster"},
    {"paymaster_count", AT(CvmTxInfo,paymaster_count), FINE},
    {"nonce_da_mode", AT(CvmTxInfo,nonce_da_mode), FINE},
    {"fee_da_mode", AT(CvmTxInfo,fee_da_mode), FINE},
    {"deployment", AT(CvmTxInfo,deployment), REFUSED, "tx.deployment"},
    {"deployment_count", AT(CvmTxInfo,deployment_count), FINE},
    {"proof_facts", AT(CvmTxInfo,proof_facts), REFUSED, "tx.proof_facts"},
    {"proof_fact_count", AT(CvmTxInfo,proof_fact_count), FINE}
};

/* The entry points of the contract below: one asks for everything, one for
 * nothing, one for block and transaction. */
#define ALL 1
#define PLAIN 2
#define INFO 3

static void curious(World *w, CvmWord metering)
{
    memset(&script,0,sizeof script);
    entry(&script,CVM_EXTERNAL,num(ALL));
    ask(&script,"StorageRead"); word(&script,0); word(&script,3); answer(&script,4,1);
    ask(&script,"GetBlockHash"); word(&script,990); answer(&script,3,1);
    ask(&script,"GetExecutionInfo"); answer(&script,2,1);
    leave(&script,0,ARGS,0,0);
    entry(&script,CVM_EXTERNAL,num(PLAIN));
    leave(&script,0,ARGS,0,0);
    entry(&script,CVM_EXTERNAL,num(INFO));
    ask(&script,"GetExecutionInfo"); answer(&script,2,1);
    leave(&script,0,ARGS,0,0);
    w->metering[0] = metering;
    place(w,0,&script);
}

/* Set each field to zero in turn. The table must cover the whole struct. */
static void each(World *w, void *data, size_t size, const Field *fields, size_t n)
{
    unsigned char saved[sizeof(CvmTxInfo)];
    const Field *f;
    size_t i, covered;
    assert(size <= sizeof saved);
    for (i = covered = 0; i < n; ++i) {
        f = fields+i;
        assert(f->at == covered);
        covered += f->size;
        memcpy(saved,data,size);
        memset((unsigned char *)data+f->at,0,f->size);
        cvm_worker_call(w->worker,&w->call,&w->r);
        if (w->r.status != f->status || w->r.failure.reason != f->why ||
            (w->r.failure.field ? !f->blamed || strcmp(w->r.failure.field,f->blamed) :
             f->blamed != NULL)) {
            fprintf(stderr,"%s: status %d, reason %d, field %s\n",f->name,w->r.status,
                    w->r.failure.reason,w->r.failure.field ? w->r.failure.field : "none");
            assert(0);
        }
        memcpy(data,saved,size);
    }
    assert(covered == size);
}

/* A request with a value in every field. */
static void fill(World *w, CvmTxInfo *tx, CvmBound bounds[3])
{
    size_t i;
    w->block.timestamp = 1700003599;
    w->block.sequencer = num(88);
    for (i = 0; i < 3; ++i) {
        bounds[i].resource = text(i == 0 ? "L1_GAS" : i == 1 ? "L2_GAS" : "L1_DATA");
        bounds[i].max_amount = num(50+i);
        bounds[i].max_price = num(60+i);
    }
    memset(tx,0,sizeof *tx);
    tx->version = num(3);
    tx->account = num(31);
    tx->signature = w->pool+2;
    tx->signature_count = 3;
    tx->hash = num(33);
    tx->chain_id = text("SN_TEST");
    tx->nonce = num(34);
    tx->bounds = bounds;
    tx->bound_count = 3;
    tx->tip = num(35);
    tx->paymaster = w->pool+9;
    tx->paymaster_count = 2;
    tx->nonce_da_mode = num(36);
    tx->fee_da_mode = num(37);
    tx->deployment = w->pool+12;
    tx->deployment_count = 4;
    tx->proof_facts = w->pool+7;
    tx->proof_fact_count = 1;
    w->call.tx = tx;
    w->call.seed[0] = 1;
    run(w,0,num(ALL));
    assert(is(w,CVM_RETURNED,CVM_WHY_NOTHING) && w->infos == 1);
}

static void fields(void)
{
    World w;
    CvmRules mine;
    CvmPrice table[CVM_SYS_COUNT];
    CvmTxInfo tx;
    CvmBound bounds[3];
    size_t i;
    int way, items;
    for (way = 0; way < WAYS; ++way) {
        open_way(&w,way);
        curious(&w,CVM_BY_GAS);
        fill(&w,&tx,bounds);
        mine = starknet_0_14_4;
        w.call.rules = &mine;
        each(&w,&mine,sizeof mine,rule_fields,COUNT(rule_fields));
        mine.syscalls = table;
        memcpy(table,starknet_syscalls,sizeof table);
        for (i = 0; i < CVM_SYS_COUNT; ++i) {
            table[i].base = 0;
            run(&w,0,num(PLAIN));
            assert(is(&w,CVM_BAD_REQUEST,CVM_WHY_RULES) &&
                   !strcmp(w.r.failure.field,"rules.syscalls[].base"));
            assert(!i || !same(&w.r.failure.syscall,num(0)));
            table[i] = starknet_syscalls[i];
            items = i == CVM_SYS_DEPLOY || i == CVM_SYS_META_TX_V0 || i == CVM_SYS_KECCAK ||
                i == CVM_SYS_SEND_MESSAGE_TO_L1;
            assert(items == (table[i].item != 0));
            table[i].item = items ? 0 : 7;
            run(&w,0,num(PLAIN));
            assert(is(&w,CVM_BAD_REQUEST,CVM_WHY_RULES) &&
                   !strcmp(w.r.failure.field,"rules.syscalls[].item"));
            table[i] = starknet_syscalls[i];
        }
        w.call.rules = &starknet_0_14_4;
        w.call.selector = num(ALL);
        each(&w,&w.call,sizeof w.call,request_fields,COUNT(request_fields));
        w.call.selector = num(INFO);
        each(&w,&w.block,sizeof w.block,block_fields,COUNT(block_fields));
        each(&w,&tx,sizeof tx,tx_fields,COUNT(tx_fields));
        for (i = 0; i < 3; ++i)
            each(&w,bounds+i,sizeof *bounds,bound_fields,COUNT(bound_fields));
        close_world(&w);
    }
}

/* ---- Block and transaction --------------------------------------------- */

static int same_tx(World *w, const CvmTxInfo *tx, const char *field)
{
    w->call.tx = tx;
    run(w,0,num(PLAIN));
    return field ? is(w,CVM_BAD_REQUEST,CVM_WHY_REQUEST) && !strcmp(w->r.failure.field,field) :
        is(w,CVM_RETURNED,CVM_WHY_NOTHING);
}

/* Which transactions exist. Versions 0 to 3, each also as a simulation. */
static void transactions(void)
{
    World w;
    CvmTxInfo full, old, tx;
    CvmBound bounds[3];
    CvmWord v;
    size_t i;
    open_way(&w,0);
    curious(&w,CVM_BY_GAS);
    fill(&w,&full,bounds);
    memset(&old,0,sizeof old);
    old.chain_id = full.chain_id;
    old.max_fee = num(32);
    for (i = 0; i < 2; ++i) for (v = 0; v < 6; ++v) {
        tx = v == 3 ? full : old;
        tx.version.limb[0] = v;
        tx.version.limb[2] = i;
        assert(same_tx(&w,&tx,v <= 3 ? NULL : "tx.version"));
        /* An old one with bounds, a new one without. */
        tx = v == 3 ? old : full;
        tx.version.limb[0] = v;
        tx.version.limb[2] = i;
        assert(same_tx(&w,&tx,v == 3 ? "tx.bounds" : "tx.version"));
    }
    for (i = 1; i < 4; ++i) {
        tx = old;
        tx.version.limb[i] = i == 2 ? 2 : 1;
        assert(same_tx(&w,&tx,"tx.version"));
    }
    /* New fields in an old transaction would be hidden from the contract. */
    tx = old; tx.tip = num(1); assert(same_tx(&w,&tx,"tx.tip"));
    tx = old; tx.nonce_da_mode = num(1); assert(same_tx(&w,&tx,"tx.nonce_da_mode"));
    tx = old; tx.fee_da_mode = num(1); assert(same_tx(&w,&tx,"tx.fee_da_mode"));
    tx = old; tx.paymaster = w.pool; tx.paymaster_count = 1;
    assert(same_tx(&w,&tx,"tx.paymaster"));
    tx = old; tx.deployment = w.pool; tx.deployment_count = 1;
    assert(same_tx(&w,&tx,"tx.deployment"));
    tx = old; tx.proof_facts = w.pool; tx.proof_fact_count = 1;
    assert(same_tx(&w,&tx,"tx.proof_facts"));
    /* A fee in a new one too, and fewer bounds than Starknet has. */
    tx = full; tx.max_fee = num(1); assert(same_tx(&w,&tx,"tx.max_fee"));
    tx = full; tx.bound_count = 1; assert(same_tx(&w,&tx,"tx.bounds"));
    tx = full; tx.bound_count = 2; assert(same_tx(&w,&tx,NULL));
    /* What one class is shown may have another version than its form, but must
     * have a form. */
    w.call.tx = &full;
    tx = full; tx.version = num(1); w.tx[0] = &tx;
    run(&w,0,num(ALL));
    assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING) && w.infos == 1);
    tx.chain_id = num(0);
    run(&w,0,num(ALL));
    assert(is(&w,CVM_BAD_REQUEST,CVM_WHY_REQUEST) && !strcmp(w.r.failure.field,"tx.chain_id"));
    close_world(&w);
}

/* Without a block or a transaction only the contracts that ask for them have no
 * verdict. One that has too little gas for the question hears "Out of gas". */
static void absent(void)
{
    static const struct { const char *name; size_t size; int block, tx; } asks[] = {
        {"GetExecutionInfo", 2, 1, 1}, {"GetBlockHash", 3, 1, 0}, {"MetaTxV0", 8, 0, 1},
        {"StorageRead", 4, 0, 0}
    };
    World w;
    size_t i, k, n;
    int way;
    for (way = 0; way < WAYS; ++way) {
        open_way(&w,way);
        memset(&script,0,sizeof script);
        for (n = 0; n < 2*COUNT(asks); ++n) {
            i = n%COUNT(asks);
            entry(&script,CVM_EXTERNAL,num(1+n));
            ask(&script,asks[i].name);
            if (i == 1) word(&script,990);
            if (i == 2) {
                word(&script,1);
                put(&script,hex("0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad"));
                args(&script,0,0); args(&script,0,0);
            }
            if (i == 3) { word(&script,0); word(&script,3); }
            answer(&script,asks[i].size,1+n/COUNT(asks));  /* one cell, or a failure's two */
            leave(&script,0,ARGS,0,0);
        }
        /* The contract that a meta transaction reaches. */
        entry(&script,CVM_EXTERNAL,
              hex("0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad"));
        leave(&script,0,ARGS,0,0);
        place(&w,0,&script);
        for (k = 0; k < 4; ++k) for (i = 0; i < COUNT(asks); ++i) {
            w.call.block = k & 1 ? &w.block : NULL;
            w.call.tx = k & 2 ? &w.info : NULL;
            w.call.gas = 100000000;
            if (i == 2 && w.call.tx) continue;      /* has more answers, see syscalls.c */
            run(&w,0,num(1+i));
            if (asks[i].block && !w.call.block)
                assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_NO_BLOCK) &&
                       !strcmp(w.r.failure.field,"block") &&
                       same(&w.r.failure.syscall,text(asks[i].name)));
            else if (asks[i].tx && !w.call.tx)
                assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_NO_TX) &&
                       !strcmp(w.r.failure.field,"tx") &&
                       same(&w.r.failure.syscall,text(asks[i].name)));
            else assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING));
            /* Out of gas comes first: that answer needs no block. */
            w.call.gas = 10001;
            run(&w,0,num(1+COUNT(asks)+i));
            assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING) && w.r.gas_used == 10000);
        }
        close_world(&w);
    }
}

/* request.steps is needed only by a class that is metered by steps. */
static void steps(void)
{
    World w;
    int way;
    for (way = 0; way < WAYS; ++way) {
        open_way(&w,way);
        curious(&w,CVM_BY_STEPS);
        w.call.steps = 0;
        run(&w,0,num(PLAIN));
        assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_NO_STEPS) && !strcmp(w.r.failure.field,"steps"));
        w.call.steps = 1;
        run(&w,0,num(PLAIN));
        assert(is(&w,CVM_ENDED,CVM_WHY_STEPS));
        w.call.steps = 1000;
        w.call.gas = 0;             /* what a steps-metered call does not need */
        run(&w,0,num(ALL));
        assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING));
        close_world(&w);
    }
}

/* ---- Callbacks --------------------------------------------------------- */

/* They say OK and write nothing. */
static int silent_slot(void *data, const Felt *a, const Felt *b, Felt *c)
{ (void)data; (void)a; (void)b; (void)c; return CVM_HOST_OK; }
static int silent_class(void *data, const Felt *a, Felt *b)
{ (void)data; (void)a; (void)b; return CVM_HOST_OK; }
static int silent_code(void *data, const Felt *a, CvmCode *b)
{ (void)data; (void)a; (void)b; return CVM_HOST_OK; }
static int silent_hash(void *data, CvmWord a, Felt *b)
{ (void)data; (void)a; (void)b; return CVM_HOST_OK; }
static int silent_address(void *data, const CvmDeploy *a, Felt *b)
{ (void)data; (void)a; (void)b; return CVM_HOST_OK; }
static int silent_meta(void *data, const CvmMetaTx *a, CvmTxInfo *b)
{ (void)data; (void)a; (void)b; return CVM_HOST_OK; }
static int silent_secp(void *data, const CvmSecp *a, CvmSecpPoint *b)
{ (void)data; (void)a; (void)b; return CVM_HOST_OK; }

/* The callback that each entry point needs, missing and silent. */
static void callbacks(void)
{
    static const char *const names[] = {
        "host.storage", "host.class_hash", "host.class_code", "host.block_hash",
        "host.deploy_address", "host.meta_tx", "host.secp"};
    World w;
    CvmCallbacks good;
    size_t i;
    int way, silent;
    for (way = 0; way < WAYS; ++way) {
        open_way(&w,way);
        memset(&script,0,sizeof script);
        for (i = 0; i < COUNT(names); ++i) {
            entry(&script,CVM_EXTERNAL,num(1+i));
            switch (i) {
            case 0: ask(&script,"StorageRead"); word(&script,0); word(&script,3); break;
            case 1: ask(&script,"GetClassHashAt"); word(&script,2); break;
            case 2: ask(&script,"ReplaceClass"); word(&script,103); break;
            case 3: ask(&script,"GetBlockHash"); word(&script,990); break;
            case 4: ask(&script,"Deploy"); word(&script,100); word(&script,900);
                args(&script,0,0); word(&script,0); break;
            case 5: ask(&script,"MetaTxV0"); word(&script,1);
                put(&script,hex("0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad"));
                args(&script,0,0); args(&script,0,0); break;
            case 6: ask(&script,"Secp256k1New"); word(&script,1); word(&script,0);
                word(&script,2); word(&script,0); break;
            }
            answer(&script,script.cursor,2);
            leave(&script,0,ARGS,0,0);
        }
        place(&w,0,&script);
        good = w.host;
        for (silent = 0; silent < 2; ++silent) for (i = 0; i < COUNT(names); ++i) {
            w.host = good;
            switch (i) {
            case 0: w.host.storage = silent ? silent_slot : NULL; break;
            case 1: w.host.class_hash = silent ? silent_class : NULL; break;
            case 2: w.host.class_code = silent ? silent_code : NULL; break;
            case 3: w.host.block_hash = silent ? silent_hash : NULL; break;
            case 4: w.host.deploy_address = silent ? silent_address : NULL; break;
            case 5: w.host.meta_tx = silent ? silent_meta : NULL; break;
            case 6: w.host.secp = silent ? silent_secp : NULL; break;
            }
            run(&w,0,num(1+i));
            assert(silent ? is(&w,CVM_HOST_FAILED,CVM_WHY_HOST_FAIL) :
                   is(&w,CVM_UNSUPPORTED,CVM_WHY_NO_CALLBACK));
            assert(!strcmp(w.r.failure.field,names[i]));
        }
        close_world(&w);
    }
}

int main(void)
{
    prices();
    prime_calls();
    fields();
    transactions();
    absent();
    steps();
    callbacks();
    puts("missing prices, rules, fields, block, transaction, steps and callback answers");
    return 0;
}
