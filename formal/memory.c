/* Boundaries outside the small ITF projection. Test an actual indirect
 * ASSERT_EQ through a negative pointer in both CPU engines. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include "internal.h"
#include "temporary.h"
#include "runner.h"


#define REQUIRE(test) do { if (!(test)) { \
    fprintf(stderr,"memory.c:%d: %s\n",__LINE__,#test); exit(1); \
} } while (0)

static CvmAddr at(long seg, CvmWord off)
{
    CvmAddr a;
    a.seg = seg;
    a.off = off;
    return a;
}

static CvmValue ptr(long seg, CvmWord off)
{
    CvmValue x;
    x.kind = CVM_PTR;
    x.as.p = at(seg,off);
    return x;
}

static CvmValue felt(CvmWord n)
{
    CvmValue x = {CVM_FELT,{{{0,0,0,0}}}};
    x.as.f.limb[0] = n;
    return x;
}

static void expect(Cvm *v, long seg, size_t off, CvmValue x)
{
    CvmValue y;
    y = cvm_read(v,at(seg,off));
    REQUIRE(cvm_equal(&x,&y));
}

static CvmError sink(void *context, CvmWord key, const Felt *x)
{
    size_t *count;
    count = context;
    REQUIRE(key != 0 && x);
    ++*count;
    return CVM_OK;
}

static void run(Cvm *v, int fast)
{
    CvmAddr dst[4] = {{-2,1},{-3,1},{2,2},{-2,0}};
    CvmRegs r = {{0,0},1,1};
    CvmRange ranges[4];
    size_t n;
    cvm_reset(v);
    cvm_start(v,r);
    REQUIRE(!cvm_write(v,at(1,0),ptr(-1,0)));
    REQUIRE(!cvm_write(v,at(-1,0),felt(17)));
    REQUIRE(!cvm_run(v,1,NULL,NULL,&n,fast) && n == 1);
    expect(v,1,1,felt(17));
    REQUIRE(!cvm_write(v,at(-4,1),felt(17))); /* converges on (2,4) */
    REQUIRE(!cvm_write(v,at(-2,2),ptr(-3,0)));
    REQUIRE(!cvm_write(v,at(2,5),ptr(2,2)));
    REQUIRE(!cvm_write(v,at(0,1),ptr(-4,7))); /* beyond allocated cells */
    REQUIRE(cvm_ranges(v,NULL,ranges,4) == CVM_ADDRESS);
    n = 0;
    REQUIRE(cvm_relocate_memory(v,ranges,4,sink,&n) == CVM_ADDRESS && !n);
    REQUIRE(!cvm_temp_finish(v,dst,4));
    expect(v,0,1,ptr(2,10));
    expect(v,1,0,ptr(2,4));
    expect(v,2,4,felt(17));
    expect(v,2,5,ptr(2,2));
    REQUIRE(!cvm_size(v,-1) && !cvm_read(v,at(-2,2)).kind);
    REQUIRE(cvm_write(v,at(-1,0),felt(17)) == CVM_ADDRESS);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_OPERAND);
    REQUIRE(!cvm_ranges(v,NULL,ranges,4));
    REQUIRE(!cvm_relocate_memory(v,ranges,4,sink,&n) && n == 6);
}

/* Unhinted, untraced cvm_run reaches cvm_append directly. Include an
 * entry in the middle of a span, pointer feedback, a hole and a conflict. */
static void direct_copies(CvmWord word, size_t width)
{
    Felt code[24] = {{{0,0,0,0}}};
    size_t caps[2] = {24,12};
    Cvm *a, *b;
    CvmProgram *p;
    CvmRegs initial = {{0,0},2,1}, r, t;
    CvmValue x, y;
    CvmError err;
    size_t i, j, k, n, m;
    for (i = 0; i < 24; ++i) code[i].limb[0] = i%width ? 31 : word;
    p = cvm_program(code,24);
    a = cvm_new(p,caps,2,0);
    b = cvm_new(p,caps,2,0);
    REQUIRE(p && a && b);
    for (i = 0; i < 5; ++i) for (j = 0; j <= 13; ++j) {
        cvm_reset(a);
        cvm_reset(b);
        initial.pc.off = i == 1 ? 3*width : 0;
        initial.ap = i == 2 ? 4 : 2;
        cvm_start(a,initial);
        cvm_start(b,initial);
        for (k = 0; k < 2; ++k) {
            x = k ? ptr(1,22) : felt(8);
            if (i == 3 && !k) continue;
            REQUIRE(!cvm_write(a,at(1,k),x) && !cvm_write(b,at(1,k),x));
        }
        if (i == 4) {
            REQUIRE(!cvm_write(a,at(1,7),felt(37)));
            REQUIRE(!cvm_write(b,at(1,7),felt(37)));
        }
        err = cvm_run(a,j,NULL,NULL,&n,0);
        REQUIRE(cvm_run(b,j,NULL,NULL,&m,1) == err && n == m);
        r = cvm_regs(a);
        t = cvm_regs(b);
        REQUIRE(SAME(r.pc,t.pc) && r.fp == t.fp && r.ap == t.ap);
        REQUIRE(cvm_size(a,1) == cvm_size(b,1));
        for (k = 0; k < caps[1]; ++k) {
            x = cvm_read(a,at(1,k));
            y = cvm_read(b,at(1,k));
            REQUIRE(cvm_equal(&x,&y));
        }
    }
    cvm_free(a);
    cvm_free(b);
    cvm_program_free(p);
}

int main(void)
{
    const size_t caps[] = {2,8,8,4}, tmp[] = {3,3,3,3}, huge[] = {ULONG_MAX};
    Felt code = {{0x480280007fff8000UL,0,0,0}};
    CvmAddr dst[4] = {{2,0},{2,1},{2,2},{2,3}};
    CvmProgram *p;
    Cvm *v;
    direct_copies(0x48127fff7fff8000UL,1);
    direct_copies(0x480a7fff7fff8000UL,1);
    direct_copies(0x480680017fff8000UL,2);
    p = cvm_program(&code,1);
    v = cvm_new(p,caps,4,0);
    REQUIRE(p && v && !cvm_bind(v,3,CVM_RANGE128));
    REQUIRE(cvm_temp_reserve(v,huge,1) == CVM_LIMIT);
    REQUIRE(!cvm_temp_reserve(v,tmp,4));
    REQUIRE(cvm_temp_reserve(v,tmp,4) == CVM_OPERAND);
    REQUIRE(cvm_write(v,at(LONG_MIN,0),felt(1)) == CVM_ADDRESS);
    REQUIRE(cvm_write(v,at(-1,3),felt(1)) == CVM_LIMIT);
    REQUIRE(!cvm_write(v,at(-1,0),felt(1)));
    REQUIRE(!cvm_write(v,at(-2,0),felt(2)));
    REQUIRE(!cvm_write(v,at(-4,2),felt(3)));
    REQUIRE(!cvm_write(v,at(1,0),ptr(-2,0)));
    REQUIRE(!cvm_write(v,at(2,0),felt(9)));
    REQUIRE(cvm_temp_finish(v,dst,3) == CVM_OPERAND);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_CONFLICT);
    REQUIRE(cvm_size(v,2) == 1 && !cvm_read(v,at(2,5)).kind);
    expect(v,1,0,ptr(-2,0));
    expect(v,-4,2,felt(3));
    dst[0] = at(-2,0);
    dst[1] = at(-1,0);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_ADDRESS);
    dst[1] = at(LONG_MIN,0);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_ADDRESS);
    dst[1] = at(3,0);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_BUILTIN);
    dst[1] = at(2,8);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_LIMIT);
    dst[1] = at(2,ULONG_MAX);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_ADDRESS);
    dst[0] = at(-2,ULONG_MAX);
    dst[1] = at(2,1);
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_ADDRESS);
    dst[0] = at(2,2);
    REQUIRE(!cvm_write(v,at(-1,1),ptr(-2,ULONG_MAX)));
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_ADDRESS);
    REQUIRE(cvm_size(v,2) == 1 && !cvm_read(v,at(2,1)).kind);
    cvm_reset(v);
    REQUIRE(!cvm_write(v,at(1,0),ptr(-5,0)));
    REQUIRE(cvm_temp_finish(v,dst,4) == CVM_ADDRESS);
    run(v,0);
    run(v,1);
    cvm_free(v);
    cvm_program_free(p);
    puts("temporary segments: indirect execution, aliases, rule errors, rollback and export passed");
    return 0;
}
