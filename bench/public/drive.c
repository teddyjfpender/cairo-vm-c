/* The C side of `make bench`. Runs the calls that bench/public/cases.py
 * writes, through the public interface in include/engine.h only, with the
 * prices of Starknet 0.14.4 and the default limits, except for the cache.
 *
 *     drive CLASS CASES
 *
 * Then one command per line on standard input:
 *     check NAME          the complete result of one call, ends with "end"
 *     time NAME CALLS     nanoseconds in the run, nanoseconds in the calls
 *     holes NAME CALLS    the same with CVM_COUNT_HOLES, only here
 *
 * bench/public/rust answers the first two with the same text. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "engine.h"
#include "starknet_0_14_4.h"

#define MAX_CASES 16

typedef struct { Felt key, value; } Slot;

typedef struct {
    char name[32];
    Slot *slots;
    size_t slot_count;
    CvmCallbacks host;
    CvmRequest request;
} Case;

static void die(const char *what, const char *detail)
{
    fprintf(stderr,"drive: %s %s\n",what,detail);
    exit(1);
}

static void word(FILE *f, char *out)
{
    if (fscanf(f,"%79s",out) != 1) die("the input file ends too early","");
}

static void expect(FILE *f, const char *name)
{
    char got[80];
    word(f,got);
    if (strcmp(got,name)) die("expected another field than",got);
}

static long integer(FILE *f)
{
    char s[80], *end;
    long n;
    word(f,s);
    n = strtol(s,&end,10);
    if (*end) die("not a number:",s);
    return n;
}

static size_t count(FILE *f, const char *name)
{
    long n;
    expect(f,name);
    n = integer(f);
    if (n < 0 || n > 1000000) die("bad count for",name);
    return (size_t)n;
}

static Felt felt(FILE *f)
{
    char s[80];
    Felt x;
    word(f,s);
    if (!felt_parse(&x,s)) die("not a field element:",s);
    return x;
}

static void *array(size_t n, size_t size)
{
    void *p;
    p = calloc(n ? n : 1,size);
    if (!p) die("out of memory","");
    return p;
}

static Felt *felts(FILE *f, size_t n)
{
    Felt *out;
    size_t i;
    out = array(n,sizeof *out);
    for (i = 0; i < n; ++i) out[i] = felt(f);
    return out;
}

static void reference(FILE *f, CvmRef *r)
{
    r->fp = (int)integer(f);
    r->offset = (int)integer(f);
}

static CvmClass *load_class(const CvmEngine *engine, const char *path)
{
    FILE *f;
    Felt *code;
    CvmHint *hints;
    CvmEntry *entries;
    CvmClass *image;
    CvmClassError wrong;
    size_t words, nh, ne, i, j;
    f = fopen(path,"r");
    if (!f) die("cannot open",path);
    words = count(f,"words");
    code = felts(f,words);
    nh = count(f,"hints");
    hints = array(nh,sizeof *hints);
    for (i = 0; i < nh; ++i) {
        hints[i].pc = (size_t)integer(f);
        hints[i].kind = (CvmHintKind)integer(f);
        for (j = 0; j < 6; ++j) {
            hints[i].args[j].kind = (CvmExprKind)integer(f);
            reference(f,&hints[i].args[j].a);
            reference(f,&hints[i].args[j].b);
            hints[i].args[j].imm = felt(f);
        }
        for (j = 0; j < 6; ++j) reference(f,&hints[i].out[j]);
    }
    ne = count(f,"entries");
    entries = array(ne,sizeof *entries);
    for (i = 0; i < ne; ++i) {
        entries[i].selector = felt(f);
        entries[i].kind = CVM_EXTERNAL;
        entries[i].pc = (CvmWord)integer(f);
        entries[i].count = count(f,"builtins");
        if (entries[i].count > CVM_ENTRY_BUILTINS) die("too many builtins","");
        for (j = 0; j < entries[i].count; ++j)
            entries[i].builtins[j] = (CvmBuiltin)integer(f);
    }
    fclose(f);
    if (cvm_class_compile(engine,code,words,hints,nh,entries,ne,&image,&wrong))
        die("cannot load the class:",wrong.reason);
    free(code);
    free(hints);
    free(entries);
    return image;
}

/* The state of the caller. A slot that the case does not name is a mistake. */
static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    const Case *c;
    size_t i;
    c = context;
    if (memcmp(contract,&c->request.contract,sizeof *contract)) return CVM_HOST_FAIL;
    for (i = 0; i < c->slot_count; ++i)
        if (!memcmp(key,&c->slots[i].key,sizeof *key)) {
            *value = c->slots[i].value;
            return CVM_HOST_OK;
        }
    return CVM_HOST_FAIL;
}

/* Any block and transaction will do: the contract looks only at its caller.
 * The other program leaves them out, so this is work that only C does. */
static void set_info(CvmRequest *r)
{
    static CvmBlockInfo block;
    static CvmTxInfo tx;
    static CvmBound bounds[3];
    static Felt signature[2];
    size_t i;
    block.number = 1000000;
    block.timestamp = 1700000000;
    for (i = 0; i < 3; ++i) bounds[i].resource.limb[0] = i+1;
    tx.version.limb[0] = 3;
    tx.chain_id.limb[0] = 1;
    tx.signature = signature;
    tx.signature_count = 2;
    tx.bounds = bounds;
    tx.bound_count = 3;
    r->block = &block;
    r->tx = &tx;
}

static size_t load_cases(const CvmClass *image, const char *path, Case *cases)
{
    FILE *f;
    Case *c;
    CvmRequest *r;
    Felt seed;
    size_t n, i, j;
    f = fopen(path,"r");
    if (!f) die("cannot open",path);
    n = count(f,"cases");
    if (n > MAX_CASES) die("too many cases in",path);
    for (i = 0; i < n; ++i) {
        c = cases+i;
        memset(c,0,sizeof *c);
        r = &c->request;
        if (fscanf(f,"%31s",c->name) != 1) die("a case has no name","");
        r->rules = &starknet_0_14_4;
        r->host = &c->host;
        r->code.image = image;
        r->code.metering = CVM_BY_GAS;
        r->mode = CVM_EXECUTE;
        set_info(r);
        r->kind = CVM_EXTERNAL;
        r->selector = felt(f);
        r->gas = (CvmWord)integer(f);
        r->caller = felt(f);
        r->contract = felt(f);
        r->count = count(f,"args");
        r->args = felts(f,r->count);
        c->host.context = c;
        c->host.storage = storage;
        c->slot_count = count(f,"slots");
        c->slots = array(c->slot_count,sizeof *c->slots);
        for (j = 0; j < c->slot_count; ++j) {
            c->slots[j].key = felt(f);
            c->slots[j].value = felt(f);
        }
        expect(f,"seed");
        seed = felt(f);
        for (j = 0; j < sizeof r->seed; ++j)
            r->seed[j] = (unsigned char)(seed.limb[j/8] >> j%8*8);
        /* The points that follow from the seed, for the other program. */
        for (j = 2*count(f,"points"); j; --j) (void)felt(f);
    }
    fclose(f);
    return n;
}

static void call(CvmWorker *worker, const Case *c, CvmReceipt *out)
{
    if (cvm_worker_call(worker,&c->request,out) != CVM_RETURNED && out->status != CVM_PANICKED)
        die(c->name,cvm_reason_text(out->failure.reason));
}

static void print_felts(const char *name, const Felt *x, size_t n)
{
    char s[FELT_HEX_SIZE];
    printf("%s",name);
    for (; n--; ++x) {
        felt_hex(s,x);
        printf(" %s",s);
    }
    printf("\n");
}

static void print_receipt(const CvmReceipt *r)
{
    Felt write[2];
    CvmWord syscalls;
    size_t i;
    syscalls = 0;
    for (i = 0; i < r->total.syscall_count; ++i) syscalls += r->total.syscalls[i].count;
    printf("steps %lu\nsyscalls %lu\ngas %lu\npanicked %d\n",r->total.steps,syscalls,
           r->gas_left,r->status == CVM_PANICKED);
    print_felts("result",r->result,r->result_count);
    for (i = 0; i < r->access_count; ++i) {
        if (r->accesses[i].kind != CVM_ACCESS_WRITE) continue;
        write[0] = r->accesses[i].key;
        write[1] = r->accesses[i].value;
        print_felts("write",write,2);
    }
    for (i = 0; i < r->event_count; ++i) {
        print_felts("keys",r->events[i].keys,r->events[i].key_count);
        print_felts("data",r->events[i].data,r->events[i].data_count);
    }
    printf("end\n");
}

static unsigned long now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) die("no monotonic clock","");
    return (unsigned long)t.tv_sec*1000000000UL + (unsigned long)t.tv_nsec;
}

static void measure(CvmWorker *worker, const Case *c, unsigned long calls)
{
    CvmReceipt out;
    unsigned long i, begin;
    CvmWord steps;
    call(worker,c,&out);
    steps = out.total.steps;
    begin = now();
    for (i = 0; i < calls; ++i) {
        call(worker,c,&out);
        if (out.total.steps != steps) die("the step count changed in",c->name);
    }
    begin = now()-begin;
    /* One clock for both: cvm_worker_call prepares, runs and checks. */
    printf("%lu %lu\n",begin,begin);
}

int main(int argc, char **argv)
{
    static Case cases[MAX_CASES];
    CvmEngine *engine;
    CvmClass *image;
    CvmWorker *worker;
    CvmLimits limits;
    CvmReceipt out;
    char command[16], name[32];
    unsigned long calls;
    size_t n, i;
    if (argc != 3) die("usage: drive CLASS CASES","");
    if (cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine))
        die("cannot create the engine","");
    /* A worker remembers Pedersen results from call to call. Every call here is
     * the same, so C would look up what Rust computes. Keep only one. */
    memset(&limits,0,sizeof limits);
    limits.cache_pairs = 1;
    if (cvm_worker_create(engine,&limits,&worker)) die("cannot create the worker","");
    image = load_class(engine,argv[1]);
    n = load_cases(image,argv[2],cases);
    while (scanf("%15s %31s",command,name) == 2) {
        for (i = 0; i < n && strcmp(name,cases[i].name); ++i)
            ;
        if (i == n) die("no such case:",name);
        if (!strcmp(command,"check")) {
            call(worker,cases+i,&out);
            print_receipt(&out);
        } else if ((!strcmp(command,"time") || !strcmp(command,"holes")) &&
                   scanf("%lu",&calls) == 1 && calls) {
            cases[i].request.flags = command[0] == 'h' ? CVM_COUNT_HOLES : 0;
            measure(worker,cases+i,calls);
        } else die("unknown command:",command);
        fflush(stdout);
    }
    return 0;
}
