/* Verify the public write, check and read functions with actual canonical
 * field validation and range builtins. Offsets, segments, proposed tags
 * and payloads are symbolic. The program has one word and one suffix slot. */
#include <assert.h>
#include "internal.h"
#include "../../src/temporary.c"

extern unsigned long nondet_word(void);
extern long nondet_long(void);
extern int nondet_int(void);
extern _Bool nondet_bool(void);

static int canonical(Felt x)
{
    /* x < 2^251 + 17*2^192 + 1 */
    unsigned long t = (1UL << 59) + 17;
    if (x.limb[3] != t) return x.limb[3] < t;
    return x.limb[0] == 0 && x.limb[1] == 0 && x.limb[2] == 0;
}

static CvmValue proposal(int stored)
{
    CvmValue x = {0};
    x.kind = nondet_int();
    if (stored) __CPROVER_assume(x.kind >= 0 && x.kind <= CVM_PTR);
    if (x.kind == CVM_PTR) {
        x.as.p.seg = nondet_long();
        x.as.p.off = nondet_word();
    } else if (x.kind == CVM_FELT) {
        x.as.f.limb[0] = nondet_word();
        x.as.f.limb[1] = nondet_word();
        x.as.f.limb[2] = nondet_word();
        x.as.f.limb[3] = nondet_word();
        if (stored) __CPROVER_assume(canonical(x.as.f));
    }
    return x;
}

static int same(CvmValue x, CvmValue y)
{
    if (x.kind != y.kind) return 0;
    if (!x.kind) return 1;
    if (x.kind == CVM_PTR)
        return x.as.p.seg == y.as.p.seg && x.as.p.off == y.as.p.off;
    return x.as.f.limb[0] == y.as.f.limb[0] && x.as.f.limb[1] == y.as.f.limb[1]
        && x.as.f.limb[2] == y.as.f.limb[2] && x.as.f.limb[3] == y.as.f.limb[3];
}

static CvmError expected(CvmAddr a, CvmValue old, CvmValue x, CvmBuiltin builtin, int locked)
{
    if (a.seg < -1 || a.seg >= 3) return CVM_ADDRESS;
    if (locked && !old.kind) return CVM_MISSING;
    if (a.off >= (a.seg == 0 ? 2 : 1)) return CVM_LIMIT;
    if (x.kind != CVM_PTR && (x.kind != CVM_FELT || !canonical(x.as.f))) return CVM_OPERAND;
    if (builtin == CVM_RANGE128 || builtin == CVM_RANGE96) {
        if (x.kind != CVM_FELT || x.as.f.limb[3] || x.as.f.limb[2]) return CVM_BUILTIN;
        if (builtin == CVM_RANGE96 && x.as.f.limb[1] >= 1UL << 32) return CVM_BUILTIN;
    }
    if (old.kind && !same(old,x)) return CVM_CONFLICT;
    return CVM_OK;
}

int main(void)
{
    Cvm v = {0};
    CvmProgram p = {0};
    Temps t = {0};
    Segment seg[4] = {{0}};
    CvmValue cell[4] = {{0}}, old = {0}, x, assigned, image = {0};
#if STORE_SEGMENT == 4
    CvmAddr a = {nondet_long(),nondet_word()};
    __CPROVER_assume(a.seg < -1 || a.seg >= 3);
#else
    CvmAddr a = {STORE_SEGMENT,nondet_word()};
#endif
    CvmBuiltin kind = nondet_int();
    CvmError result;
    int locked = nondet_bool();
    int index = a.seg == -1 ? 3 : a.seg == 1 ? 1 : a.seg == 2 ? 2 : 0;
    int i;
    CvmValue saved[4], code;
    __CPROVER_assume(kind >= CVM_NONE && kind <= CVM_MUL_MOD);

    image.kind = CVM_FELT;
    image.as.f.limb[0] = nondet_word();
    code = image;
    v.segments = seg;
    v.count = 3;
    v.program = &p;
    p.count = 1;
    p.image = &image;
    v.assigned_only = locked;
    v.temps = &t;
    v.temp_count = t.count = 1;
    t.rows = seg+3;
    for (i = 0; i < 4; ++i) {
        saved[i] = cell[i] = proposal(1);
        seg[i].data = cell+i;
        seg[i].cap = 1 + (i == 0);
        seg[i].used = !!cell[i].kind + (i == 0);
    }
    seg[2].builtin = kind;
    assigned = cell[index];
    if (a.seg == 0 && a.off == 0) old = image;
    else if ((a.seg == 0 && a.off == 1) ||
             ((a.seg == -1 || a.seg == 1 || a.seg == 2) && !a.off)) old = assigned;
    x = proposal(0);
    result = expected(a, old, x, a.seg == 2 ? kind : CVM_NONE, locked);
    assert(same(cvm_read(&v,a),old));
    assert(cvm_check(&v,a,&x) == result);
    assert(same(cvm_read(&v,a),old));
    assert(cvm_write(&v,a,x) == result);
    assert(same(cvm_read(&v,a),result == CVM_OK ? x : old));
    assert(same(image,code));
    for (i = 0; i < 4; ++i) {
        CvmValue want = i == index && result == CVM_OK && !old.kind ? x : saved[i];
        assert(same(cell[i],want));
        assert(seg[i].used == !!want.kind + (i == 0));
    }
    return 0;
}
