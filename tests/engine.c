/* The life of engines, classes and workers: bad inputs, failed allocations and
 * a worker that needs no heap once it is warm. */
#include "contract.h"
#include "starknet_0_14_4.h"
#include <stdlib.h>

#ifdef FAIL_HEAP
static size_t calls, live, fault, allocations;
#ifdef __linux__
#include <sys/types.h>
#include <sys/mman.h>
/* Force the large-store heap fallback, including every failure point.
 * A warmed worker must not make another mapping either. */
void *__wrap_mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
    (void)addr; (void)length; (void)prot; (void)flags; (void)fd; (void)offset;
    ++calls;
    return MAP_FAILED;
}
#endif
void *__real_malloc(size_t);
void *__real_calloc(size_t,size_t);
void *__real_realloc(void *,size_t);
void __real_free(void *);
void *__wrap_malloc(size_t n)
{
    void *p;
    ++calls;
    if (++allocations == fault) return NULL;
    p = __real_malloc(n);
    if (p) ++live;
    return p;
}
void *__wrap_calloc(size_t n, size_t width)
{
    void *p;
    ++calls;
    if (++allocations == fault) return NULL;
    p = __real_calloc(n,width);
    if (p) ++live;
    return p;
}
void *__wrap_realloc(void *p, size_t n)
{
    void *q;
    int fresh;
    fresh = p == NULL;
    ++calls;
    if (++allocations == fault) return NULL;
    assert(n);
    q = __real_realloc(p,n);
    if (fresh && q) ++live;
    return q;
}
void __wrap_free(void *p)
{
    ++calls;
    if (p) { assert(live); --live; }
    __real_free(p);
}
#endif

enum { LEAF = 1, FAMILY };
static Script script;

/* FAMILY writes, emits, sends and calls LEAF. LEAF answers its arguments. */
static void write_script(void)
{
    size_t r;
    memset(&script,0,sizeof script);
    entry(&script,CVM_EXTERNAL,num(LEAF));
    ask(&script,"StorageRead");
    word(&script,0); word(&script,1);
    answer(&script,4,1);
    leave(&script,0,ARGS,0,1);
    entry(&script,CVM_EXTERNAL,num(FAMILY));
    ask(&script,"StorageWrite");
    word(&script,0); word(&script,1); word(&script,9);
    answer(&script,5,0);
    ask(&script,"EmitEvent");
    args(&script,0,1); args(&script,0,1);
    answer(&script,6,0);
    ask(&script,"SendMessageToL1");
    word(&script,3); args(&script,0,1);
    answer(&script,5,0);
    ask(&script,"CallContract");
    word(&script,1); word(&script,LEAF); args(&script,0,1);
    r = answer(&script,6,2);
    leave(&script,0,SPAN,r+2,0);
}

static int zero_storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    (void)context; (void)contract; (void)key;
    *value = num(0);
    return CVM_HOST_OK;
}

static CvmError lifecycle(void)
{
    static const CvmLimits limits = {0,1000,8,256,8,4,4,4,20,128,64,64,8,8,8,8,0};
    CvmEngine *e = NULL;
    CvmClass *c = NULL;
    CvmWorker *w = NULL;
    CvmCallbacks host;
    CvmRequest r;
    CvmReceipt out;
    CvmError rc;
    Felt x;
    size_t i;
#ifdef FAIL_HEAP
    size_t warm = 0;
#endif
    write_script();
    rc = cvm_engine_create(CVM_ABI_VERSION,0,&e);
    if (!rc) rc = cvm_class_compile(e,script.code,script.n,script.hints,script.hint_count,
                                    script.entries,script.entry_count,&c,NULL);
    if (!rc) rc = cvm_worker_create(e,&limits,&w);
    if (!rc) {
        /* The class has its own copy of everything. */
        memset(&script,0xff,sizeof script);
        memset(&host,0,sizeof host);
        host.storage = zero_storage;
        memset(&r,0,sizeof r);
        r.rules = &starknet_0_14_4;
        r.host = &host;
        r.code.image = c;
        r.code.metering = CVM_BY_GAS;
        r.mode = CVM_EXECUTE;
        r.class_hash = num(100);
        r.contract = num(1);
        r.kind = CVM_EXTERNAL;
        r.selector = num(FAMILY);
        r.args = &x;
        r.count = 1;
        r.gas = 200000;
        for (i = 0; i < 64; ++i) {
            x = num(i);
            host.class_hash = NULL;
            cvm_worker_call(w,&r,&out);
            assert(out.status == CVM_UNSUPPORTED);
            if (out.failure.reason == CVM_WHY_LIMIT) {
                rc = CVM_LIMIT;         /* no memory for the first machine */
                break;
            }
            assert(out.failure.reason == CVM_WHY_NO_CALLBACK);
            r.selector = num(LEAF);
            assert(cvm_worker_call(w,&r,&out) == CVM_RETURNED);
            assert(out.result_count == 1 && same(out.result,num(i)));
            assert(out.gas_used == 10000+14070 && out.access_count == 1);
            r.selector = num(FAMILY);
#ifdef FAIL_HEAP
            if (!i) warm = calls;
#endif
        }
#ifdef FAIL_HEAP
        assert(rc || calls == warm);
#endif
    }
    cvm_worker_destroy(w);
    cvm_class_destroy(c);
    cvm_engine_destroy(e);
    return rc;
}

/* The same with a nested call, whose machine is made on the first use. */
static CvmError family(void)
{
    World w;
    size_t i;
    CvmError rc;
#ifdef FAIL_HEAP
    size_t warm, hold;
    /* Only the machines may fail to be made here. */
    hold = fault;
    fault = 0;
#endif
    open_world(&w,NULL);
    write_script();
    place(&w,0,&script);
#ifdef FAIL_HEAP
    allocations = 0;
    fault = hold;
#endif
    w.call.count = 1;
    rc = CVM_OK;
    if (run(&w,0,num(FAMILY)) != CVM_RETURNED) {
        assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_LIMIT));
        rc = CVM_LIMIT;
        /* Memory is back: the same worker works again. */
        assert(run(&w,0,num(FAMILY)) == CVM_RETURNED);
    }
#ifdef FAIL_HEAP
    warm = calls;
#endif
    for (i = 0; i < 64; ++i) {
        w.pool[0] = num(i);
        assert(run(&w,0,num(FAMILY)) == CVM_RETURNED && same(w.r.result,num(i)));
        assert(w.r.calls == 2 && w.r.event_count == 1 && w.r.message_count == 1);
    }
#ifdef FAIL_HEAP
    assert(calls == warm);
#endif
    close_world(&w);
    return rc;
}

#ifndef FAIL_HEAP
static CvmError compile(const CvmEngine *e, const CvmHint *h, size_t hints,
                        const CvmEntry *entries, size_t n)
{
    CvmClass *c;
    CvmError rc;
    rc = cvm_class_compile(e,script.code,script.n,h,hints,entries,n,&c,NULL);
    assert(!rc == (c != NULL));
    cvm_class_destroy(c);
    return rc;
}

/* Hint number i of three is wrong. The other two are fine. */
static void refused_hint(const CvmEngine *e, const CvmEntry *entry, size_t i,
                         const CvmHint *bad, const char *name, const char *reason)
{
    CvmHint h[3];
    CvmClassError wrong;
    CvmClass *c;
    size_t j;
    memset(h,0,sizeof h);
    for (j = 0; j < 3; ++j) h[j].pc = j+1;
    h[i] = *bad;
    assert(cvm_class_compile(e,script.code,script.n,h,3,entry,1,&c,&wrong) == CVM_HINT);
    assert(!c && !strcmp(wrong.what,"hint") && wrong.index == i && wrong.pc == bad->pc);
    assert(name ? wrong.name && !strcmp(wrong.name,name) : !wrong.name);
    assert(!strcmp(wrong.reason,reason));
}

/* Every refused hint of the table is refused by its name, at its place. So are
 * numbers without a row and operands that no compiler writes. */
static void refusals(const CvmEngine *e, const CvmEntry *entry)
{
    const CvmHintInfo *row;
    CvmHint h;
    CvmEntry other[2];
    CvmClassError wrong;
    CvmClass *c;
    Felt code;
    size_t i, served, refused;
    memset(&h,0,sizeof h);
    h.pc = 2;
    served = refused = 0;
    for (i = 0; (row = cvm_hint_info(i)) != NULL; ++i) {
        h.kind = row->kind;
        if (row->refused) refused_hint(e,entry,refused%3,&h,row->name,row->refused);
        if (row->refused) ++refused;
        else ++served;
        /* refused_hint expects index and pc to agree with the order. */
        h.pc = refused%3+1;
    }
    assert(served == CVM_HINT_COUNT-1 && refused >= 30);
    assert(!cvm_hint_info((size_t)-1));
    h.kind = CVM_NO_HINT;
    h.pc = 2;
    refused_hint(e,entry,1,&h,NULL,cvm_hint_refused(&h));
    h.kind = CVM_LT;
    h.args[1].kind = CVM_DEREF;
    h.args[1].a.offset = 32768;
    refused_hint(e,entry,1,&h,"TestLessThan","an input is not one that a compiler writes");
    h.kind = CVM_ALLOC;
    h.pc = 0;
    refused_hint(e,entry,1,&h,"AllocSegment","the hints are not in order of pc");
    h.pc = script.n;
    refused_hint(e,entry,2,&h,"AllocSegment","it lies outside the code");

    other[0] = other[1] = *entry;
    assert(cvm_class_compile(e,script.code,script.n,NULL,0,other,2,&c,&wrong) == CVM_IDENTITY);
    assert(!strcmp(wrong.what,"entry") && wrong.index == 1 && !wrong.name && wrong.reason);
    other[0].pc = script.n;
    assert(cvm_class_compile(e,script.code,script.n,NULL,0,other,1,&c,&wrong) == CVM_OPERAND);
    assert(!strcmp(wrong.what,"entry") && !wrong.index && wrong.pc == script.n);
    memset(&code,255,sizeof code);
    assert(cvm_class_compile(e,&code,1,NULL,0,entry,1,&c,&wrong) == CVM_OPERAND);
    assert(!strcmp(wrong.what,"code") && !wrong.index && wrong.reason);
    assert(cvm_class_compile(e,NULL,1,NULL,0,entry,1,&c,&wrong) == CVM_OPERAND);
    assert(!wrong.what && wrong.reason);
    assert(!cvm_class_compile(e,script.code,script.n,NULL,0,entry,1,&c,&wrong));
    assert(c && !wrong.what && !wrong.reason);
    cvm_class_destroy(c);
}

static void bad_inputs(void)
{
    CvmEngine *e, *other;
    CvmWorker *w;
    CvmEntry entries[2];
    CvmHint h;
    CvmLimits l;
    size_t i;
    assert(cvm_abi_version() == CVM_ABI_VERSION && CVM_ABI_VERSION == 0x30000UL);
    assert(cvm_engine_create(1,0,&e) == CVM_EXTENSION && !e);
    assert(cvm_engine_create(CVM_ABI_VERSION+1,0,&e) == CVM_EXTENSION && !e);
    assert(cvm_engine_create(CVM_ABI_VERSION,2,&e) == CVM_EXTENSION && !e);
    assert(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&e));
    assert(!cvm_engine_create(CVM_ABI_VERSION,0,&other));
    write_script();
    memset(entries,0,sizeof entries);
    memset(&h,0,sizeof h);
    entries[0].kind = entries[1].kind = CVM_EXTERNAL;
    assert(!compile(e,NULL,0,entries,1));
    assert(compile(e,NULL,0,entries,2) == CVM_IDENTITY);
    refusals(e,entries);
    entries[0].count = 13;
    assert(compile(e,NULL,0,entries,1) == CVM_LIMIT);
    /* Builtins must come in Starknet's order, once, and be ones it has. */
    entries[0].count = 2;
    entries[0].builtins[0] = CVM_PEDERSEN;
    entries[0].builtins[1] = CVM_RANGE128;
    assert(!compile(e,NULL,0,entries,1));
    entries[0].builtins[1] = CVM_PEDERSEN;
    assert(compile(e,NULL,0,entries,1) == CVM_BUILTIN);
    entries[0].builtins[0] = CVM_RANGE128;
    assert(compile(e,NULL,0,entries,1) == CVM_BUILTIN);
    entries[0].count = 1;
    entries[0].builtins[0] = CVM_ECDSA;
    assert(compile(e,NULL,0,entries,1) == CVM_BUILTIN);
    entries[0].builtins[0] = CVM_KECCAK;
    assert(compile(e,NULL,0,entries,1) == CVM_BUILTIN);
    entries[0].builtins[0] = (CvmBuiltin)99;
    assert(compile(e,NULL,0,entries,1) == CVM_BUILTIN);

    assert(cvm_worker_create(NULL,NULL,&w) == CVM_OPERAND && !w);
    memset(&l,0,sizeof l);
    assert(!cvm_limits_fault(NULL) && !cvm_limits_fault(&l) && !l.stack);
    for (i = 0; i < 8; ++i) {
        static const char *const names[] = {"flags", "cache_pairs", "segments", "stack",
            "cells", "calls", "accesses", "steps"};
        memset(&l,0,sizeof l);
        switch (i) {
        case 0: l.flags = 4; break;
        case 1: l.cache_pairs = 3; break;
        case 2: l.segments = 16; break;
        case 3: l.stack = 63; break;
        case 4: l.cells = (size_t)-1; break;
        case 5: l.calls = 0x80000000UL; break;
        case 6: l.accesses = (size_t)-1; break;
        case 7: l.steps = (size_t)-1; break;
        }
        assert(cvm_worker_create(e,&l,&w) == CVM_OPERAND && !w);
        assert(!strcmp(cvm_limits_fault(&l)+strlen("limits."),names[i]));
    }
    cvm_engine_destroy(other);
    cvm_engine_destroy(e);
    cvm_engine_destroy(NULL);
    cvm_class_destroy(NULL);
    cvm_worker_destroy(NULL);
}

static int refused(World *w, CvmReason why)
{
    run(w,0,num(LEAF));
    return is(w,CVM_BAD_REQUEST,why) && !w->r.calls && !w->r.result &&
        !w->witnesses && w->r.failure.call == CVM_NO_CALL;
}

/* A bad request runs nothing and the worker stays usable. */
static void bad_requests(void)
{
    static const Felt huge = {{~0UL,~0UL,~0UL,~0UL}};
    World w, v;
    CvmRules mine;
    CvmPrice prices[CVM_SYS_COUNT];
    CvmBlockInfo block;
    CvmTxInfo tx;
    CvmRequest good;
    CvmReceipt out;
    CvmClass *theirs;
    size_t i, k;
    open_world(&w,NULL);
    open_world(&v,NULL);
    write_script();
    place(&w,0,&script);
    place(&v,0,&script);
    assert(cvm_worker_call(w.worker,&w.call,NULL) == CVM_BAD_REQUEST);
    assert(cvm_worker_call(w.worker,NULL,&out) == CVM_BAD_REQUEST);
    assert(cvm_worker_call(NULL,&w.call,&out) == CVM_BAD_REQUEST);
    assert(out.failure.reason == CVM_WHY_REQUEST);
    memset(&block,0,sizeof block);
    memset(&tx,0,sizeof tx);
    good = w.call;
    for (i = 0; i < 10; ++i) {
        w.call = good;
        switch (i) {
        case 0: w.call.kind = 0; break;
        case 1: w.call.kind = 4; break;
        case 2: w.call.flags = 4; break;
        case 3: w.call.caller = huge; break;
        case 4: w.pool[15] = huge; break;
        case 5: w.call.args = NULL; break;
        case 6: w.metering[0] = 3; break;
        case 7: block.sequencer = huge; w.call.block = &block; break;
        case 8: tx = w.info; tx.nonce = huge; w.call.tx = &tx; break;
        case 9: tx = w.info; tx.signature_count = 1; w.call.tx = &tx; break;
        }
        assert(refused(&w,CVM_WHY_REQUEST));
        w.metering[0] = CVM_BY_GAS;
        w.pool[15] = num(15);
    }
    w.call = good;
    theirs = w.classes[0];              /* a class of another engine, and none */
    w.classes[0] = v.classes[0];
    assert(refused(&w,CVM_WHY_REQUEST));
    w.classes[0] = NULL;
    assert(refused(&w,CVM_WHY_REQUEST));
    w.classes[0] = theirs;
    w.call.rules = NULL;
    assert(refused(&w,CVM_WHY_RULES));
    /* Same request and table addresses across valid and invalid edits.
     * A cache hit must imply exact equality, down to the last row. */
    mine = starknet_0_14_4;
    memcpy(prices,mine.syscalls,sizeof prices);
    mine.syscalls = prices;
    w.call.rules = &mine;
    assert(run(&w,0,num(LEAF)) == CVM_RETURNED);
    assert(run(&w,0,num(LEAF)) == CVM_RETURNED);
    for (i = 0; i < CVM_SYS_COUNT; ++i) {
        CvmWord saved = prices[i].base;
        prices[i].base = 0;
        for (k = 0; k < 2; ++k) {       /* a refused table is not remembered as a good one */
            assert(refused(&w,CVM_WHY_RULES));
            assert(!strcmp(w.r.failure.field,"rules.syscalls[].base"));
        }
        prices[i].base = saved;
    }
    assert(run(&w,0,num(LEAF)) == CVM_RETURNED);
    for (i = 0; i < 9; ++i) {
        mine = starknet_0_14_4;
        memcpy(prices,mine.syscalls,sizeof prices);
        mine.syscalls = prices;
        switch (i) {
        case 0: mine.max_depth = 0; break;
        case 1: mine.max_depth = 257; break;
        case 2: mine.validate_deploy = 3; break;
        case 3: mine.syscalls = NULL; break;
        case 4: mine.syscall_count = CVM_SYS_COUNT+1; break;
        case 5: mine.builtins.blake = 0; break;
        case 6: prices[CVM_SYS_STORAGE_READ].base = 9999; break;
        case 7: prices[CVM_SYS_STORAGE_READ].item = 1; break;
        case 8: mine.entry = 1UL << 32; break;
        }
        for (k = 0; k < 2; ++k) assert(refused(&w,CVM_WHY_RULES));
    }
    w.call = good;
    assert(run(&w,0,num(LEAF)) == CVM_RETURNED);
    assert(!cvm_call_at(NULL,0) && !cvm_call_at(w.worker,1));
    for (i = 0; i < 6; ++i) assert(strlen(cvm_status_text((CvmStatus)i)) > 20);
    for (i = 0; i <= CVM_WHY_BUSY; ++i) assert(strlen(cvm_reason_text((CvmReason)i)) > 20);
    assert(!strcmp(cvm_reason_text(CVM_WHY_PRICE),"The class needs a builtin price that "
                   "rules.builtins does not have. Take the rules of a newer protocol version, "
                   "or use your other VM."));
    assert(cvm_status_text((CvmStatus)6) && cvm_reason_text((CvmReason)99));
    assert(!strcmp(cvm_reason_text(CVM_WHY_BUSY),"The worker is already running a call. "
                   "Use another worker inside a callback."));
    close_world(&w);
    close_world(&v);
}

/* ---- One worker, many classes -------------------------------------------- */

/* Four classes. Two have the same length, one is long, two take builtins. Each has an
 * entry point for every way in which a call can end. */
enum { CLASSES = 4, RETURNS = 1, PANICS, BREAKS, REPEATS, CALLS_BREAKS, CALLS_PANICS, ENDS = CALLS_PANICS };

static void open_entry(int i, int end)
{
    CvmEntry *e;
    entry(&script,CVM_EXTERNAL,num((CvmWord)end));
    e = script.entries+script.entry_count-1;
    if (i < 2) return;
    e->count = i == 2 ? 2 : 3;
    e->builtins[0] = i == 2 ? CVM_RANGE128 : CVM_PEDERSEN;
    e->builtins[1] = i == 2 ? CVM_BITWISE : CVM_RANGE128;
    e->builtins[2] = CVM_EC_OP;
}

static void close_entry(int flag, int from, CvmWord a, CvmWord b)
{
    size_t k;
    for (k = 0; k < script.entries[script.entry_count-1].count; ++k) hand(&script,0);
    leave(&script,flag,from,a,b);
}

static void one_of_four(int i)
{
    static const CvmWord fill[CLASSES] = {3,3,1500,40};
    size_t at;
    CvmWord k;
    int end;
    memset(&script,0,sizeof script);
    for (end = RETURNS; end <= ENDS; ++end) {
        open_entry(i,end);
        ask(&script,"StorageWrite");
        word(&script,0); word(&script,(CvmWord)i); word(&script,(CvmWord)(10*i+end));
        answer(&script,5,0);
        push(&script,num((CvmWord)i+500));
        /* A gap that nobody touches is a hole. */
        op(&script,0x040780017fff7fffUL);
        op(&script,(CvmWord)(i+1));
        push(&script,num(1));
        switch (end) {
        case BREAKS: push(&script,num(7)); op(&script,0x400680017fff7fffUL); op(&script,8); break;
        case REPEATS: op(&script,0x010780017fff7fffUL); op(&script,0); break;
        case CALLS_BREAKS: case CALLS_PANICS:
            ask(&script,"CallContract");
            word(&script,(CvmWord)(1+(i+1)%CLASSES));
            word(&script,end == CALLS_BREAKS ? BREAKS : PANICS);
            args(&script,0,8);
            at = answer(&script,6,2);
            close_entry(0,SPAN,at+2,0);
            continue;
        }
        close_entry(end == PANICS,ARGS,(CvmWord)i,(CvmWord)(i+3));
    }
    /* Classes 0 and 1 differ in their constants only. */
    for (k = 0; k < fill[i]; ++k) op(&script,0x208b7fff7fff7ffeUL);
}

static CvmWord mix(CvmWord h, CvmWord x)
{
    h = (h ^ x)*0x9e3779b97f4a7c15UL;
    return h ^ h >> 29;
}

static CvmWord mix_felt(CvmWord h, const Felt *x)
{
    return mix(mix(mix(mix(h,x->limb[0]),x->limb[1]),x->limb[2]),x->limb[3]);
}

static CvmWord mix_resources(CvmWord h, const CvmResources *r)
{
    size_t i;
    h = mix(mix(mix(h,r->steps),r->holes),r->blakes);
    for (i = 0; i < r->builtin_count; ++i) h = mix(h,r->builtins[i]);
    for (i = 0; i < r->syscall_count; ++i) h = mix(mix(h,r->syscalls[i].count),r->syscalls[i].items);
    return h;
}

/* Everything that a receipt says, as one number. */
static CvmWord all_of(const World *w)
{
    const CvmReceipt *r = &w->r;
    const CvmCall *c;
    size_t i, k;
    CvmWord h = 1;
    h = mix(mix(mix(h,r->status),r->failure.reason),r->failure.error);
    h = mix(mix(mix(h,r->failure.call),r->failure.pc),r->failure.depth);
    h = mix(mix(mix(h,r->failure.gas_left),r->failure.steps),r->gas_used);
    h = mix_felt(mix_felt(h,&r->failure.class_hash),&r->failure.contract);
    for (i = 0; i < r->result_count; ++i) h = mix_felt(h,r->result+i);
    for (i = 0; i < r->access_count; ++i) {
        h = mix(mix(mix(h,r->accesses[i].kind),(CvmWord)r->accesses[i].undone),(CvmWord)r->accesses[i].apply);
        h = mix_felt(mix_felt(mix_felt(h,&r->accesses[i].contract),&r->accesses[i].key),&r->accesses[i].value);
    }
    for (i = 0; i < r->calls; ++i) {
        c = cvm_call_at(w->worker,i);
        h = mix(mix(mix(mix(h,c->status),(CvmWord)c->undone),c->gas_used),c->pc);
        for (k = 0; k < c->frame_count; ++k) h = mix(h,c->frames[k]);
        for (k = 0; k < c->result_count; ++k) h = mix_felt(h,c->result+k);
        h = mix_resources(h,&c->own);
    }
    return r->status == CVM_RETURNED || r->status == CVM_PANICKED ?
        mix_resources(mix_resources(h,&r->total),&r->by_steps) : h;
}

static size_t lengths[CLASSES];

static void four(World *w)
{
    static const CvmLimits limits = {0,4000,8,512,16,4,4,4,24,512,64,300,8,8,8,8,0};
    int i;
    open_world(w,&limits);
    w->call.flags = CVM_COUNT_HOLES;
    for (i = 0; i < CLASSES; ++i) {
        one_of_four(i);
        place(w,i,&script);
        lengths[i] = script.n;
    }
    w->metering[1] = CVM_BY_STEPS;
}

/* Every way to end in every class, followed by every other, in one worker. A receipt has
 * to be that of a worker that was made for this call. The class that ran is gone before
 * the next call, and a new one takes its place, perhaps at the same address. */
static void many_classes(void)
{
    static World w, fresh;
    CvmWord want[CLASSES*ENDS];
    int i, k, m, which, seen[CVM_BAD_REQUEST+1] = {0};
    for (i = 0; i < CLASSES*ENDS; ++i) {
        four(&fresh);
        ++seen[run(&fresh,i/ENDS,num((CvmWord)(1+i%ENDS)))];
        want[i] = all_of(&fresh);
        for (k = 0; k < i; ++k) assert(want[k] != want[i]);
        close_world(&fresh);
    }
    assert(seen[CVM_RETURNED] == 2*CLASSES && seen[CVM_PANICKED] == CLASSES);
    assert(seen[CVM_ENDED] == 2*CLASSES && seen[CVM_UNSUPPORTED] == CLASSES);
    four(&w);
    assert(lengths[0] == lengths[1] && lengths[0] != lengths[2]);
    for (i = 0; i < CLASSES*ENDS; ++i) for (k = 0; k < CLASSES*ENDS; ++k) for (m = 0; m < 2; ++m) {
        which = m ? k : i;
        run(&w,which/ENDS,num((CvmWord)(1+which%ENDS)));
        assert(all_of(&w) == want[which]);
        cvm_class_destroy(w.classes[which/ENDS]);
        one_of_four(which/ENDS);
        place(&w,which/ENDS,&script);
    }
    close_world(&w);
}

/* Worked out in Python from the Pedersen points and the documented formula.
 * The first case is the one in the tests of starknet_api. */
static void addresses(void)
{
    CvmDeploy d;
    Felt data[3], at;
    memset(&d,0,sizeof d);
    data[0] = num(60);
    data[1] = num(70);
    data[2] = hex("0x800000000000011000000000000000000000000000000000000000000000000");
    d.class_hash = num(0x110);
    d.salt = num(1337);
    d.args = data;
    d.count = 3;
    assert(cvm_deploy_address(NULL,&d,&at) == CVM_HOST_OK);
    assert(same(&at,hex("0x1f1738f1b5858801d5e4fc7c8f7a540cab9b611b66dab5fa3cab48d388e0058")));
    memset(&d,0,sizeof d);
    d.deployer = num(0x1234);
    d.class_hash = num(0x110);
    d.salt = num(5);
    assert(cvm_deploy_address(NULL,&d,&at) == CVM_HOST_OK);
    assert(same(&at,hex("0x114b9409542c6e50ee34871bc89c229cc3c9626e9ecf07c0b253f88c8ba9944")));
    d.count = 1;
    assert(cvm_deploy_address(NULL,&d,&at) == CVM_HOST_FAIL);
    d.count = (size_t)-1;
    d.args = data;
    assert(cvm_deploy_address(NULL,&d,&at) == CVM_HOST_FAIL);
}
#endif

#ifdef FAIL_HEAP
/* Keep the shared engine alive while failing each worker allocation,
 * including the private permutation cache and EC_OP base tables. */
static size_t table_worker_failures(void)
{
    CvmEngine *e;
    CvmWorker *w;
    CvmError rc;
    size_t baseline;
    fault = 0;
    assert(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&e));
    baseline = live;
    for (fault = 1; fault <= 200; ++fault) {
        allocations = 0;
        rc = cvm_worker_create(e,NULL,&w);
        if (rc) assert(rc == CVM_LIMIT && !w);
        cvm_worker_destroy(w);
        assert(live == baseline);
        if (!rc) break;
    }
    assert(fault > 1 && fault <= 200);
    cvm_engine_destroy(e);
    assert(!live);
    return fault-1;
}
#endif

#ifndef FAIL_HEAP
/* The hashes for callers. The values come from outside: hash(0,0) of Starknet,
 * the permutation of (0,0,0) of Hades and the one of zeros of Keccak. */
static void hashes(void)
{
    static const char *const hades[3] = {
        "0x79e8d1e78258000a28fc9d49e233bc6852357968577b1e386550ed6a9086133",
        "0x3840d003d0f3f96dbb796ff6aa6a63be5b5404b91ccaabca256154cbb6fb984",
        "0x1eb39da3f7d3b04142d0ac83d9da00c9325a61fb2ef326e50b70eaa8a3c7cc7"
    };
    Felt two[2], three[3], out, bad = {{0,0,0,~0UL}};
    CvmWord lanes[25];
    CvmEngine *e;
    int i, tables;
    for (tables = 0; tables < 2; ++tables) {
        assert(!cvm_engine_create(CVM_ABI_VERSION,tables ? CVM_ENGINE_TABLES : 0,&e));
        two[0] = two[1] = num(0);
        assert(cvm_engine_pedersen(e,&out,two));
        assert(same(&out,hex("0x49ee3eba8c1600700ee1b87eb599f16716b0b1022947733551fde4050ca6804")));
        two[0] = hex("0x3d937c035c878245caf64531a5756109c53068da139362728feb561405371cb");
        two[1] = hex("0x208a0a10250e382e1e4bbe2880906c2791bf6275695e02fbbc6aeff9cd8b31a");
        {
            Felt batch[6], expected[3];
            size_t j;
            for (j = 0; j < 3; ++j) {
                batch[2*j] = j ? two[0] : num(0);
                batch[2*j+1] = j ? two[1] : num(0);
                assert(cvm_engine_pedersen(e,expected+j,batch+2*j));
            }
            assert(cvm_engine_pedersen_many(e,NULL,NULL,0));
            assert(!cvm_engine_pedersen_many(NULL,batch,batch,3));
            assert(cvm_engine_pedersen_many(e,batch,batch,3));
            assert(!memcmp(batch,expected,sizeof expected));
        }
        assert(cvm_engine_pedersen(e,two,two));             /* in place */
        assert(same(two,hex("0x30e480bed5fe53fa909cc0f8c4d99b8f9f2c016be4c41e13a4848797979c662")));
        out = num(5);
        two[1] = bad;
        assert(!cvm_engine_pedersen(e,&out,two) && !cvm_engine_pedersen(NULL,&out,three));
        assert(!cvm_engine_pedersen(e,NULL,two) && !cvm_engine_pedersen(e,&out,NULL));
        assert(same(&out,num(5)));
        cvm_engine_destroy(e);
    }
    three[0] = three[1] = three[2] = num(0);
    assert(cvm_poseidon(three,three));
    for (i = 0; i < 3; ++i) assert(same(three+i,hex(hades[i])));
    three[2] = bad;
    assert(!cvm_poseidon(three,three) && same(three,hex(hades[0])));
    memset(lanes,0,sizeof lanes);
    cvm_keccak_f(lanes);
    assert(lanes[0] == 0xf1258f7940e1dde7UL && lanes[1] == 0x84d5ccf933c0478aUL &&
           lanes[24] == 0xeaf1ff7b5ceca249UL);
}
#endif

int main(void)
{
#ifdef FAIL_HEAP
    CvmError (*const stories[2])(void) = {lifecycle, family};
    CvmError rc;
    size_t failures, i;
    failures = table_worker_failures();
    for (i = 0; i < 2; ++i) {
        for (fault = 1; fault <= 200; ++fault) {
            calls = allocations = 0;
            rc = stories[i]();
            assert(!live);
            if (!rc) break;
            assert(rc == CVM_LIMIT);
            ++failures;
        }
        assert(fault >= 10 && fault <= 200);
    }
    printf("engine: %lu forced allocation failures, zero warm heap calls\n",
           (CvmWord)failures);
#else
    assert(!lifecycle() && !family());
    bad_inputs();
    bad_requests();
    many_classes();
    addresses();
    hashes();
    puts("engine: life cycle, bad classes, limits, rules and requests, classes in turn, addresses");
#endif
    return 0;
}
