/* A contract compiled from Cairo, against what Starknet's own implementation
 * said about it. starknet.py feeds this program the class and then
 * starknet/expected.txt: tables of rules with the calls under each. The same
 * words, gas, steps, holes and builtins have to come out, on every loop. Then
 * parts of the call are left out. After them come the texts of failed
 * transactions, and last the rules of every version. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "read_class.h"
#include "revert_text.h"
#include "starknet_0_14_4.h"

#define ITEMS 16
#define ARGUMENTS 512
#define LETTERS 20000
#define WAYS 4                  /* fast, checked, traced, counting holes */
#define COUNT(x) (sizeof (x)/sizeof *(x))

static int line;
#define CHECK(x) do if (!(x)) { \
    fprintf(stderr,"%s:%d: %s, case %d %s\n",__FILE__,__LINE__,#x,line,name); exit(1); \
} while (0)

/* ---- The input ---------------------------------------------------------- */

static char name[64];

static void expect(const char *word)
{
    char got[128];
    CHECK(scanf("%127s",got) == 1);
    if (strcmp(got,word)) {
        fprintf(stderr,"%s, expected %s\n",got,word);
        CHECK(0);
    }
}

static CvmWord number(const char *label)
{
    CvmWord n;
    if (label) expect(label);
    CHECK(scanf("%lu",&n) == 1);
    return n;
}

static Felt felt(const char *label)
{
    char text[80];
    Felt x;
    if (label) expect(label);
    CHECK(scanf("%79s",text) == 1 && felt_parse(&x,text));
    return x;
}

static size_t felts(const char *label, Felt *out, size_t most)
{
    size_t i, n;
    n = number(label);
    CHECK(n <= most);
    for (i = 0; i < n; ++i) out[i] = felt(NULL);
    return n;
}

/* A transaction with room for its lists. */
typedef struct {
    CvmTxInfo info;
    Felt signature[ITEMS], paymaster[ITEMS], deployment[ITEMS], facts[ITEMS];
    Felt flat[3*ITEMS];
    CvmBound bounds[ITEMS];
} Tx;

static void read_tx(Tx *t)
{
    char form[8];
    CvmTxInfo *x;
    size_t i;
    memset(t,0,sizeof *t);
    x = &t->info;
    x->version = felt("version");
    x->account = felt("account");
    x->max_fee = felt("max_fee");
    x->signature_count = felts("signature",t->signature,ITEMS);
    x->signature = x->signature_count ? t->signature : NULL;
    x->hash = felt("hash");
    x->chain_id = felt("chain");
    x->nonce = felt("nonce");
    CHECK(scanf("%7s",form) == 1);
    if (!strcmp(form,"old")) return;
    x->bound_count = felts("bounds",t->flat,3*ITEMS)/3;
    for (i = 0; i < x->bound_count; ++i) {
        t->bounds[i].resource = t->flat[3*i];
        t->bounds[i].max_amount = t->flat[3*i+1];
        t->bounds[i].max_price = t->flat[3*i+2];
    }
    x->bounds = t->bounds;
    x->tip = felt("tip");
    x->paymaster_count = felts("paymaster",t->paymaster,ITEMS);
    x->paymaster = x->paymaster_count ? t->paymaster : NULL;
    x->nonce_da_mode = felt("nonce_da_mode");
    x->fee_da_mode = felt("fee_da_mode");
    x->deployment_count = felts("deployment",t->deployment,ITEMS);
    x->deployment = x->deployment_count ? t->deployment : NULL;
    x->proof_fact_count = felts("proof_facts",t->facts,ITEMS);
    x->proof_facts = x->proof_fact_count ? t->facts : NULL;
}

/* ---- The rules ---------------------------------------------------------- */

/* In the order of CvmSys, so a price at a wrong index shows. */
static const char *const syscalls[] = {
    "CallContract", "Deploy", "EmitEvent", "GetBlockHash", "GetClassHashAt",
    "GetExecutionInfo", "Keccak", "LibraryCall", "MetaTxV0", "ReplaceClass",
    "Secp256k1Add", "Secp256k1GetPointFromX", "Secp256k1GetXy", "Secp256k1Mul",
    "Secp256k1New", "Secp256r1Add", "Secp256r1GetPointFromX", "Secp256r1GetXy",
    "Secp256r1Mul", "Secp256r1New", "SendMessageToL1", "Sha256ProcessBlock",
    "Sha512ProcessBlock", "StorageRead", "StorageWrite"};
static CvmPrice prices[CVM_SYS_COUNT];

/* Many versions have builtins that cost nothing. */
static CvmWord builtin_price(const char *label)
{
    CvmWord n;
    n = number(label);
    return n ? n : CVM_FREE;
}

static void read_rules(CvmRules *r)
{
    size_t i;
    memset(r,0,sizeof *r);
    CHECK(COUNT(syscalls) == CVM_SYS_COUNT);
    for (i = 0; i < CVM_SYS_COUNT; ++i) {
        expect("syscall");
        expect(syscalls[i]);
        prices[i].base = number(NULL);
        prices[i].item = number(NULL);
        if (!prices[i].item && (i == CVM_SYS_DEPLOY || i == CVM_SYS_KECCAK ||
                                i == CVM_SYS_META_TX_V0 || i == CVM_SYS_SEND_MESSAGE_TO_L1))
            prices[i].item = CVM_FREE;
        if (!prices[i].base) prices[i].base = CVM_NO_PRICE; /* came later */
    }
    r->syscalls = prices;
    r->syscall_count = CVM_SYS_COUNT;
    r->syscall_prepaid = number("prepaid");
    r->entry = number("entry");
    r->steps_call_gas = number("steps_call_gas");
    r->builtins.pedersen = builtin_price("pedersen");
    r->builtins.bitwise = builtin_price("bitwise");
    r->builtins.ec_op = builtin_price("ec_op");
    r->builtins.poseidon = builtin_price("poseidon");
    r->builtins.add_mod = builtin_price("add_mod");
    r->builtins.mul_mod = builtin_price("mul_mod");
    r->builtins.blake = builtin_price("blake");
    r->max_depth = number("max_depth");
    r->max_event_keys = number("max_event_keys");
    r->max_event_data = number("max_event_data");
    r->max_events = number("max_events");
    r->block_hash_lag = number("block_hash_lag");
    r->validate_block_unit = number("validate_block_unit");
    r->validate_time_unit = number("validate_time_unit");
    r->call_execute = number("call_execute");
    r->validate_deploy = number("validate_deploy");
    r->any_l1_address = CVM_FORBIDDEN;
}

/* ---- The host ----------------------------------------------------------- */

enum { PLAIN = 0xc1a55, BOUND = 0xb0, DATA_GAS = 0xda };   /* class hashes */

typedef struct {
    CvmClass *image;
    CvmWord metering;
    Felt meta_hash;
} Host;

static CvmWord class_at(const Felt *contract)
{
    switch (contract->limb[0]) {
    case 0x100: case 0x200: return PLAIN;
    case 0x300: return BOUND;
    case 0x400: return DATA_GAS;
    }
    return 0;
}

/* What the rules of the version say about the class. */
static CvmWord shown(CvmWord class_hash)
{
    return class_hash == BOUND ? CVM_SHOW_VERSION_1 : class_hash == DATA_GAS ? CVM_SHOW_TWO_BOUNDS : 0;
}

static int class_hash(void *context, const Felt *contract, Felt *hash)
{
    (void)context;
    memset(hash,0,sizeof *hash);
    hash->limb[0] = class_at(contract);
    return CVM_HOST_OK;
}

static int class_code(void *context, const Felt *hash, CvmCode *code)
{
    Host *h = context;
    if (hash->limb[0] == 0xdead) return CVM_HOST_NONE;
    code->image = h->image;
    code->metering = h->metering;
    code->shown = shown(hash->limb[0]);
    return CVM_HOST_OK;
}

static int block_hash(void *context, CvmWord n, Felt *hash)
{
    (void)context;
    memset(hash,0,sizeof *hash);
    hash->limb[0] = n+5000;
    return CVM_HOST_OK;
}

/* Computing it is the host's work: this is the one that Starknet computed. */
static int meta_tx(void *context, const CvmMetaTx *meta, CvmTxInfo *info)
{
    Host *h = context;
    (void)meta;
    info->hash = h->meta_hash;
    return CVM_HOST_OK;
}

/* ---- One case ----------------------------------------------------------- */

typedef struct {
    CvmWord gas_used, failed, steps, holes, by_steps_failed;
    CvmWord builtins[CVM_MUL_MOD+1];
    Felt result[2][64];         /* by gas, by steps */
    size_t count[2];
} Answer;

static CvmWord *price(CvmRules *r, size_t i)
{
    CvmWord *all[7];
    all[0] = &r->builtins.pedersen; all[1] = &r->builtins.bitwise;
    all[2] = &r->builtins.ec_op; all[3] = &r->builtins.poseidon;
    all[4] = &r->builtins.add_mod; all[5] = &r->builtins.mul_mod;
    all[6] = &r->builtins.blake;
    return all[i];
}
static const char *const priced[] = {
    "pedersen", "bitwise", "ec_op", "poseidon", "add_mod", "mul_mod", "blake"};
static Felt reads_price[7];             /* the entry point with that name */

static void compare(CvmWorker *w, CvmRequest *q, const Answer *a, int by_steps)
{
    CvmReceipt r;
    size_t i;
    cvm_worker_call(w,q,&r);
    if (r.failure.reason) fprintf(stderr,"%s\n",cvm_reason_text(r.failure.reason));
    CHECK(r.status == (CvmStatus)(by_steps ? a->by_steps_failed : a->failed));
    CHECK(r.result_count == a->count[by_steps]);
    for (i = 0; i < r.result_count; ++i)
        if (memcmp(r.result+i,a->result[by_steps]+i,sizeof(Felt))) {
            fprintf(stderr,"word %lu: %lx, expected %lx\n",(CvmWord)i,r.result[i].limb[0],
                    a->result[by_steps][i].limb[0]);
            CHECK(!"the same result");
        }
    if (!by_steps) CHECK(r.gas_used == a->gas_used);
    /* Two calls of one case take other paths only if one of them is out of gas. */
    CHECK(r.total.steps == a->steps);
    for (i = 0; i <= CVM_MUL_MOD; ++i) CHECK(r.total.builtins[i] == a->builtins[i]);
    if (by_steps || (q->flags & CVM_COUNT_HOLES)) CHECK(r.total.holes == a->holes);
    else CHECK(r.total.holes == CVM_NOT_COUNTED);
}

/* The same call without its block, its transaction or one of the prices. */
static void leave_out(CvmWorker *w, CvmRequest *q, const Answer *a, const char *entry, size_t *missing)
{
    CvmRequest less;
    CvmReceipt r;
    CvmRules rules;
    size_t i;
    int needs_info;
    needs_info = strcmp(entry,"block_hash") &&
        (strcmp(entry,"direct_execute") || q->rules->call_execute == CVM_ALLOWED);
    for (i = 0; i < COUNT(priced); ++i) needs_info = needs_info && strcmp(entry,priced[i]);
    less = *q;
    less.block = NULL;
    cvm_worker_call(w,&less,&r);
    if (needs_info || !strcmp(entry,"block_hash"))
        CHECK(r.status == CVM_UNSUPPORTED && r.failure.reason == CVM_WHY_NO_BLOCK);
    else CHECK(r.status == (CvmStatus)a->failed);
    less = *q;
    less.tx = NULL;
    cvm_worker_call(w,&less,&r);
    if (needs_info) CHECK(r.status == CVM_UNSUPPORTED && r.failure.reason == CVM_WHY_NO_TX);
    else CHECK(r.status == (CvmStatus)a->failed);
    for (i = 0; i < COUNT(priced); ++i) {
        rules = *q->rules;
        less = *q;
        less.rules = &rules;
        *price(&rules,i) = CVM_NO_PRICE;
        cvm_worker_call(w,&less,&r);
        if (r.status == CVM_UNSUPPORTED) {
            CHECK(r.failure.reason == CVM_WHY_PRICE && !r.result);
            ++*missing;
        } else CHECK(r.status == (CvmStatus)a->failed && r.gas_used == a->gas_used);
        if (!strcmp(entry,priced[i])) CHECK(r.status == CVM_UNSUPPORTED);
        *price(&rules,i) = 0;
        CHECK(cvm_worker_call(w,&less,&r) == CVM_BAD_REQUEST &&
              r.failure.reason == CVM_WHY_RULES && strstr(r.failure.field,priced[i]));
    }
}

static void one_case(CvmWorker *const workers[3], const CvmClass *image, const CvmRules *rules,
                     const CvmBlockInfo *block, size_t *missing)
{
    static const struct { const char *name; CvmBuiltin kind; } builtins[] = {
        {"pedersen", CVM_PEDERSEN}, {"range_check", CVM_RANGE128}, {"bitwise", CVM_BITWISE},
        {"ec_op", CVM_EC_OP}, {"poseidon", CVM_POSEIDON}, {"range_check96", CVM_RANGE96},
        {"add_mod", CVM_ADD_MOD}, {"mul_mod", CVM_MUL_MOD}, {"segment_arena", CVM_ARENA}};
    static Tx tx;
    static Answer a;
    CvmCallbacks callbacks;
    CvmRequest q;
    Host host;
    Felt data[ITEMS];
    char word[64];
    size_t k, n;
    int way, by_steps;
    memset(&q,0,sizeof q);
    memset(&a,0,sizeof a);
    memset(&host,0,sizeof host);
    memset(&callbacks,0,sizeof callbacks);
    expect("case");
    CHECK(scanf("%63s",name) == 1);
    ++line;
    q.mode = number("mode");
    q.kind = number("kind");
    q.contract = felt("contract");
    q.caller = felt("caller");
    q.selector = felt("selector");
    for (k = 0; k < COUNT(priced); ++k) if (!strcmp(name,priced[k])) reads_price[k] = q.selector;
    q.count = felts("data",data,ITEMS);
    q.args = data;
    read_tx(&tx);
    q.tx = &tx.info;
    q.gas = number("gas");
    a.gas_used = number(NULL);
    a.failed = number("failed");
    a.count[0] = felts("result",a.result[0],COUNT(a.result[0]));
    a.steps = number("steps");
    a.holes = number(NULL);
    n = number("builtins");
    for (; n--;) {
        CHECK(scanf("%63s",word) == 1);
        for (k = 0; k < COUNT(builtins) && strcmp(word,builtins[k].name); ++k) {}
        CHECK(k < COUNT(builtins));
        a.builtins[builtins[k].kind] = number(NULL);
    }
    a.by_steps_failed = number("by_steps");
    a.count[1] = felts("result",a.result[1],COUNT(a.result[1]));

    host.image = (CvmClass *)image;
    if (a.count[0] > 11) host.meta_hash = a.result[0][11];
    callbacks.context = &host;
    callbacks.class_hash = class_hash;
    callbacks.class_code = class_code;
    callbacks.block_hash = block_hash;
    callbacks.meta_tx = meta_tx;
    q.host = &callbacks;
    q.rules = rules;
    q.block = block;
    q.steps = 1000000;
    q.seed[0] = 1;                      /* the point does not show in the result */
    q.class_hash.limb[0] = class_at(&q.contract);
    q.code.image = image;
    q.code.shown = shown(q.class_hash.limb[0]);
    for (way = 0; way < WAYS; ++way) for (by_steps = 0; by_steps < 2; ++by_steps) {
        host.metering = q.code.metering = by_steps ? CVM_BY_STEPS : CVM_BY_GAS;
        q.flags = way == 3 ? CVM_COUNT_HOLES : 0;
        compare(workers[way%3],&q,&a,by_steps);
        if (!by_steps) leave_out(workers[way%3],&q,&a,name,missing);
    }
}

static CvmWord texts;                   /* compared, on all ways */

/* What Starknet writes about a failed transaction, letter by letter. */
static void one_text(CvmWorker *const workers[3], const CvmClass *image, const CvmRules *rules,
                     const CvmBlockInfo *block, int strip)
{
    static Tx tx;
    static Felt data[ARGUMENTS];
    static char expected[2][LETTERS], got[LETTERS];
    static const char *const metered[] = {"by_steps", "by_gas"};
    CvmCallbacks callbacks;
    CvmRequest q;
    CvmReceipt r;
    Host host;
    size_t i, n[2], length;
    int way, by_gas;
    memset(&q,0,sizeof q);
    memset(&tx,0,sizeof tx);
    memset(&host,0,sizeof host);
    memset(&callbacks,0,sizeof callbacks);
    expect("text");
    CHECK(scanf("%63s",name) == 1);
    ++line;
    q.mode = number("mode");
    q.kind = number("kind");
    q.contract = felt("contract");
    q.caller = felt("caller");
    q.selector = felt("selector");
    q.count = felts("data",data,ARGUMENTS);
    q.args = data;
    q.steps = number("steps");
    for (by_gas = 0; by_gas < 2; ++by_gas) {
        n[by_gas] = number(metered[by_gas]);
        CHECK(n[by_gas] < LETTERS && getchar() == '\n');
        for (i = 0; i < n[by_gas]; ++i) expected[by_gas][i] = (char)getchar();
        expected[by_gas][i] = 0;
    }
    tx.info.version.limb[0] = 1;
    tx.info.chain_id.limb[0] = 1;
    host.image = (CvmClass *)image;
    callbacks.context = &host;
    callbacks.class_hash = class_hash;
    callbacks.class_code = class_code;
    callbacks.block_hash = block_hash;
    callbacks.deploy_address = cvm_deploy_address;
    callbacks.meta_tx = meta_tx;
    q.host = &callbacks;
    q.rules = rules;
    q.block = block;
    q.tx = &tx.info;
    q.gas = 1000000000;
    q.class_hash.limb[0] = class_at(&q.contract);
    q.code.image = image;
    for (way = 0; way < 3; ++way) for (by_gas = 0; by_gas < 2; ++by_gas) {
        host.metering = q.code.metering = by_gas ? CVM_BY_GAS : CVM_BY_STEPS;
        cvm_worker_call(workers[way],&q,&r);
        CHECK((r.status == CVM_RETURNED) == !n[by_gas]);    /* steps are no limit by gas */
        texts += n[by_gas] > 0;
        length = revert_text(got,sizeof got,workers[way],&q,&r,strip);
        if (length != n[by_gas] || memcmp(got,expected[by_gas],length)) {
            fprintf(stderr,"%s: status %d, %s\n--- expected\n%s\n--- got\n%.*s\n",
                    metered[by_gas],r.status,cvm_reason_text(r.failure.reason),
                    expected[by_gas],(int)length,got);
            CHECK(!"the same text");
        }
    }
}

/* The published rules of a version can be given as they are, and a contract can
 * read each builtin price in them. */
static void every_version(CvmWorker *w, const CvmClass *image)
{
    static const Felt one = {{1,0,0,0}};
    CvmRules rules;
    CvmRequest q;
    CvmReceipt r;
    size_t i;
    expect("rules");
    CHECK(scanf("%63s",name) == 1);
    read_rules(&rules);
    memset(&q,0,sizeof q);
    q.rules = &rules;
    q.code.image = image;
    q.code.metering = CVM_BY_GAS;
    q.mode = CVM_EXECUTE;
    q.kind = CVM_EXTERNAL;
    q.contract = one;
    q.args = &one;
    q.count = 1;
    q.gas = 1000000000;
    q.seed[0] = 1;
    for (i = 0; i < COUNT(priced); ++i) {
        q.selector = reads_price[i];
        cvm_worker_call(w,&q,&r);
        if (r.failure.field) fprintf(stderr,"%s\n",r.failure.field);
        CHECK(r.status == CVM_RETURNED);
    }
}

int main(void)
{
    CvmEngine *e;
    CvmClass *image;
    CvmWorker *w[3];
    CvmLimits l;
    CvmRules rules;
    CvmBlockInfo block;
    size_t i, n, set, missing, failures;
    int strip;
    const char *why;
    static const char *const sets[] = {"starknet_0_14_4", "primes", "starknet_0_13_3_by_gas"};
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,&e));
    image = read_class(stdin,e,&why);
    if (!image) fprintf(stderr,"%s\n",why);
    CHECK(image);
    for (i = 0; i < 3; ++i) {
        memset(&l,0,sizeof l);
        l.steps = 65536;
        l.flags = i == 1 ? CVM_WORKER_CHECKED : i == 2 ? CVM_WORKER_TRACE : 0;
        CHECK(!cvm_worker_create(e,&l,w+i));
    }
    missing = 0;
    for (set = 0; set < COUNT(sets); ++set) {
        expect("rules");
        expect(sets[set]);
        read_rules(&rules);
        if (!set) {
            /* The table that this repository ships is the one of Starknet. */
            CHECK(!memcmp(prices,starknet_syscalls,sizeof prices));
            rules.syscalls = starknet_syscalls;
            CHECK(!memcmp(&rules,&starknet_0_14_4,sizeof rules));
        }
        memset(&block,0,sizeof block);
        block.number = number("block");
        block.timestamp = number(NULL);
        block.sequencer = felt(NULL);
        n = number("cases");
        CHECK(n >= 40);
        while (n--) one_case(w,image,&rules,&block,&missing);
    }
    CHECK(missing);
    failures = number("texts");
    for (set = 0; set < 2; ++set) {
        expect("rules");
        CHECK(scanf("%63s",name) == 1);
        read_rules(&rules);
        strip = (int)number("strip");
        for (i = 0; i < failures; ++i) one_text(w,image,&rules,&block,strip);
    }
    n = number("versions");
    for (i = 0; i < n; ++i) every_version(w[0],image);
    for (i = 0; i < 3; ++i) cvm_worker_destroy(w[i]);
    cvm_class_destroy(image);
    cvm_engine_destroy(e);
    printf("starknet: %d calls of a compiled contract as on Starknet, %lu without a price, "
           "%lu texts of failures, the rules of %lu versions\n",line,(CvmWord)missing,
           texts/3,(CvmWord)n);
    return 0;
}
