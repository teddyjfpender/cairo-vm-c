#include "engine.h"
#include <string.h>
#include <assert.h>
#include <stdio.h>

static const CvmWord program[] = {
    0x480a7ffa7fff8000UL, 0x480a7ffb7fff8000UL,
    0x480680017fff8000UL, 0, 0x480a7ffc7fff8000UL,
    0x480a7ffd7fff8000UL, 0x208b7fff7fff7ffeUL
};
static CvmLimits limits = {12,48,32,4,12,2,2,8,4,4,4,CVM_WORKER_TRACE};

static CvmError view(void *ctx, const CvmWitness *v)
{
    size_t *steps;
    steps = ctx;
    assert(v->memory && v->rows == *steps && v->steps == *steps);
    assert(v->segments == limits.segments);
    if (*steps == 6) {
        assert(v->final_regs.pc.seg == 6 && v->final_regs.fp == 0);
        assert(v->trace[5].pc.off == 6);
        assert(cvm_size(v->memory,1) == 11);
        assert(!v->error && !v->panicked);
    } else assert(v->error == CVM_LIMIT);
    return CVM_OK;
}

static CvmError reject(void *ctx, const CvmWitness *v)
{
    (void)ctx;
    (void)v;
    return CVM_IDENTITY;
}

static void execute(CvmWorker *w)
{
    CvmRequest r;
    CvmReceipt out;
    CvmSlot state[2];
    Felt data = {{42,0,0,0}}, x;
    size_t i;
    memset(&r,0,sizeof r);
    r.args = &data;
    r.count = 1;
    r.gas = 11000;
    for (i = 0; i < 6; ++i) {
        r.steps = i;
        assert(cvm_execute_call(w,&r,&out) == CVM_LIMIT);
        assert(!out.gas_left && !out.panicked && !out.writes && !out.events);
        assert(!cvm_witness_export(w,view,&i));
        assert(cvm_result_word(w,0,&x) == CVM_OPERAND);
    }
    r.steps = 6;
    for (i = 0; i < 256; ++i) {
        data.limb[0] = i;
        assert(!cvm_execute_call(w,&r,&out) && !out.panicked);
        assert(out.gas_left == 1000 && out.steps == 6 && !out.syscalls);
        assert(!cvm_witness_export(w,view,&out.steps));
        assert(!cvm_result_word(w,0,&x) && x.limb[0] == i);
        assert(cvm_result_word(w,1,&x) == CVM_ADDRESS);
    }
    assert(cvm_witness_export(w,reject,NULL) == CVM_IDENTITY);
    cvm_worker_reset(w);
    assert(cvm_witness_export(w,view,&out.steps) == CVM_OPERAND);
    assert(cvm_result_word(w,0,&x) == CVM_OPERAND);
    r.gas = 9999;
    assert(cvm_execute_call(w,&r,&out) == CVM_OPERAND && !out.steps);
    r.gas = 10000;
    assert(!cvm_execute_call(w,&r,&out) && !out.gas_left);
    r.count = (size_t)-1;
    assert(cvm_execute_call(w,&r,&out) == CVM_LIMIT && !out.steps);
    assert(cvm_witness_export(w,view,&out.steps) == CVM_OPERAND);
    r.count = 1;
    data.limb[3] = (CvmWord)-1;
    assert(cvm_execute_call(w,&r,&out) == CVM_OPERAND);
    data.limb[3] = 0;
    memset(state,0,sizeof state);
    r.state = state;
    r.slots = 2;
    assert(cvm_execute_call(w,&r,&out) == CVM_OPERAND);
    state[0].key.limb[0] = 2;
    assert(cvm_execute_call(w,&r,&out) == CVM_OPERAND);
    state[1].key.limb[0] = 3;
    assert(!cvm_execute_call(w,&r,&out));
}

#ifdef FAIL_HEAP
static size_t calls, live, fault, allocations;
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

static CvmError lifecycle(void)
{
    CvmEngine *e = NULL;
    CvmClass *c = NULL;
    CvmWorker *w = NULL;
    CvmEntry entry;
    CvmHint h;
    CvmError rc;
    Felt code[7];
    size_t i;
    memset(&h,0,sizeof h);
    memset(code,0,sizeof code);
    memset(&entry,0,sizeof entry);
    for (i = 0; i < 7; ++i) code[i].limb[0] = program[i];
    entry.kind = CVM_EXTERNAL;
    rc = cvm_engine_create(1,0,&e);
    if (!rc) rc = cvm_class_compile(e,code,7,NULL,0,&entry,1,&c);
    if (!rc) rc = cvm_worker_create(c,1,&entry.selector,1,&limits,&w);
    if (!rc) {
        memset(code,0,sizeof code);
        memset(&entry,0,sizeof entry);
#ifdef FAIL_HEAP
        i = calls;
#endif
        execute(w);
#ifdef FAIL_HEAP
        assert(calls == i);
#endif
    }
    cvm_worker_destroy(w);
    cvm_class_destroy(c);
    cvm_engine_destroy(e);
    return rc;
}

#ifndef FAIL_HEAP
static void bad_inputs(void)
{
    CvmEngine *e;
    CvmClass *c;
    CvmWorker *w;
    CvmEntry entries[2];
    CvmHint h;
    CvmLimits l;
    CvmRequest r;
    CvmReceipt out;
    Felt code[8];
    size_t i;
    assert(cvm_abi_version() == 1);
    assert(cvm_engine_create(2,0,&e) == CVM_EXTENSION && !e);
    assert(cvm_engine_create(1,2,&e) == CVM_EXTENSION && !e);
    assert(!cvm_engine_create(1,1,&e));
    memset(entries,0,sizeof entries);
    memset(code,0,sizeof code);
    memset(&h,0,sizeof h);
    entries[0].kind = entries[1].kind = CVM_EXTERNAL;
    assert(cvm_class_compile(e,code,7,NULL,0,entries,2,&c) == CVM_IDENTITY && !c);
    h.kind = CVM_UNKNOWN;
    assert(cvm_class_compile(e,code,7,&h,1,entries,1,&c) == CVM_HINT && !c);
    entries[0].count = 13;
    assert(cvm_class_compile(e,code,7,NULL,0,entries,1,&c) == CVM_LIMIT && !c);
    entries[0].count = 0;
    /* Return a constant, even with zero gas after precharge. */
    code[0].limb[0] = program[2];
    for (i = 1; i < 7; ++i) code[i+1].limb[0] = program[i];
    memset(&r,0,sizeof r);
    r.steps = 6;
    r.gas = 10000;
    for (i = 0; i < 3; ++i) {
        code[1].limb[0] = i == 2 ? 10001 : 10000;
        code[4].limb[0] = i != 0;
        assert(!cvm_class_compile(e,code,8,NULL,0,entries,1,&c));
        l = limits;
        assert(cvm_worker_create(c,2,&entries[0].selector,1,&l,&w) == CVM_IDENTITY && !w);
        assert(cvm_worker_create(c,1,&entries[0].selector,3,&l,&w) == CVM_EXTENSION && !w);
        l.calldata = (size_t)-1;
        assert(cvm_worker_create(c,1,&entries[0].selector,1,&l,&w) == CVM_LIMIT && !w);
        assert(!cvm_worker_create(c,1,&entries[0].selector,2,&limits,&w));
        if (i == 2) {
            assert(cvm_execute_call(w,&r,&out) == CVM_HINT && !out.panicked && !out.gas_left);
        } else {
            assert(!cvm_execute_call(w,&r,&out) && out.panicked == (int)i);
            assert(out.gas_left == 10000);
        }
        cvm_worker_destroy(w);
        cvm_class_destroy(c);
    }
    cvm_engine_destroy(e);
}
#endif

int main(void)
{
#ifdef FAIL_HEAP
    CvmError rc;
    size_t failures;
    failures = 0;
    for (fault = 1; fault <= 100; ++fault) {
        calls = allocations = 0;
        rc = lifecycle();
        assert(!live);
        if (!rc) break;
        assert(rc == CVM_LIMIT);
        ++failures;
    }
    assert(failures >= 15 && fault <= 100);
    printf("engine: %lu forced allocation failures, zero warm heap calls\n",
           (CvmWord)failures);
#else
    assert(!lifecycle());
    bad_inputs();
    puts("engine: admission, exact prefixes, return bounds, retries and witness export passed");
#endif
    return 0;
}
