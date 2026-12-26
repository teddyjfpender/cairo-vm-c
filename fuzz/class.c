/* A generated class with its hints, builtins and syscalls, through the
 * public engine API. Promises: no fault of memory or arithmetic, the fast
 * and the checked worker give the same receipt, a used worker equals a new
 * one, and the final memory can always be relocated and exported. */
/* runner.h and engine.h both name a type CvmSink. */
#define CvmSink CvmCellSink
#include "encode.h"
#undef CvmSink
#include "engine.h"
#include "program.h"

typedef struct {
    CvmError error;
    CvmReceipt receipt;
    CvmRegs regs;
    CvmWord digest;
} Outcome;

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

static CvmError witness(void *context, const CvmWitness *w)
{
    static CvmRange ranges[SEGMENTS];
    Outcome *o;
    CvmAddr a;
    CvmValue x;
    CvmWord memory;
    size_t i, n;
    o = context;
    o->regs = w->final_regs;
    for (i = 0; i < w->segments; ++i) {
        a.seg = (long)i;
        n = cvm_size(w->memory,a.seg);
        add(&o->digest,n);
        for (a.off = 0; a.off < n; ++a.off) {
            x = cvm_read(w->memory,a);
            add(&o->digest,(CvmWord)x.kind);
            if (x.kind == CVM_PTR) {
                add(&o->digest,(CvmWord)x.as.p.seg);
                add(&o->digest,x.as.p.off);
            } else if (x.kind) absorb(&o->digest,(unsigned char *)x.as.f.limb,sizeof(Felt));
        }
    }
    PROMISE(!cvm_ranges(w->memory,NULL,ranges,w->segments),"finished memory can be relocated");
    memory = 0;
    /* Pointers can lie past 2^64 after relocation, which is an error. */
    (void)cvm_encode_memory(w->memory,ranges,w->segments,absorb,&memory);
    (void)cvm_encode_trace(ranges,w->segments,w->trace,w->rows,absorb,&memory);
    (void)cvm_encode_pie(w->memory,absorb,&memory);
    return CVM_OK;
}

static Outcome execute(CvmWorker *worker, const CvmRequest *request)
{
    Outcome o;
    Felt x;
    size_t i;
    memset(&o,0,sizeof o);
    o.error = cvm_execute_call(worker,request,&o.receipt);
    if (cvm_witness_export(worker,witness,&o)) o.digest = 0;
    if (o.error) return o;
    for (i = 0; !cvm_result_word(worker,i,&x); ++i)
        absorb(&o.digest,(unsigned char *)x.limb,sizeof x);
    PROMISE(i == o.receipt.result.end.off-o.receipt.result.begin.off,"each result word can be read");
    for (i = 0; i < o.receipt.written; ++i)
        absorb(&o.digest,(const unsigned char *)&o.receipt.writes[i],sizeof(CvmSlot));
    for (i = 0; i < o.receipt.emitted; ++i) add(&o.digest,o.receipt.events[i].data.end.off);
    return o;
}

static void same(const Outcome *a, const Outcome *b, const char *what)
{
    if (a->error == b->error && a->digest == b->digest &&
        a->receipt.steps == b->receipt.steps && a->receipt.gas_left == b->receipt.gas_left &&
        a->receipt.syscalls == b->receipt.syscalls && a->receipt.panicked == b->receipt.panicked &&
        a->receipt.written == b->receipt.written && a->receipt.emitted == b->receipt.emitted &&
        a->regs.pc.seg == b->regs.pc.seg && a->regs.pc.off == b->regs.pc.off &&
        a->regs.ap == b->regs.ap && a->regs.fp == b->regs.fp) return;
    fprintf(stderr,"%s: %s after %lu steps, then %s after %lu steps\n",what,
            cvm_error(a->error),(unsigned long)a->receipt.steps,
            cvm_error(b->error),(unsigned long)b->receipt.steps);
    PROMISE(0,what);
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static CvmEngine *engine;
    static Program p;
    static const CvmWord flags[] = {CVM_WORKER_CHECKED|CVM_WORKER_TRACE,CVM_WORKER_TRACE,0};
    Input in;
    CvmClass *image;
    CvmWorker *worker;
    CvmEntry entry;
    CvmLimits limits;
    CvmSlot state[3];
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
    memset(&limits,0,sizeof limits);
    limits.segments = SEGMENTS;
    limits.stack = p.stack;
    limits.cells = p.cells_each;
    limits.calldata = CALLDATA;
    limits.steps = MAX_STEPS+1;
    limits.writes = limits.events = 4;
    limits.cache_pairs = p.small_cache ? 8 : 0;
    limits.dict_keys = p.dict_keys;
    limits.dict_accesses = p.dict_accesses;
    limits.gates = p.gates;
    for (i = 0; i < 3; ++i) {
        state[i].key = p.keys[i];
        state[i].value = p.values[i];
    }
    PROMISE(!cvm_class_compile(engine,p.code,p.words,p.hints,p.hint_count,&entry,1,&image),
            "a generated class compiles");
    memset(&q,0,sizeof q);
    q.caller = small(3);
    q.contract = small(5);
    q.gas = p.gas;
    q.steps = p.steps+1;
    q.args = p.calldata;
    q.count = p.cells;
    q.state = state;
    q.slots = 3;
    q.points = p.points;
    q.pairs = 2;
    memset(&first,0,sizeof first);
    for (i = 0; i < 3; ++i) {
        limits.flags = flags[i];
        PROMISE(!cvm_worker_create(image,CVM_EXTERNAL,&entry.selector,
                                   p.test_prices ? CVM_PROFILE_TEST_222 : CVM_PROFILE_LEAF,
                                   &limits,&worker),
                "a worker is created");
        next = execute(worker,&q);
        if (!i) first = next;
        else same(&first,&next,i == 1 ? "checked and fast traced worker" : "checked and fast worker");
        next = execute(worker,&q);
        same(&first,&next,"new and used worker");
        cvm_worker_reset(worker);
        cvm_worker_destroy(worker);
    }
    cvm_class_destroy(image);
    return 0;
}
