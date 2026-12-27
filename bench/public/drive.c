/* The C side of `make bench`. Runs the calls that bench/public/cases.py
 * writes, through the public interface in include/engine.h only, with the
 * prices of Starknet 0.14.4.
 *
 *     drive CLASS CASES
 *
 * Then one command per line on standard input. These three use a worker that
 * keeps only one Pedersen result:
 *     check NAME          the complete result of one call, ends with "end"
 *     time NAME CALLS     nanoseconds in the run, nanoseconds in the calls
 *     holes NAME CALLS    the same with CVM_COUNT_HOLES, only here
 * bench/public/rust answers the first two with the same text.
 *
 * The rest is for the judge. Workers are new and have the default limits. Several
 * cases may share a name, "*" is all of them and "-" is none:
 *     each NAME N         one worker runs these cases, N times over: calls, steps,
 *                         gas, a digest of all receipts, nanoseconds
 *     show NAME 1         one line for each result: status, reason, error, steps,
 *                         the words
 *     traced NAME N       like each, with a worker that records the registers before
 *                         each step. The digest also has the rows of the first round,
 *                         so the cost of one more round is that of the library alone
 *     fresh NAME N        N times: a new worker runs the first of these cases. Prints
 *                         the digest
 *     load - N            compile the class N times
 *     create - N          N lines: nanoseconds to make an engine, and nanoseconds
 *                         of a computation that no change of the library touches
 *     memory NAME 1       KiB of memory written to for an engine, for the class and
 *                         for a worker that ran these cases (Linux)
 * The last two begin before this program has made anything else with the library, so
 * send them alone: what is made only once in a process then counts too. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "engine.h"
#include "starknet_0_14_4.h"

typedef struct { Felt key, value; } Slot;

typedef struct {
    char name[32];
    Slot *slots;
    size_t slot_count;
    CvmCallbacks host;
    CvmRequest request;
} Case;

typedef struct {
    Felt *code;
    CvmHint *hints;
    CvmEntry *entries;
    size_t words, hint_count, count;
} Source;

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

static void read_class(Source *s, const char *path)
{
    FILE *f;
    CvmHint *hints;
    CvmEntry *entries;
    size_t nh, ne, i, j;
    f = fopen(path,"r");
    if (!f) die("cannot open",path);
    s->words = count(f,"words");
    s->code = felts(f,s->words);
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
    s->hints = hints;
    s->hint_count = nh;
    s->entries = entries;
    s->count = ne;
}

static CvmClass *compile(const CvmEngine *engine, const Source *s)
{
    CvmClass *image;
    CvmClassError wrong;
    if (cvm_class_compile(engine,s->code,s->words,s->hints,s->hint_count,
                          s->entries,s->count,&image,&wrong))
        die("cannot load the class:",wrong.reason);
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

/* There is one contract. It may call itself. */
static int class_hash(void *context, const Felt *contract, Felt *hash)
{
    const Case *c;
    c = context;
    memset(hash,0,sizeof *hash);
    if (!memcmp(contract,&c->request.contract,sizeof *contract)) *hash = c->request.class_hash;
    return CVM_HOST_OK;
}

static int class_code(void *context, const Felt *hash, CvmCode *code)
{
    const Case *c;
    c = context;
    if (memcmp(hash,&c->request.class_hash,sizeof *hash)) return CVM_HOST_NONE;
    *code = c->request.code;
    return CVM_HOST_OK;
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

static Case *load_cases(const char *path, size_t *total)
{
    FILE *f;
    Case *c, *cases;
    CvmRequest *r;
    Felt seed;
    size_t n, i, j;
    f = fopen(path,"r");
    if (!f) die("cannot open",path);
    n = count(f,"cases");
    cases = array(n,sizeof *cases);
    for (i = 0; i < n; ++i) {
        c = cases+i;
        r = &c->request;
        if (fscanf(f,"%31s",c->name) != 1) die("a case has no name","");
        r->rules = &starknet_0_14_4;
        r->host = &c->host;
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
        c->host.class_hash = class_hash;
        c->host.class_code = class_code;
        r->class_hash.limb[0] = 0xc1a55;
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
    *total = n;
    return cases;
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

static CvmEngine *new_engine(void)
{
    CvmEngine *engine;
    if (cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine))
        die("cannot create the engine","");
    return engine;
}

static CvmWorker *new_worker(const CvmEngine *engine, const CvmLimits *limits)
{
    CvmWorker *worker;
    if (cvm_worker_create(engine,limits,&worker)) die("cannot create the worker","");
    return worker;
}

/* The result of one case, whatever it is. */
static void show(const CvmReceipt *r)
{
    printf("%d %d %d %lu",(int)r->status,(int)r->failure.reason,(int)r->failure.error,
           r->total.steps);
    print_felts("",r->result,r->result_count);
}

/* ---- A digest of everything that a call says ----------------------------
 * Who counts instructions has to know that the counted run gave the right answer. A
 * program can notice that it is counted. So the digest is made in that same run. */

static CvmWord digest;

static void mix(CvmWord x)
{
    digest = (digest ^ x)*0x9e3779b97f4a7c15UL;
    digest ^= digest >> 29;
}

static void mix_felts(const Felt *x, size_t n)
{
    size_t i;
    mix(n);
    for (i = 0; i < n; ++i) {
        mix(x[i].limb[0]);
        mix(x[i].limb[1]);
        mix(x[i].limb[2]);
        mix(x[i].limb[3]);
    }
}

static void mix_text(const char *s)
{
    if (s) for (; *s; ++s) mix((CvmWord)(unsigned char)*s);
    mix(s != NULL);
}

static void mix_counts(const CvmResources *r)
{
    size_t i;
    mix(r->steps);
    mix(r->holes);
    mix(r->blakes);
    mix(r->builtin_count);
    for (i = 0; i < r->builtin_count; ++i) mix(r->builtins[i]);
    mix(r->syscall_count);
    for (i = 0; i < r->syscall_count; ++i) {
        if (!r->syscalls[i].count && !r->syscalls[i].items) continue;
        mix(i);
        mix(r->syscalls[i].count);
        mix(r->syscalls[i].items);
    }
}

static void mix_call(const CvmCall *c)
{
    size_t i;
    mix(c->parent);
    mix(c->depth);
    mix(c->kind);
    mix(c->via);
    mix_felts(&c->caller,1);
    mix_felts(&c->contract,1);
    mix_felts(&c->class_hash,1);
    mix_felts(&c->selector,1);
    mix_felts(c->args,c->count);
    mix(c->metering);
    mix(c->gas_given);
    mix(c->gas_used);
    mix((CvmWord)c->status);
    mix(c->undone != 0);
    mix(c->pc);
    for (i = 0; i < c->frame_count; ++i) mix(c->frames[i]);
    mix(c->frame_count);
    mix_felts(c->result,c->result_count);
    mix_counts(&c->own);
}

static void mix_failure(const CvmFailure *f)
{
    mix((CvmWord)f->reason);
    mix((CvmWord)f->error);
    mix_text(f->field);
    mix(f->call);
    mix(f->depth);
    mix(f->pc);
    mix_felts(&f->class_hash,1);
    mix_felts(&f->contract,1);
    mix_felts(&f->syscall,1);
    mix(f->gas_left);
    mix(f->steps);
    mix(f->refused.kind);
    mix(f->refused.via);
    mix_felts(&f->refused.contract,1);
    mix_felts(&f->refused.class_hash,1);
    mix_felts(&f->refused.selector,1);
    mix(f->cell);
    mix_felts(&f->value,1);
}

static void mix_receipt(const CvmWorker *worker, const CvmReceipt *r)
{
    size_t i;
    mix((CvmWord)r->status);
    mix(r->calls);
    for (i = 0; i < r->calls; ++i) mix_call(cvm_call_at(worker,i));
    /* What is set follows from the status, see engine.h. */
    if (r->status != CVM_RETURNED && r->status != CVM_PANICKED) {
        mix_failure(&r->failure);
        return;
    }
    mix(r->gas_used);
    mix(r->gas_left);
    mix_felts(r->result,r->result_count);
    mix_counts(&r->total);
    mix_counts(&r->by_steps);
    mix(r->access_count);
    for (i = 0; i < r->access_count; ++i) {
        mix(r->accesses[i].kind);
        mix(r->accesses[i].call);
        mix_felts(&r->accesses[i].contract,1);
        mix_felts(&r->accesses[i].key,1);
        mix_felts(&r->accesses[i].value,1);
        mix((CvmWord)(r->accesses[i].undone != 0)*2+(r->accesses[i].apply != 0));
    }
    mix(r->event_count);
    for (i = 0; i < r->event_count; ++i) {
        mix(r->events[i].call);
        mix_felts(&r->events[i].contract,1);
        mix_felts(r->events[i].keys,r->events[i].key_count);
        mix_felts(r->events[i].data,r->events[i].data_count);
    }
    mix(r->message_count);
    for (i = 0; i < r->message_count; ++i) {
        mix(r->messages[i].call);
        mix_felts(&r->messages[i].contract,1);
        mix_felts(&r->messages[i].to,1);
        mix_felts(r->messages[i].payload,r->messages[i].count);
    }
}

/* The rows of the first round. Later ones cost nothing here. */
static int first_round;

static int watch(void *context, const CvmWitness *seen)
{
    size_t i;
    (void)context;
    if (!first_round) return CVM_HOST_OK;
    mix(seen->rows);
    for (i = 0; i < seen->rows; ++i) {
        mix((CvmWord)seen->trace[i].pc.seg);
        mix(seen->trace[i].pc.off);
        mix(seen->trace[i].ap);
        mix(seen->trace[i].fp);
    }
    return CVM_HOST_OK;
}

static void each(CvmWorker *worker, const Case *cases, size_t n, const char *name,
                 unsigned long rounds, int verbose)
{
    CvmReceipt out;
    CvmWord steps, gas;
    unsigned long begin, calls;
    size_t i;
    calls = 0;
    steps = gas = 0;
    digest = 0;
    begin = now();
    for (first_round = 1; rounds--; first_round = 0)
        for (i = 0; i < n; ++i) {
            if (strcmp(name,"*") && strcmp(name,cases[i].name)) continue;
            cvm_worker_call(worker,&cases[i].request,&out);
            ++calls;
            steps += out.total.steps;
            gas += out.gas_used;
            if (verbose) show(&out);
            else mix_receipt(worker,&out);
        }
    begin = now()-begin;
    if (!verbose) printf("%lu %lu %lu %lu %lu\n",calls,steps,gas,digest,begin);
}

static unsigned long yardstick(void)
{
    static volatile unsigned long keep;
    unsigned long begin, x;
    long i;
    begin = now();
    x = keep+1;
    for (i = 0; i < 5000000; ++i) x = x*6364136223846793005UL+(x >> 32);
    keep = x;
    return now()-begin;
}

static void create(unsigned long n)
{
    CvmEngine *engine;
    unsigned long begin, time;
    while (n--) {
        begin = now();
        engine = new_engine();
        time = now()-begin;
        printf("%lu %lu\n",time,yardstick());
        cvm_engine_destroy(engine);
    }
}

/* The memory of this process that belongs to no file, in KiB. */
static long touched(void)
{
    FILE *f;
    char line[256];
    long n;
    n = -1;
    f = fopen("/proc/self/smaps_rollup","r");
    if (!f) die("this system does not say how much memory is in use","");
    while (fgets(line,sizeof line,f))
        if (!strncmp(line,"Anonymous:",10)) n = strtol(line+10,NULL,10);
    fclose(f);
    if (n < 0) die("smaps_rollup has no line Anonymous","");
    return n;
}

static void memory(const Source *source, Case *cases, size_t n, const char *name)
{
    CvmEngine *engine;
    CvmClass *image;
    CvmWorker *worker;
    CvmReceipt out;
    long at[4];
    size_t i;
    at[0] = touched();
    engine = new_engine();
    at[1] = touched();
    image = compile(engine,source);
    at[2] = touched();
    worker = new_worker(engine,NULL);
    for (i = 0; i < n; ++i) {
        if (strcmp(name,"*") && strcmp(name,cases[i].name)) continue;
        cases[i].request.code.image = image;
        cvm_worker_call(worker,&cases[i].request,&out);
    }
    at[3] = touched();
    printf("%ld %ld %ld\n",at[1]-at[0],at[2]-at[1],at[3]-at[2]);
}

/* What most commands need. */
typedef struct { CvmEngine *engine; CvmClass *image; CvmWorker *worker; } Library;

static void make(Library *l, const Source *source, Case *cases, size_t n)
{
    CvmLimits limits;
    size_t i;
    l->engine = new_engine();
    /* A worker remembers Pedersen results from call to call. The calls of the
     * benchmark repeat, so C would look up what Rust computes. Keep only one. */
    memset(&limits,0,sizeof limits);
    limits.cache_pairs = 1;
    l->worker = new_worker(l->engine,&limits);
    l->image = compile(l->engine,source);
    for (i = 0; i < n; ++i) cases[i].request.code.image = l->image;
}

int main(int argc, char **argv)
{
    Case *cases;
    Source source;
    Library l;
    CvmWorker *plain;
    CvmLimits limits;
    CvmReceipt out;
    char command[16], name[32];
    unsigned long calls;
    size_t n, i;
    if (argc != 3) die("usage: drive CLASS CASES","");
    memset(&l,0,sizeof l);
    read_class(&source,argv[1]);
    cases = load_cases(argv[2],&n);
    while (scanf("%15s %31s",command,name) == 2) {
        for (i = 0; i < n && strcmp(name,cases[i].name); ++i)
            ;
        if (i == n && strcmp(name,"*") && strcmp(name,"-")) die("no such case:",name);
        if (!strcmp(command,"create") || !strcmp(command,"memory")) {
            if (scanf("%lu",&calls) != 1 || !calls) die("how often?",command);
            if (l.engine) die("this has to be the first command:",command);
            if (command[0] == 'c') create(calls);
            else memory(&source,cases,n,name);
            return 0;
        }
        if (!l.engine) make(&l,&source,cases,n);
        if (!strcmp(command,"check") && i < n) {
            call(l.worker,cases+i,&out);
            print_receipt(&out);
            fflush(stdout);
            continue;
        }
        if (scanf("%lu",&calls) != 1 || !calls) die("how often?",command);
        if ((!strcmp(command,"time") || !strcmp(command,"holes")) && i < n) {
            cases[i].request.flags = command[0] == 'h' ? CVM_COUNT_HOLES : 0;
            measure(l.worker,cases+i,calls);
        } else if (!strcmp(command,"each") || !strcmp(command,"show")) {
            plain = new_worker(l.engine,NULL);
            each(plain,cases,n,name,calls,command[0] == 's');
            cvm_worker_destroy(plain);
        } else if (!strcmp(command,"traced")) {
            memset(&limits,0,sizeof limits);
            limits.flags = CVM_WORKER_TRACE;
            limits.steps = 1UL << 20;   /* each depth has a row for each of them */
            plain = new_worker(l.engine,&limits);
            for (i = 0; i < n; ++i) cases[i].host.witness = watch;
            each(plain,cases,n,name,calls,0);
            for (i = 0; i < n; ++i) cases[i].host.witness = NULL;
            cvm_worker_destroy(plain);
        } else if (!strcmp(command,"fresh") && i < n) {
            digest = 0;
            while (calls--) {
                plain = new_worker(l.engine,NULL);
                cvm_worker_call(plain,&cases[i].request,&out);
                mix_receipt(plain,&out);
                cvm_worker_destroy(plain);
            }
            printf("%lu\n",digest);
        } else if (!strcmp(command,"load")) {
            while (calls--) cvm_class_destroy(compile(l.engine,&source));
            puts("done");
        } else die("unknown command:",command);
        fflush(stdout);
    }
    return 0;
}
