/* Run the requests that reuse.py compiles through the embedding interface, in
 * three ways that differ only in what may be remembered, and print everything
 * the outside learns. No expected result comes into this program. */
#include "engine.h"
#include "starknet_0_14_4.h"
#include <stdio.h>
#include <string.h>
#define CHECK(p) do { if (!(p)) { fprintf(stderr,"reuse.c:%d: %s\n",__LINE__,#p); return 2; } } while (0)
#define CLASSES 2
#define REQUESTS 64

/* A new worker for each request on the plain loop, with room for one result.
 * One worker for all requests of all paths, with room for one result.
 * The same with curve tables and the default room. */
enum { FRESH, SMALL, LARGE, WAYS };

typedef struct {
    Felt words[4096];
    CvmHint hints[256];
    CvmEntry entries[128];
    size_t n, hint_count, count;
} Source;

static Felt num(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

static int class_code(void *context, const Felt *hash, CvmCode *code)
{
    CvmClass **image = context;
    CvmWord i = hash->limb[0]-100;
    if (i >= CLASSES) return CVM_HOST_NONE;
    printf("ask %lu\n",i);
    code->image = image[i];
    code->metering = CVM_BY_GAS;
    return CVM_HOST_OK;
}

static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    (void)context; (void)contract; (void)key;
    *value = num(0);
    return CVM_HOST_OK;
}

static void print_felt(const Felt *x)
{
    printf(" %016lx%016lx%016lx%016lx",x->limb[3],x->limb[2],x->limb[1],x->limb[0]);
}

static void print_counts(const CvmResources *r)
{
    size_t i;
    printf(" %lu %lu %lu",r->steps,r->builtin_count ? r->builtins[CVM_PEDERSEN] : 0,
           r->builtin_count ? r->builtins[CVM_EC_OP] : 0);
    for (i = 0; i < r->syscall_count; ++i)
        if (r->syscalls[i].count) printf(" s%lu:%lu",(CvmWord)i,r->syscalls[i].count);
}

static int read_source(Source *s)
{
    char hex[80];
    CvmWord cell;
    size_t i;
    memset(s,0,sizeof *s);
    CHECK(scanf("%lu %lu %lu",&s->n,&s->hint_count,&s->count) == 3);
    CHECK(s->n && s->n <= 4096 && s->hint_count <= 256 && s->count <= 128);
    for (i = 0; i < s->n; ++i) CHECK(scanf("%79s",hex) == 1 && felt_parse(s->words+i,hex));
    for (i = 0; i < s->hint_count; ++i) {
        CHECK(scanf("%lu %lu",&s->hints[i].pc,&cell) == 2);
        s->hints[i].kind = CVM_SYSCALL;             /* the packet at [fp-5]+cell */
        s->hints[i].args[0].kind = CVM_ADD_IMM;
        s->hints[i].args[0].a.fp = 1;
        s->hints[i].args[0].a.offset = -5;
        s->hints[i].args[0].imm = num(cell);
    }
    for (i = 0; i < s->count; ++i) {
        CHECK(scanf("%lu",&s->entries[i].pc) == 1);
        s->entries[i].kind = CVM_EXTERNAL;
        s->entries[i].selector = num(i+1);
        s->entries[i].count = 3;
        s->entries[i].builtins[0] = CVM_PEDERSEN;
        s->entries[i].builtins[1] = CVM_RANGE128;
        s->entries[i].builtins[2] = CVM_EC_OP;
    }
    return 0;
}

static void print_receipt(const CvmWorker *worker, const CvmReceipt *r)
{
    const CvmCall *c;
    size_t i, j;
    for (i = 0; i < r->calls; ++i) {
        c = cvm_call_at(worker,i);
        printf("call %ld %lu %d %d",(long)c->parent,c->class_hash.limb[0],(int)c->status,c->undone);
        print_counts(&c->own);
        printf(" gas:%lu words:",c->gas_used);
        for (j = 0; j < c->result_count; ++j) print_felt(c->result+j);
        puts("");
    }
    for (i = 0; i < r->access_count; ++i) {
        printf("access %lu %lu %d %d",r->accesses[i].kind,(CvmWord)r->accesses[i].call,
               r->accesses[i].undone,r->accesses[i].apply);
        print_felt(&r->accesses[i].value);
        puts("");
    }
    printf("receipt %d %d %d %ld %lu gas:%lu:%lu",(int)r->status,(int)r->failure.reason,
           (int)r->failure.error,(long)r->failure.call,r->failure.pc,r->gas_left,r->failure.gas_left);
    print_counts(&r->total);
    puts("");
}

int main(void)
{
    static Source source[CLASSES];
    static CvmWord requests[REQUESTS][3];
    CvmLimits limits[WAYS];
    CvmEngine *engine[2];
    CvmWorker *worker[WAYS];
    CvmClass *image[2][CLASSES];
    CvmCallbacks host;
    CvmRequest call;
    CvmReceipt r;
    Felt arg;
    size_t count, i, k, way;

    memset(limits,0,sizeof limits);
    limits[FRESH].cache_pairs = limits[SMALL].cache_pairs = 1;
    limits[FRESH].flags = CVM_WORKER_CHECKED;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,engine));
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,engine+1));
    worker[FRESH] = NULL;
    for (way = SMALL; way < WAYS; ++way)
        CHECK(!cvm_worker_create(engine[way == LARGE],limits+way,worker+way));
    memset(&host,0,sizeof host);
    host.storage = storage;
    host.class_code = class_code;
    while (scanf("%lu",&count) == 1) {
        CHECK(count && count <= REQUESTS);
        for (i = 0; i < count; ++i)
            CHECK(scanf("%lu %lu %lu",requests[i],requests[i]+1,requests[i]+2) == 3 &&
                  requests[i][0] < CLASSES);
        for (k = 0; k < CLASSES; ++k) {
            if (read_source(source+k)) return 2;
            for (i = 0; i < 2; ++i)
                CHECK(!cvm_class_compile(engine[i],source[k].words,source[k].n,source[k].hints,
                                         source[k].hint_count,source[k].entries,source[k].count,
                                         image[i]+k,NULL));
        }
        for (way = 0; way < WAYS; ++way) {
            printf("way %lu\n",(CvmWord)way);
            host.context = image[way == LARGE];
            for (i = 0; i < count; ++i) {
                if (way == FRESH) CHECK(!cvm_worker_create(engine[0],limits,worker));
                memset(&call,0,sizeof call);
                arg = num(requests[i][2]);
                call.rules = &starknet_0_14_4;
                call.host = &host;
                call.code.image = image[way == LARGE][requests[i][0]];
                call.code.metering = CVM_BY_GAS;
                call.mode = CVM_EXECUTE;
                call.kind = CVM_EXTERNAL;
                call.selector = num(requests[i][1]);
                call.contract = num(1);
                call.args = &arg;
                call.count = 1;
                call.gas = 100000000;
                cvm_worker_call(worker[way],&call,&r);
                print_receipt(worker[way],&r);
                if (way == FRESH) cvm_worker_destroy(worker[way]);
            }
        }
        puts("done");
        fflush(stdout);
        for (k = 0; k < CLASSES; ++k)
            for (i = 0; i < 2; ++i) cvm_class_destroy(image[i][k]);
    }
    for (way = SMALL; way < WAYS; ++way) cvm_worker_destroy(worker[way]);
    for (i = 0; i < 2; ++i) cvm_engine_destroy(engine[i]);
    return 0;
}
