/* A generated class with its hints, builtins and syscalls, through the
 * embedding interface. Promises: no fault of memory or arithmetic, the fast
 * and the checked worker give the same receipt, a used worker equals a new
 * one, and the final memory can always be relocated and exported. */
#include "encode.h"
#include "program.h"
#include "starknet_0_14_4.h"

typedef struct {
    CvmReceipt receipt;
    CvmWord digest;             /* of all memory, call records and lists */
} Outcome;

/* What the callbacks answer from. */
typedef struct {
    const Program *p;
    const CvmClass *image;
    CvmWord digest;
} Host;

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

static void add_felts(CvmWord *digest, const Felt *x, size_t n)
{
    size_t i;
    add(digest,n);
    for (i = 0; i < 4*n; ++i) add(digest,x[i/4].limb[i%4]);
}

static int witness(void *context, const CvmWitness *w)
{
    static CvmRange ranges[SEGMENTS];
    Host *h;
    CvmAddr a;
    CvmValue x;
    CvmWord memory;
    size_t i, n;
    h = context;
    add(&h->digest,(CvmWord)w->final_regs.pc.seg);
    add(&h->digest,w->final_regs.pc.off);
    add(&h->digest,w->final_regs.ap);
    add(&h->digest,w->final_regs.fp);
    for (i = 0; i < w->segments; ++i) {
        a.seg = (long)i;
        n = cvm_size(w->memory,a.seg);
        add(&h->digest,n);
        for (a.off = 0; a.off < n; ++a.off) {
            x = cvm_read(w->memory,a);
            add(&h->digest,(CvmWord)x.kind);
            if (x.kind == CVM_PTR) {
                add(&h->digest,(CvmWord)x.as.p.seg);
                add(&h->digest,x.as.p.off);
            } else if (x.kind) add_felts(&h->digest,&x.as.f,1);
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

static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    const Program *p;
    size_t i;
    (void)contract;
    p = ((Host *)context)->p;
    *value = small(0);
    for (i = 0; i < 3; ++i)
        if (!memcmp(key,&p->state[i].key,sizeof *key)) *value = p->state[i].value;
    return CVM_HOST_OK;
}

/* Half of all classes exist, and they are this one. */
static int class_code(void *context, const Felt *hash, CvmCode *code)
{
    if (!(hash->limb[0] & 1)) return CVM_HOST_NONE;
    code->image = ((Host *)context)->image;
    code->metering = CVM_BY_GAS;
    return CVM_HOST_OK;
}

static Outcome execute(CvmWorker *worker, const CvmRequest *request, Host *host)
{
    Outcome o;
    const CvmReceipt *r;
    const CvmCall *c;
    const CvmRefused *refused;
    size_t i, j;
    host->digest = 0;
    cvm_worker_call(worker,request,&o.receipt);
    r = &o.receipt;
    PROMISE(r->status != CVM_BAD_REQUEST && r->status != CVM_HOST_FAILED,"a good request runs");
    for (i = 0; i < r->calls; ++i) {
        c = cvm_call_at(worker,i);
        PROMISE(c,"each call has a record");
        add(&host->digest,(CvmWord)c->status);
        add(&host->digest,c->gas_used);
        add(&host->digest,c->own.steps);
        add(&host->digest,c->own.holes);
        add(&host->digest,c->pc);
        PROMISE(c->frame_count <= CVM_FRAMES,"the list of open functions has a limit");
        for (j = 0; j < c->frame_count; ++j) {
            PROMISE(c->frames[j] < host->p->words,"a call instruction lies in the code");
            add(&host->digest,c->frames[j]);
        }
        add_felts(&host->digest,c->result,c->result_count);
        for (j = 0; j < c->own.builtin_count; ++j) add(&host->digest,c->own.builtins[j]);
        for (j = 0; j < c->own.syscall_count; ++j) add(&host->digest,c->own.syscalls[j].count);
    }
    refused = &r->failure.refused;
    add(&host->digest,refused->kind);
    add(&host->digest,refused->via);
    add_felts(&host->digest,&refused->contract,1);
    add_felts(&host->digest,&refused->class_hash,1);
    add_felts(&host->digest,&refused->selector,1);
    add(&host->digest,r->failure.cell);
    add_felts(&host->digest,&r->failure.value,1);
    add_felts(&host->digest,r->result,r->result_count);
    for (i = 0; i < r->access_count; ++i) {
        add(&host->digest,r->accesses[i].kind);
        add(&host->digest,(CvmWord)r->accesses[i].apply);
        add_felts(&host->digest,&r->accesses[i].value,1);
    }
    for (i = 0; i < r->event_count; ++i) {
        add_felts(&host->digest,r->events[i].keys,r->events[i].key_count);
        add_felts(&host->digest,r->events[i].data,r->events[i].data_count);
    }
    o.digest = host->digest;
    return o;
}

static void same(const Outcome *a, const Outcome *b, const char *what)
{
    const CvmReceipt *x, *y;
    x = &a->receipt;
    y = &b->receipt;
    if (a->digest == b->digest && x->status == y->status &&
        x->failure.reason == y->failure.reason && x->failure.error == y->failure.error &&
        x->failure.pc == y->failure.pc && x->failure.gas_left == y->failure.gas_left &&
        x->gas_left == y->gas_left && x->total.steps == y->total.steps && x->calls == y->calls)
        return;
    fprintf(stderr,"%s: status %d, reason %d after %lu steps, then status %d, reason %d after "
            "%lu steps\n",what,x->status,x->failure.reason,x->total.steps,y->status,
            y->failure.reason,y->total.steps);
    PROMISE(0,what);
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static CvmEngine *engine;
    static Program p;
    static const CvmWord flags[] = {CVM_WORKER_CHECKED|CVM_WORKER_TRACE,CVM_WORKER_TRACE,0};
    Input in;
    CvmBlockInfo block;
    CvmTxInfo tx;
    CvmCallbacks callbacks;
    CvmClass *image;
    CvmClassError wrong;
    CvmWorker *worker;
    CvmRequest q;
    Outcome first, next;
    Host host;
    size_t i;
    in.data = data;
    in.left = size;
    if (!engine) PROMISE(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine),
                         "an engine is created");
    program_build(&p,&in,1);
    if (cvm_class_compile(engine,p.code,p.words,p.hints,p.hint_count,&p.entry,1,&image,&wrong)) {
        fprintf(stderr,"%s %lu: %s\n",wrong.what ? wrong.what : "",(CvmWord)wrong.index,wrong.reason);
        PROMISE(0,"a generated class compiles");
    }
    host.p = &p;
    host.image = image;
    memset(&callbacks,0,sizeof callbacks);
    callbacks.context = &host;
    callbacks.storage = storage;
    callbacks.class_code = class_code;
    callbacks.witness = witness;
    memset(&block,0,sizeof block);
    block.number = 1000;
    memset(&tx,0,sizeof tx);
    tx.version = small(1);
    tx.chain_id = small(1);
    memset(&q,0,sizeof q);
    q.rules = &starknet_0_14_4;
    q.host = &callbacks;
    q.code.image = image;
    q.code.metering = size & 2 ? CVM_BY_STEPS : CVM_BY_GAS;
    q.steps = MAX_STEPS/2;
    q.mode = CVM_EXECUTE;
    q.kind = CVM_EXTERNAL;
    q.selector = p.entry.selector;
    q.caller = small(3);
    q.contract = small(5);
    q.gas = p.gas;
    q.args = p.calldata;
    q.count = p.cells;
    q.block = &block;
    q.tx = &tx;
    q.flags = size & 1 ? CVM_COUNT_HOLES : 0;
    q.seed[0] = 1;
    memset(&first,0,sizeof first);
    for (i = 0; i < 3; ++i) {
        p.limits.flags = flags[i];
        PROMISE(!cvm_worker_create(engine,&p.limits,&worker),"a worker is created");
        next = execute(worker,&q,&host);
        if (!i) first = next;
        else same(&first,&next,i == 1 ? "checked and fast traced worker" : "checked and fast worker");
        next = execute(worker,&q,&host);
        same(&first,&next,"new and used worker");
        cvm_worker_destroy(worker);
    }
    cvm_class_destroy(image);
    return 0;
}
