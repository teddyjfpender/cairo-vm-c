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

int main(void)
{
    cells();
    puts("compact cells preserve holes, canonical numbers and full host64 pointers");
    return 0;
}
