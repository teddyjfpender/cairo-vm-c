/* Calls that write behind the arrays that they are given, compared with Starknet's own
 * implementation. writes.py feeds this program the classes that starknet/writes.py makes
 * and the calls in starknet/writes.txt. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "read_class.h"
#include "revert_text.h"
#include "starknet_0_14_4.h"

#define CLASSES 5
#define CHECK(x) do if (!(x)) { \
    fprintf(stderr,"%s:%d: %s, %s\n",__FILE__,__LINE__,#x,name); exit(1); \
} while (0)

static char name[80];
static CvmClass *classes[CLASSES];      /* of the contracts 0x100, 0x200 and so on */

static Felt small(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

static Felt read_felt(void)
{
    char text[80];
    Felt x;
    CHECK(scanf("%79s",text) == 1 && felt_parse(&x,text));
    return x;
}

static CvmWord read_word(void)
{
    CvmWord n;
    CHECK(scanf("%lu",&n) == 1);
    return n;
}

static void print(const Felt *x)
{
    int i;
    for (i = 3; i && !x->limb[i]; --i) {}
    printf(" 0x%lx",x->limb[i]);
    while (i--) printf("%016lx",x->limb[i]);
}

/* What tests/legacy/compile.py found out about a Cairo 0 class, as numbers. */
static CvmClass *read_old(const CvmEngine *e)
{
    CvmLegacyHint *hints;
    CvmLegacyMessage *told;
    CvmEntry *entries;
    CvmClass *c;
    CvmExpr *x;
    Felt *code;
    size_t i, k, words, n, m, t;
    words = read_word();
    code = calloc(words,sizeof *code);
    CHECK(code);
    for (i = 0; i < words; ++i) code[i] = read_felt();
    n = read_word();
    hints = calloc(n+1,sizeof *hints);
    CHECK(hints);
    for (i = 0; i < n; ++i) {
        hints[i].pc = read_word();
        hints[i].kind = (CvmLegacyKind)read_word();
        k = read_word();
        for (x = hints[i].refs; k--; ++x)
            CHECK(scanf("%d %d %d %d",(int *)&x->kind,&x->a.fp,&x->a.offset,&x->b.offset) == 4);
    }
    m = read_word();
    entries = calloc(m,sizeof *entries);
    CHECK(entries);
    for (i = 0; i < m; ++i) {
        entries[i].kind = read_word();
        entries[i].pc = read_word();
        entries[i].selector = read_felt();
        entries[i].count = read_word();
        for (k = 0; k < entries[i].count; ++k) entries[i].builtins[k] = (CvmBuiltin)read_word();
    }
    t = read_word();
    told = calloc(t+1,sizeof *told);
    CHECK(told);
    for (i = 0; i < t; ++i) {
        told[i].start = read_word();
        told[i].end = read_word();
    }
    CHECK(!cvm_legacy_compile(e,code,words,hints,n,entries,m,told,t,&c,NULL));
    free(told);
    free(entries);
    free(hints);
    free(code);
    return c;
}

/* ---- The host -------------------------------------------------------------- */

static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    (void)context;
    (void)contract;
    (void)key;
    *value = small(0);
    return CVM_HOST_OK;
}

static int class_hash(void *context, const Felt *contract, Felt *hash)
{
    (void)context;
    *hash = *contract;
    if (contract->limb[0]%0x100 || contract->limb[0] > 0x100*CLASSES) *hash = small(0);
    return CVM_HOST_OK;
}

static int class_code(void *context, const Felt *hash, CvmCode *code)
{
    CvmWord i;
    (void)context;
    i = hash->limb[0]/0x100;
    if (!i || i > CLASSES) return CVM_HOST_NONE;
    code->image = classes[i-1];
    code->metering = i == 1 ? CVM_BY_GAS : CVM_BY_STEPS;
    return CVM_HOST_OK;
}

static int block_hash(void *context, CvmWord number, Felt *hash)
{
    (void)context;
    (void)number;
    *hash = small(0);
    return CVM_HOST_OK;
}

/* No call names a point of a curve, except the one at infinity. */
static int secp(void *context, const CvmSecp *q, CvmSecpPoint *out)
{
    (void)context;
    (void)out;
    return q->op == CVM_SECP_NEW || q->op == CVM_SECP_FROM_X ? CVM_HOST_NONE : CVM_HOST_CANNOT;
}

/* ---- One call -------------------------------------------------------------- */

static void print_call(const CvmCall *c)
{
    static const struct { const char *name; CvmBuiltin kind; } builtins[] = {
        {"range_check", CVM_RANGE128}, {"range_check96", CVM_RANGE96}};
    size_t i;
    printf("call");
    print(&c->contract);
    printf(" %s gas %lu",c->status == CVM_PANICKED ? "panicked" : "returned",c->gas_used);
    if (c->metering == CVM_BY_STEPS) {
        printf(" steps %lu holes %lu",c->own.steps,c->own.holes);
        for (i = 0; i < sizeof builtins/sizeof *builtins; ++i)
            if (c->own.builtins[builtins[i].kind])
                printf(" %s %lu",builtins[i].name,c->own.builtins[builtins[i].kind]);
    }
    printf("\nresult %lu",(CvmWord)c->result_count);
    for (i = 0; i < c->result_count; ++i) print(c->result+i);
    printf("\n");
}

static void one_case(CvmWorker *w, CvmWord flags)
{
    static char text[40000];
    const char *why;
    static const Felt signature[3] = {{{71,0,0,0}}, {{72,0,0,0}}, {{73,0,0,0}}};
    CvmCallbacks host;
    CvmBlockInfo block;
    CvmTxInfo tx;
    CvmRequest q;
    CvmReceipt r;
    static Felt args[400];
    size_t i, n;
    memset(&host,0,sizeof host);
    memset(&block,0,sizeof block);
    memset(&tx,0,sizeof tx);
    memset(&q,0,sizeof q);
    q.contract = q.class_hash = read_felt();
    q.selector = read_felt();
    q.steps = read_word();
    q.count = read_word();
    CHECK(q.count <= sizeof args/sizeof *args);
    for (i = 0; i < q.count; ++i) args[i] = read_felt();
    host.storage = storage;
    host.class_hash = class_hash;
    host.class_code = class_code;
    host.block_hash = block_hash;
    host.deploy_address = cvm_deploy_address;
    host.secp = secp;
    block.number = 1234;
    tx.version = small(1);
    tx.chain_id = small(1);
    tx.account = small(0x100);
    tx.signature = signature;
    tx.signature_count = 3;
    q.rules = &starknet_0_14_4;
    q.host = &host;
    CHECK(class_code(NULL,&q.class_hash,&q.code) == CVM_HOST_OK);
    q.mode = CVM_EXECUTE;
    q.kind = CVM_EXTERNAL;
    q.caller = small(0x77);
    q.gas = 1000000000;
    q.args = args;
    q.block = &block;
    q.tx = &tx;
    q.flags = flags;
    cvm_worker_call(w,&q,&r);
    printf("case %s\n",name);
    if (r.status > CVM_ENDED) {
        printf("refused %d %s\n",r.failure.reason,r.failure.field ? r.failure.field : "nothing");
        return;
    }
    if (r.status != CVM_ENDED)
        for (i = 0; i < r.calls; ++i) print_call(cvm_call_at(w,i));
    printf("left %lu %lu\n",q.code.metering == CVM_BY_STEPS ? 0 :
           r.status == CVM_ENDED ? r.failure.gas_left : r.gas_left,
           q.steps-(r.status == CVM_ENDED ? r.failure.steps : r.by_steps.steps));
    if (r.status != CVM_ENDED) return;
    n = revert_text(text,sizeof text,w,&q,&r,1);
    while (n && text[n-1] == '\n') text[--n] = 0;
    printf("why %d %s ",r.failure.reason,cvm_error(r.failure.error));
    /* Some cases are about the whole text. */
    for (why = strncmp(name,"told_",5) || !n ? n ? strrchr(text,'\n')+1 : "" : text; *why; ++why)
        if (*why == '\n') printf(" | ");
        else putchar(*why);
    printf("\n");
}

/* The first argument is one of the ways to run: fast, checked, traced, fast with
 * holes counted for every call, or fast with room for 65,536 cells in each array. */
int main(int argc, char **argv)
{
    CvmEngine *e;
    CvmWorker *w;
    CvmLimits l;
    const char *why;
    int way, i;
    way = argc > 1 ? atoi(argv[1]) : 0;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,&e));
    classes[0] = classes[1] = read_class(stdin,e,&why);
    if (!classes[0]) fprintf(stderr,"%s\n",why);
    CHECK(classes[0]);
    for (i = 2; i < CLASSES; ++i) classes[i] = read_old(e);
    memset(&l,0,sizeof l);
    l.steps = 1UL << 20;
    l.flags = way == 1 ? CVM_WORKER_CHECKED : way == 2 ? CVM_WORKER_TRACE : 0;
    l.bytes = 1UL << 36;        /* address space for calls 50 deep */
    if (way == 4) l.cells = 65536;
    CHECK(!cvm_worker_create(e,&l,&w));
    /* One worker for all: nothing of a call may show in the next one. */
    while (scanf(" case %79s",name) == 1) one_case(w,way == 3 ? CVM_COUNT_HOLES : 0);
    CHECK(feof(stdin));
    cvm_worker_destroy(w);
    for (i = 1; i < CLASSES; ++i) cvm_class_destroy(classes[i]);
    cvm_engine_destroy(e);
    return 0;
}
