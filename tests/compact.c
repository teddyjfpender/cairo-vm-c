/* Boundary cases for the compact worker. paths.c compares all of its
 * stack cells, verdict and registers with the reference on partial runs. */
#include <assert.h>
#include <stdio.h>
#include "compact.h"

static void cells(void)
{
    const Felt zero = {{0,0,0,0}};
    const size_t caps[] = {4,8,2}, too_big[] = {1,(size_t)-1/32,1};
    const size_t empty[] = {1,0};
    CvmProgram *p;
    CvmCompact *m;
    CvmValue x = {CVM_FELT, {{{0,0,0,0}}}}, y;
    CvmAddr a = {0,0};

    p = cvm_program(&zero,1);
    assert(p);
    assert(!cvm_compact_new(p,empty,1));
    assert(!cvm_compact_new(p,too_big,3));
    assert(!cvm_compact_new(p,caps,(size_t)-1));
    m = cvm_compact_new(p,empty,2);
    assert(m && cvm_compact_write(m,a,x) == CVM_OK);
    a.off = 1;
    assert(cvm_compact_write(m,a,x) == CVM_LIMIT);
    cvm_compact_free(m);

    m = cvm_compact_new(p,caps,3);
    assert(m);
    a.off = 3;
    assert(!cvm_compact_write(m,a,x));
    assert(cvm_compact_size(m,0) == 4);
    assert(cvm_compact_read(m,a).kind == CVM_FELT);
    a.off = 1;
    assert(cvm_compact_read(m,a).kind == CVM_EMPTY);
    a.off = 0;
    x.as.f.limb[0] = 1;
    assert(cvm_compact_write(m,a,x) == CVM_CONFLICT);
    a.seg = 1;
    x.as.f.limb[3] = 0x0800000000000011UL;
    assert(cvm_compact_write(m,a,x) == CVM_OPERAND);
    x.as.f.limb[0] = 0;
    assert(!cvm_compact_write(m,a,x));
    assert(!cvm_compact_write(m,a,x));
    y = cvm_compact_read(m,a);
    assert(y.kind == CVM_FELT && y.as.f.limb[3] == x.as.f.limb[3]);
    x.kind = CVM_PTR;
    x.as.p.seg = LONG_MIN;
    x.as.p.off = ULONG_MAX;
    assert(cvm_compact_write(m,a,x) == CVM_CONFLICT);
    a.off = 7;
    assert(!cvm_compact_write(m,a,x));
    y = cvm_compact_read(m,a);
    assert(y.kind == CVM_PTR && y.as.p.seg == LONG_MIN && y.as.p.off == ULONG_MAX);
    a.off = 6;
    assert(cvm_compact_read(m,a).kind == CVM_EMPTY);
    a.seg = -1;
    assert(cvm_compact_write(m,a,x) == CVM_ADDRESS);
    cvm_compact_assigned_only(m,1);
    cvm_compact_reset(m);
    assert(cvm_compact_size(m,0) == 1 && !cvm_compact_size(m,1));
    a.seg = 1;
    assert(cvm_compact_write(m,a,x) == CVM_MISSING);
    cvm_compact_assigned_only(m,0);
    assert(!cvm_compact_write(m,a,x));
    a.off = 0;
    assert(cvm_compact_read(m,a).kind == CVM_EMPTY);
    cvm_compact_free(m);
    cvm_program_free(p);
}

static int same(CvmRegs a, CvmRegs b)
{
    return a.pc.off == b.pc.off && a.pc.seg == b.pc.seg && a.ap == b.ap && a.fp == b.fp;
}

/* Compare every budget and stop, including stops inside immediates.
 * Cross a 64-bit carry, field reductions and a fetch past the program.
 * One capacity cut falls inside a product chain. */
static void spans(void)
{
    Felt image[36] = {{{0,0,0,0}}};
    const CvmRegs start = {{0,0},2,2};
    CvmRegs left[26], right[26];
    CvmAddr at = {1,0}, stop = {0,0};
    CvmValue seed = {CVM_FELT, {{{0,0,0,0}}}}, x, y;
    CvmProgram *p;
    Cvm *a;
    CvmCompact *b;
    size_t i, budget, m, n, caps[2] = {36,17};
    CvmError e;
    for (i = 0; i < 6; ++i) {
        image[2*i].limb[0] = 0x482480017fff8000UL;
        image[2*i+1].limb[0] = 1;
        image[12+i].limb[0] = 0x48307ffe7fff8000UL;
        image[18+i].limb[0] = 0x48507ffe7fff8000UL;
        image[24+2*i].limb[0] = 0x484480017fff8000UL;
        image[25+2*i].limb[3] = 0x0800000000000011UL;
    }
    p = cvm_program(image,36);
    assert(p);
    for (; caps[1] <= 27; caps[1] += 10) {
        a = cvm_new(p,caps,2,0);
        b = cvm_compact_new(p,caps,2);
        assert(a && b);
        cvm_require_v4(a,1);
        cvm_compact_require_v4(b,1);
        for (budget = 0; budget <= 26; ++budget) for (stop.off = 0; stop.off <= 37; ++stop.off) {
            cvm_reset(a);
            cvm_compact_reset(b);
            cvm_start(a,start);
            cvm_compact_start(b,start);
            for (at.off = 0; at.off < 2; ++at.off) {
                seed.as.f.limb[0] = at.off ? ULONG_MAX-2 : 7;
                assert(!cvm_write(a,at,seed));
                assert(!cvm_compact_write(b,at,seed));
            }
            e = cvm_run(a,budget,&stop,left,&m,0);
            if (budget == 26 && stop.off == 37) {
                if (caps[1] == 17) assert(m == 15 && e == CVM_LIMIT);
                else assert(m == 24 && e == CVM_MISSING);
            }
            assert(e == cvm_compact_run(b,budget,&stop,right,&n,1));
            assert(m == n && same(cvm_regs(a),cvm_compact_regs(b)));
            for (i = 0; i < m; ++i) assert(same(left[i],right[i]));
            assert(cvm_size(a,1) == cvm_compact_size(b,1));
            for (at.off = 0; at.off < cvm_size(a,1); ++at.off) {
                x = cvm_read(a,at);
                y = cvm_compact_read(b,at);
                assert(x.kind == CVM_FELT && y.kind == CVM_FELT);
                for (i = 0; i < 4; ++i) assert(x.as.f.limb[i] == y.as.f.limb[i]);
            }
        }
        cvm_compact_free(b);
        cvm_free(a);
    }
    cvm_program_free(p);
}

int main(void)
{
    cells();
    spans();
    puts("compact cells preserve holes, canonical numbers and full host64 pointers");
    return 0;
}
