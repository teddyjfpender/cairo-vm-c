/* Trees of calls, compared with Starknet's own implementation. play.py feeds this
 * program the class of starknet/src/play.cairo and the scripts in starknet/play.txt.
 * It prints the whole receipt of each in the words of the Rust types CallInfo and
 * StateMaps, so it also shows how a node fills those: docs/node.md. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "read_class.h"
#include "revert_text.h"
#include "starknet_0_14_4.h"

#define MANY 4096
#define LETTERS 20000
/* __validate__ and play */
#define VALIDATE "0x162da33a4585851fe8d3af3c2a9c60b557814e221e0d4f30ff0b2189d9c7775"
#define PLAY "0x21c4a0db2b08b026c4e31bf76d5dd9b92aa54c0978df57474355786073775e8"
#define COUNT(x) (sizeof (x)/sizeof *(x))
#define CHECK(x) do if (!(x)) { \
    fprintf(stderr,"%s:%d: %s, run %s\n",__FILE__,__LINE__,#x,name); exit(1); \
} while (0)

enum { BY_GAS = 0xc1a55, BY_STEPS = 0xc1a56 };              /* class hashes */
enum { A = 0x100, B = 0x200, C = 0x300, OLD = 0x400 };      /* contracts */

static char name[64];
static const CvmClass *image;

/* ---- Felts --------------------------------------------------------------- */

static int same(const Felt *a, const Felt *b) { return !memcmp(a,b,sizeof *a); }

static int is(const Felt *a, CvmWord n)
{
    return a->limb[0] == n && !(a->limb[1] | a->limb[2] | a->limb[3]);
}

static Felt small(CvmWord n)
{
    Felt x;
    memset(&x,0,sizeof x);
    x.limb[0] = n;
    return x;
}

static int order(const void *a, const void *b)
{
    const Felt *x = (const Felt *)a, *y = (const Felt *)b;
    int i;
    for (i = 3; i; --i) if (x->limb[i] != y->limb[i]) break;
    return x->limb[i] < y->limb[i] ? -1 : x->limb[i] > y->limb[i];
}

static void print(const Felt *x)
{
    int i;
    for (i = 3; i && !x->limb[i]; --i) {}
    printf(" 0x%lx",x->limb[i]);
    while (i--) printf("%016lx",x->limb[i]);
}

static void print_list(const char *label, const Felt *x, size_t n)
{
    printf("%s %lu",label,(CvmWord)n);
    while (n--) print(x++);
    printf("\n");
}

static void print_one(const char *label, const Felt *x)
{
    printf("%s",label);
    print(x);
    printf("\n");
}

static Felt read_felt(void)
{
    char text[80];
    Felt x;
    CHECK(scanf("%79s",text) == 1 && felt_parse(&x,text));
    return x;
}

static size_t read_list(Felt *x, size_t most)
{
    size_t i, n;
    CHECK(scanf("%lu",&n) == 1 && n <= most);
    for (i = 0; i < n; ++i) x[i] = read_felt();
    return n;
}

/* ---- The host ------------------------------------------------------------- */

/* Even keys of the first contracts have a value from the start. */
static Felt at_first(const Felt *contract, const Felt *key)
{
    Felt x, end;
    end = small(OLD);
    x = small(0);
    if (!(key->limb[0] & 1) && order(contract,&end) <= 0) felt_add(&x,key,contract);
    return x;
}

static CvmWord class_at_first(const Felt *contract)
{
    if (is(contract,OLD)) return BY_STEPS;
    return is(contract,A) || is(contract,B) || is(contract,C) ? BY_GAS : 0;
}

static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    (void)context;
    *value = at_first(contract,key);
    return CVM_HOST_OK;
}

static int class_hash(void *context, const Felt *contract, Felt *hash)
{
    (void)context;
    *hash = small(class_at_first(contract));
    return CVM_HOST_OK;
}

static int class_code(void *context, const Felt *hash, CvmCode *code)
{
    (void)context;
    if (!is(hash,BY_GAS) && !is(hash,BY_STEPS)) return CVM_HOST_NONE;
    code->image = image;
    code->metering = is(hash,BY_GAS) ? CVM_BY_GAS : CVM_BY_STEPS;
    return CVM_HOST_OK;
}

static int block_hash(void *context, CvmWord n, Felt *hash)
{
    (void)context;
    *hash = small(n+5000);
    return CVM_HOST_OK;
}

/* No script looks at the hash of the transaction. */
static int meta_tx(void *context, const CvmMetaTx *meta, CvmTxInfo *info)
{
    (void)context;
    (void)meta;
    info->hash = small(1);
    return CVM_HOST_OK;
}

/* The points that Starknet's implementation gave: a flag and four halves each.
 * The questions come in the order of curve() in play.cairo. */
static Felt points[40];
static size_t point_count, asked;

static CvmSecpPoint point(size_t i)
{
    CvmSecpPoint p;
    const Felt *x;
    x = points+5*i+1;
    p.x.limb[0] = x[0].limb[0]; p.x.limb[1] = x[0].limb[1];
    p.x.limb[2] = x[1].limb[0]; p.x.limb[3] = x[1].limb[1];
    p.y.limb[0] = x[2].limb[0]; p.y.limb[1] = x[2].limb[1];
    p.y.limb[2] = x[3].limb[0]; p.y.limb[3] = x[3].limb[1];
    return p;
}

static int secp(void *context, const CvmSecp *s, CvmSecpPoint *out)
{
    static const struct { int op, a, b; } questions[] = {{CVM_SECP_NEW,0,-1}, {CVM_SECP_FROM_X,-1,-1},
        {CVM_SECP_ADD,0,1}, {CVM_SECP_MUL,0,-1}, {CVM_SECP_ADD,2,3}, {CVM_SECP_NEW,-1,-1},
        {CVM_SECP_FROM_X,-1,-1}};
    const CvmRequest *q = (const CvmRequest *)context;
    CvmSecpPoint a, b;
    size_t i;
    i = asked++;
    CHECK(point_count == 40 && i < COUNT(questions) && s->op == questions[i].op);
    CHECK(s->curve == (is(q->args+1,17) ? CVM_SECP256R1 : CVM_SECP256K1));
    if (questions[i].a >= 0) {
        a = point((size_t)questions[i].a);
        CHECK(!memcmp(&a,&s->a,sizeof a));
    }
    if (questions[i].b >= 0) {
        b = point((size_t)questions[i].b);
        CHECK(!memcmp(&b,&s->b,sizeof b));
    }
    if (s->op == CVM_SECP_FROM_X) CHECK(is(q->args+2,(CvmWord)s->odd));
    if (s->op == CVM_SECP_MUL) CHECK(!memcmp(&s->scalar,q->args+3,sizeof s->scalar));
    if (is(points+5*i,0)) return CVM_HOST_NONE;
    *out = point(i);
    return CVM_HOST_OK;
}

/* ---- The receipt ----------------------------------------------------------- */

static const char *const syscalls[] = {
    "CallContract", "Deploy", "EmitEvent", "GetBlockHash", "GetClassHashAt",
    "GetExecutionInfo", "Keccak", "LibraryCall", "MetaTxV0", "ReplaceClass",
    "Secp256k1Add", "Secp256k1GetPointFromX", "Secp256k1GetXy", "Secp256k1Mul",
    "Secp256k1New", "Secp256r1Add", "Secp256r1GetPointFromX", "Secp256r1GetXy",
    "Secp256r1Mul", "Secp256r1New", "SendMessageToL1", "Sha256ProcessBlock",
    "Sha512ProcessBlock", "StorageRead", "StorageWrite"};

/* What call i saw of one kind: the values in order, or the places sorted, once each. */
static void print_seen(const CvmReceipt *r, size_t i, const char *values, const char *places,
                       CvmWord kind, CvmWord other)
{
    static Felt value[MANY], place[MANY];
    const CvmAccess *a;
    size_t k, n, m;
    for (k = n = m = 0; k < r->access_count; ++k) {
        a = r->accesses+k;
        if (a->call != i || (a->kind != kind && a->kind != other)) continue;
        CHECK(n < MANY && m < MANY);
        if (a->kind == kind) value[n++] = a->value;
        place[m++] = kind == CVM_ACCESS_CLASS_HASH ? a->contract : a->key;
    }
    print_list(values,value,n);
    qsort(place,m,sizeof *place,order);
    for (k = n = 0; k < m; ++k) if (!n || !same(place+n-1,place+k)) place[n++] = place[k];
    print_list(places,place,n);
}

static void print_call(const CvmWorker *w, const CvmReceipt *r, size_t i)
{
    static const struct { const char *name; CvmBuiltin kind; } builtins[] = {
        {"range_check", CVM_RANGE128}, {"pedersen", CVM_PEDERSEN}, {"bitwise", CVM_BITWISE},
        {"ec_op", CVM_EC_OP}, {"poseidon", CVM_POSEIDON}, {"range_check96", CVM_RANGE96},
        {"add_mod", CVM_ADD_MOD}, {"mul_mod", CVM_MUL_MOD}};
    const CvmCall *c;
    const CvmUsage *u;
    size_t k;
    int by_steps;
    c = cvm_call_at(w,i);
    by_steps = c->metering == CVM_BY_STEPS;
    printf("call %lu parent ",(CvmWord)i);
    if (c->parent == CVM_NO_CALL) printf("none");
    else printf("%lu",(CvmWord)c->parent);
    printf(" kind %lu library %d by_steps %d\n",c->kind,
           c->parent != CVM_NO_CALL && c->via == CVM_SYS_LIBRARY_CALL,by_steps);
    print_one("class",&c->class_hash);
    print_one("contract",&c->contract);
    print_one("caller",&c->caller);
    print_one("selector",&c->selector);
    printf("arguments %lu\n",(CvmWord)c->count);
    printf("failed %d\n",c->status == CVM_PANICKED);
    printf("gas %lu %lu\n",c->gas_given,c->gas_used);
    print_list("result",c->result,c->result_count);
    for (k = 0; k < r->event_count; ++k) if (r->events[k].call == i) {
        printf("event %lu\n",(CvmWord)k);
        print_list("keys",r->events[k].keys,r->events[k].key_count);
        print_list("data",r->events[k].data,r->events[k].data_count);
    }
    for (k = 0; k < r->message_count; ++k) if (r->messages[k].call == i) {
        printf("message %lu",(CvmWord)k);
        print_one("",&r->messages[k].to);
        print_list("payload",r->messages[k].payload,r->messages[k].count);
    }
    print_seen(r,i,"read","slots",CVM_ACCESS_READ,CVM_ACCESS_WRITE);
    print_seen(r,i,"read_classes","contracts",CVM_ACCESS_CLASS_HASH,CVM_ACCESS_CLASS_HASH);
    print_seen(r,i,"read_blocks","blocks",CVM_ACCESS_BLOCK_HASH,CVM_ACCESS_BLOCK_HASH);
    CHECK(COUNT(syscalls) == c->own.syscall_count);
    for (k = 0; k < c->own.syscall_count; ++k) {
        u = c->own.syscalls+k;
        /* Starknet counts the rounds of Keccak as calls. */
        if (k == CVM_SYS_KECCAK) {
            if (u->count) printf("syscall %s %lu 0\n",syscalls[k],u->items);
        } else if (u->count) printf("syscall %s %lu %lu\n",syscalls[k],u->count,u->items);
    }
    for (k = 0; k < COUNT(builtins); ++k)
        if (c->own.builtins[builtins[k].kind])
            printf("builtin %s %lu\n",builtins[k].name,c->own.builtins[builtins[k].kind]);
    if (c->own.blakes) printf("builtin blake %lu\n",c->own.blakes);
    if (by_steps) printf("steps %lu %lu\n",c->own.steps,c->own.holes);
}

static int by_place(const void *a, const void *b)
{
    const CvmAccess *x = (const CvmAccess *)a, *y = (const CvmAccess *)b;
    int way;
    way = (y->kind == CVM_ACCESS_WRITE)-(x->kind == CVM_ACCESS_WRITE);
    if (!way) way = order(&x->contract,&y->contract);
    if (!way) way = order(&x->key,&y->key);
    /* The later one first: addresses in the log follow its order. */
    return way ? way : x->call > y->call ? -1 : 1;
}

/* What is another value than before the request. */
static void print_changes(const CvmReceipt *r)
{
    static CvmAccess last[MANY];
    const CvmAccess *a;
    Felt before;
    size_t i, k, n;
    for (i = n = 0; i < r->access_count; ++i) {
        a = r->accesses+i;
        if (!a->apply) continue;
        for (k = 0; k < n; ++k)
            if ((last[k].kind == CVM_ACCESS_WRITE) == (a->kind == CVM_ACCESS_WRITE) &&
                same(&last[k].contract,&a->contract) && same(&last[k].key,&a->key)) break;
        CHECK(k < MANY);
        last[k] = *a;
        n += k == n;
    }
    qsort(last,n,sizeof *last,by_place);
    for (i = 0; i < n; ++i) {
        a = last+i;
        before = a->kind == CVM_ACCESS_WRITE ? at_first(&a->contract,&a->key) :
            small(class_at_first(&a->contract));
        if (same(&before,&a->value)) continue;
        printf(a->kind == CVM_ACCESS_WRITE ? "storage" : "class_of");
        print(&a->contract);
        if (a->kind == CVM_ACCESS_WRITE) print(&a->key);
        print_one("",&a->value);
    }
}

static void one_run(CvmWorker *w, CvmWord flags)
{
    static Felt args[MANY];
    static char text[LETTERS];
    CvmCallbacks host;
    CvmBlockInfo block;
    CvmTxInfo tx;
    CvmRequest q;
    CvmReceipt r;
    CvmCode code;
    char word[16];
    size_t i, n;
    int c, ended;
    memset(&host,0,sizeof host);
    memset(&block,0,sizeof block);
    memset(&tx,0,sizeof tx);
    memset(&q,0,sizeof q);
    memset(&code,0,sizeof code);
    q.contract = read_felt();
    CHECK(scanf("%lu %lu %lu",&q.mode,&q.gas,&q.steps) == 3);
    CHECK(scanf("%15s",word) == 1 && !strcmp(word,"script"));
    q.count = read_list(args+1,MANY-1)+1;
    args[0] = small(q.count-1);
    point_count = asked = 0;
    while ((c = getchar()) == '\n') {}
    ungetc(c,stdin);
    if (c == 'p') {
        CHECK(scanf("%15s",word) == 1 && !strcmp(word,"points"));
        point_count = read_list(points,COUNT(points));
    }
    host.context = &q;
    host.storage = storage;
    host.class_hash = class_hash;
    host.class_code = class_code;
    host.block_hash = block_hash;
    host.deploy_address = cvm_deploy_address;
    host.meta_tx = meta_tx;
    host.secp = secp;
    block.number = 1234;
    block.timestamp = 1700003599;
    tx.version = small(1);
    tx.chain_id = small(1);
    q.class_hash = small(class_at_first(&q.contract));
    (void)class_code(NULL,&q.class_hash,&code);
    q.rules = &starknet_0_14_4;
    q.host = &host;
    q.code = code;
    q.kind = CVM_EXTERNAL;
    felt_parse(&q.selector,q.mode == CVM_VALIDATE ? VALIDATE : PLAY);
    q.caller = small(0x77);
    q.args = args;
    q.block = &block;
    q.tx = &tx;
    q.flags = flags;
    cvm_worker_call(w,&q,&r);
    if (r.status > CVM_ENDED) fprintf(stderr,"%s %s\n",cvm_reason_text(r.failure.reason),
                                      r.failure.field ? r.failure.field : "");
    if (r.status == CVM_UNSUPPORTED && r.failure.reason == CVM_WHY_LIMIT && r.failure.field) {
        printf("run %s\nneeds more than %s\n",name,r.failure.field);
        return;
    }
    CHECK(r.status <= CVM_ENDED);
    ended = r.status == CVM_ENDED;
    printf("run %s\n",name);
    printf("outcome %s\n",ended ? "ended" : r.status == CVM_PANICKED ? "panicked" : "returned");
    for (i = 0; !ended && i < r.calls; ++i) print_call(w,&r,i);
    if (r.status == CVM_RETURNED) print_changes(&r);
    printf("left ");
    if (code.metering == CVM_BY_GAS) printf("%lu ",ended ? r.failure.gas_left : r.gas_left);
    printf("%lu\n",q.steps-(ended ? r.failure.steps : r.by_steps.steps));
    if (r.status != CVM_RETURNED) {
        n = revert_text(text,sizeof text,w,&q,&r,1);
        printf("text %lu\n%.*s\n",(CvmWord)n,(int)n,text);
    }
}

/* The names that a caller needs to raise the right limit. */
static void limits_have_names(const CvmEngine *e, const CvmCode *code)
{
    static const struct { const char *name; size_t at, value; Felt script[5]; size_t count; } low[] = {
#define LOW(x,value,count,a,b,c,d,e) \
        {"limits." #x, offsetof(CvmLimits,x), value, {{{a}},{{b}},{{c}},{{d}},{{e}}}, count}
        LOW(stack,64,2,18,3,0,0,0),
        LOW(cells,64,3,19,0,100,0,0),
        LOW(builtin_cells,64,5,20,0,0,0,100),
        LOW(segments,17,3,19,20,0,0,0),
        LOW(dict_keys,3,2,18,9,0,0,0),
        LOW(dict_accesses,3,2,18,9,0,0,0),
        LOW(steps,100,2,18,9,0,0,0),
        LOW(words,3,2,18,9,0,0,0)
    };
    CvmRequest q;
    CvmReceipt r;
    CvmLimits l;
    CvmWorker *w;
    Felt args[6];
    size_t i;
    memset(&q,0,sizeof q);
    q.rules = &starknet_0_14_4;
    q.code = *code;
    q.mode = CVM_EXECUTE;
    q.kind = CVM_EXTERNAL;
    q.contract = small(A);
    felt_parse(&q.selector,PLAY);
    q.args = args;
    q.gas = 100000000;
    for (i = 0; i < COUNT(low); ++i) {
        strcpy(name,low[i].name);
        args[0] = small(low[i].count);
        memcpy(args+1,low[i].script,sizeof low[i].script);
        q.count = low[i].count+1;
        memset(&l,0,sizeof l);
        memcpy((char *)&l+low[i].at,&low[i].value,sizeof low[i].value);
        if (!strcmp(name,"limits.builtin_cells")) l.cells = 64;     /* they get the larger one */
        CHECK(!cvm_worker_create(e,&l,&w));
        CHECK(cvm_worker_call(w,&q,&r) == CVM_UNSUPPORTED && r.failure.reason == CVM_WHY_LIMIT);
        CHECK(r.failure.field && !strcmp(r.failure.field,name));
        cvm_worker_destroy(w);
        CHECK(!cvm_worker_create(e,NULL,&w));
        CHECK(cvm_worker_call(w,&q,&r) == CVM_RETURNED);
        cvm_worker_destroy(w);
    }
}

/* The first argument is one of the ways to run: fast, checked, traced, fast with
 * holes counted for every call, or fast with the large limits. */
int main(int argc, char **argv)
{
    CvmEngine *e;
    CvmClass *class;
    CvmWorker *w;
    CvmLimits l;
    CvmCode code;
    const char *why;
    int way;
    way = argc > 1 ? atoi(argv[1]) : 0;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,&e));
    class = read_class(stdin,e,&why);
    if (!class) fprintf(stderr,"%s\n",why);
    CHECK(class);
    image = class;
    memset(&l,0,sizeof l);
    if (way == 4) l = cvm_large_limits;
    if (way == 2) l.steps = 1UL << 20;                      /* it keeps a row for each */
    l.flags = way == 1 ? CVM_WORKER_CHECKED : way == 2 ? CVM_WORKER_TRACE : 0;
    CHECK(!cvm_worker_create(e,&l,&w));
    while (scanf(" run %63s",name) == 1) one_run(w,way == 3 ? CVM_COUNT_HOLES : 0);
    CHECK(feof(stdin));
    cvm_worker_destroy(w);
    memset(&code,0,sizeof code);
    code.image = class;
    code.metering = CVM_BY_GAS;
    if (!way) limits_have_names(e,&code);
    cvm_class_destroy(class);
    cvm_engine_destroy(e);
    return 0;
}
