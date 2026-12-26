/* Source-level connection between prefix selection and the fill loop.
 * A repeated supported ASSERT_EQ copy, two arbitrary old stack cells,
 * up to six fresh destinations. FP and its displacement are independent.
 * The expected prefix uses mathematical addressing and a separate snapshot. */
#include <assert.h>
#include "specialize.h"

extern unsigned long nondet_word(void);
extern long nondet_long(void);
extern short nondet_short(void);
extern _Bool nondet_bool(void);

static CvmValue input(int immediate)
{
    CvmValue x = {0};
    if (immediate || nondet_bool()) {
        x.kind = CVM_FELT;
        x.as.f.limb[0] = nondet_word();
        x.as.f.limb[1] = nondet_word();
        x.as.f.limb[2] = nondet_word();
        x.as.f.limb[3] = nondet_word();
    } else if (nondet_bool()) {
        x.kind = CVM_PTR;
        x.as.p.seg = nondet_long();
        x.as.p.off = nondet_word();
    }
    return x;
}

static int equal(CvmValue a, CvmValue b)
{
    if (a.kind != b.kind) return 0;
    if (!a.kind) return 1;
    if (a.kind == CVM_PTR) return SAME(a.as.p,b.as.p);
    return a.as.f.limb[0] == b.as.f.limb[0] && a.as.f.limb[1] == b.as.f.limb[1]
        && a.as.f.limb[2] == b.as.f.limb[2] && a.as.f.limb[3] == b.as.f.limb[3];
}

int main(void)
{
    Cvm v = {0};
    CvmProgram program = {0};
    CvmInsn d = {0};
    Segment stack[2] = {{0}};
    CvmValue image[12] = {{0}}, slots[8] = {{0}}, before[2], empty = {0}, wanted = {0};
    size_t i, fp, n, room, used, width, got, expected;
    __int128_t src;

    fp = nondet_word();
    n = 1 + nondet_word()%6;
    room = nondet_word()%7;
    d.op0_fp = 1; d.op0 = -1; d.ap = 2; d.opcode = 4;
    d.source = nondet_bool() ? 1 : nondet_bool() ? 2 : 4;
    d.op1 = d.source == 1 ? 1 : d.source == 2 ? nondet_short() : -1;
    assert(cvm_supported(&d));
    width = d.source == 1 ? 2 : 1;
    image[1] = input(1);
    for (i = 1; i < 6; ++i) image[2*i+1] = image[1];
    for (i = 0; i < 2; ++i) slots[i] = before[i] = input(0);
    used = slots[1].kind ? 2 : !!slots[0].kind;
    v.program = &program;
    program.image = image;
    program.count = 12;
    v.r.ap = 2;
    v.r.fp = fp;
    v.assigned_only = nondet_bool();
    v.count = 2;
    v.segments = stack;
    stack[1].data = slots;
    stack[1].cap = 2+room;
    stack[1].used = used;

    src = d.source == 4 ? 1 : (__int128_t)fp + d.op1;
    if (d.source == 1) wanted = image[1];
    else if (src >= 0 && src < 2) wanted = before[(size_t)src];
    expected = room < n ? room : n;
    if (v.assigned_only || fp < 1 || fp > 2 || !before[fp-1].kind || !wanted.kind)
        expected = 0;

    got = cvm_append(&v,&d,n);
    assert(got == expected);
    assert(v.r.ap == 2+expected && v.r.fp == fp);
    assert(!v.r.pc.seg && v.r.pc.off == expected*width);
    assert(stack[1].used == (expected ? 2+expected : used));
    assert(equal(slots[0],before[0]) && equal(slots[1],before[1]));
    for (i = 0; i < 6; ++i)
        assert(equal(slots[2+i],i < expected ? wanted : empty));
    return 0;
}
