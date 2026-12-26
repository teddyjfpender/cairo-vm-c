/* A generated class with its hints, builtins and syscalls, through the
 * public engine API. Promises: no fault of memory or arithmetic, the fast
 * and the checked worker give the same receipt, a used worker equals a new
 * one, and the final memory can always be relocated and exported. */
#include "encode.h"
#include "engine.h"
#include "program.h"

typedef struct {
    CvmStatus status;
    CvmFailure failure;
    CvmWord digest;     /* of the receipt and of the memory */
} Outcome;

static Program p;

static void add(CvmWord *digest, CvmWord x)
{
    *digest = (*digest ^ x)*0x100000001b3UL;
    *digest ^= *digest >> 29;
}

static CvmError absorb(void *digest, const unsigned char *data, size_t n)
{
    size_t i;
    for (i = 0; i < n; ++i) add(digest,data[i]);
    return CVM_OK;
}

static int witness(void *context, const CvmWitness *w)
{
    static CvmRange ranges[128];
    CvmWord *digest, memory;
    CvmAddr a;
    CvmValue x;
    size_t i, n;
    digest = context;
    PROMISE(w->segments <= 128,"a worker has the segments it was given");
    add(digest,w->final_regs.pc.off);
    add(digest,w->final_regs.ap);
    add(digest,w->final_regs.fp);
    for (i = 0; i < w->segments; ++i) {
        a.seg = (long)i;
        n = cvm_size(w->memory,a.seg);
        add(digest,n);
        for (a.off = 0; a.off < n; ++a.off) {
            x = cvm_read(w->memory,a);
            add(digest,(CvmWord)x.kind);
            if (x.kind == CVM_PTR) {
                add(digest,(CvmWord)x.as.p.seg);
                add(digest,x.as.p.off);
            } else if (x.kind) absorb(digest,(unsigned char *)x.as.f.limb,sizeof(Felt));
        }
    }
    PROMISE(!cvm_ranges(w->memory,NULL,ranges,w->segments),"finished memory can be relocated");
    memory = 0;
    /* Pointers can lie past 2^64 after relocation, which is an error. */
    (void)cvm_encode_memory(w->memory,ranges,w->segments,absorb,&memory);
    (void)cvm_encode_trace(ranges,w->segments,w->trace,w->rows,absorb,&memory);
    (void)cvm_encode_pie(w->memory,absorb,&memory);
    return CVM_HOST_OK;
}

/* A slot holds what the generator counts on, and zero elsewhere. */
static int storage(void *context, const Felt *contract, const Felt *key, Felt *out)
{
    size_t i;
    (void)context;
    (void)contract;
    *out = small(0);
    for (i = 0; i < 3; ++i) if (!memcmp(key,p.keys+i,sizeof *key)) *out = p.values[i];
    return CVM_HOST_OK;
}

static Outcome execute(CvmWorker *worker, const CvmRequest *request, CvmWord *digest)
{
    CvmReceipt r;
    Outcome o;
    size_t i;
    *digest = 0;
    memset(&o,0,sizeof o);
    o.status = cvm_worker_call(worker,request,&r);
    PROMISE(o.status == r.status && o.status < CVM_HOST_FAILED,"a good request gets a verdict");
    o.failure = r.failure;
    add(digest,r.gas_used);
    add(digest,r.gas_left);
    add(digest,r.total.steps);
    add(digest,r.total.holes);
    for (i = 0; i < r.total.builtin_count; ++i) add(digest,r.total.builtins[i]);
    for (i = 0; i < r.total.syscall_count; ++i) add(digest,r.total.syscalls[i].count);
    for (i = 0; i < r.result_count; ++i)
        absorb(digest,(const unsigned char *)r.result[i].limb,sizeof(Felt));
    for (i = 0; i < r.access_count; ++i) {
        add(digest,r.accesses[i].kind);
        absorb(digest,(const unsigned char *)r.accesses[i].key.limb,sizeof(Felt));
        absorb(digest,(const unsigned char *)r.accesses[i].value.limb,sizeof(Felt));
    }
    for (i = 0; i < r.event_count; ++i) add(digest,r.events[i].data_count);
    o.digest = *digest;
    return o;
}

static void same(const Outcome *a, const Outcome *b, const char *what)
{
    if (a->status == b->status && a->digest == b->digest &&
        a->failure.reason == b->failure.reason && a->failure.error == b->failure.error &&
        a->failure.pc == b->failure.pc && a->failure.gas_left == b->failure.gas_left) return;
    fprintf(stderr,"%s: %s %s at %lu, then %s %s at %lu\n",what,
            cvm_reason_text(a->failure.reason),cvm_error(a->failure.error),
            (unsigned long)a->failure.pc,cvm_reason_text(b->failure.reason),
            cvm_error(b->failure.error),(unsigned long)b->failure.pc);
    PROMISE(0,what);
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static CvmEngine *engine;
    static CvmPrice prices[CVM_SYS_COUNT];
    static const CvmWord builtins[] = {4050,583,4085,491,230,604,3334};
    static const CvmWord flags[] = {CVM_WORKER_CHECKED|CVM_WORKER_TRACE,CVM_WORKER_TRACE,0};
    static CvmWord digest;
    Input in;
    CvmRules rules;
    CvmCallbacks host;
    CvmClass *image;
    CvmWorker *worker;
    CvmClassError wrong;
    CvmEntry entry;
    CvmLimits limits;
    CvmRequest q;
    Outcome first, next;
    size_t i;
    in.data = data;
    in.left = size;
    if (!engine) PROMISE(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine),
                         "an engine is created");
    program_build(&p,&in,1);
    memset(&entry,0,sizeof entry);
    entry.kind = CVM_EXTERNAL;
    entry.selector = small(1);
    entry.pc = p.pc;
    entry.count = p.builtin_count;
    memcpy(entry.builtins,p.builtins,sizeof p.builtins);
    if (cvm_class_compile(engine,p.code,p.words,p.hints,p.hint_count,&entry,1,&image,&wrong)) {
        fprintf(stderr,"%s %lu: %s\n",wrong.what ? wrong.what : "",(unsigned long)wrong.index,wrong.reason);
        PROMISE(0,"a generated class compiles");
    }
    for (i = 0; i < CVM_SYS_COUNT; ++i) prices[i].base = 10000+100*i;
    memset(&rules,0,sizeof rules);
    rules.syscalls = prices;
    rules.syscall_count = CVM_SYS_COUNT;
    rules.syscall_prepaid = 10000;
    rules.entry = 10000;
    rules.builtins = builtins;
    rules.builtin_count = p.test_prices ? 0 : 7;
    rules.max_depth = 4;
    rules.max_event_keys = rules.max_event_data = 300;
    rules.max_events = 1000;
    memset(&host,0,sizeof host);
    host.context = &digest;
    host.storage = storage;
    host.witness = witness;
    memset(&limits,0,sizeof limits);
    limits.bytes = 1UL << 28;
    limits.segments = SEGMENTS;
    limits.stack = p.stack;
    limits.cells = limits.builtin_cells = p.cells_each < 64 ? 64 : p.cells_each; /* the least */
    limits.calls = 16;
    limits.words = limits.accesses = 4096;
    limits.steps = MAX_STEPS+1;
    limits.cache_pairs = p.small_cache ? 8 : 0;
    limits.dict_keys = p.dict_keys;
    limits.dict_accesses = p.dict_accesses;
    limits.gates = p.gates;
    memset(&q,0,sizeof q);
    q.rules = &rules;
    q.host = &host;
    q.code.image = image;
    q.code.metering = p.test_prices ? CVM_BY_STEPS : CVM_BY_GAS;
    q.kind = CVM_EXTERNAL;
    q.selector = entry.selector;
    q.caller = small(3);
    q.contract = small(100);
    q.gas = p.gas;
    q.steps = MAX_STEPS+1;
    q.args = p.calldata;
    q.count = p.cells;
    q.flags = size & 1 ? CVM_COUNT_HOLES : 0;
    q.seed[0] = 1;
    memset(&first,0,sizeof first);
    for (i = 0; i < 3; ++i) {
        limits.flags = flags[i];
        PROMISE(!cvm_worker_create(engine,&limits,&worker),"a worker is created");
        next = execute(worker,&q,&digest);
        if (!i) first = next;
        else same(&first,&next,"checked and fast worker");
        next = execute(worker,&q,&digest);
        same(&first,&next,"new and used worker");
        cvm_worker_destroy(worker);
    }
    cvm_class_destroy(image);
    return 0;
}
