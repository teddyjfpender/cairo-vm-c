/* The entire Memory.qnt image and value domain, not just sampled traces.
 * Link to the real Store implementation and exercise finish including
 * flattening, permanent pointer preflight, mutation and reverse undo. */
#include <assert.h>
#include "internal.h"
#include "../../src/temporary.c"

extern unsigned nondet_uint(void);
extern _Bool nondet_bool(void);

static CvmAddr address(int i)
{
    CvmAddr a;
    a.seg = i < 4 ? 2 : i < 6 ? -1 : -2;
    a.off = i < 4 ? i : i < 6 ? i-4 : i-6;
    return a;
}

static CvmValue item(int x)
{
    CvmValue v = {0};
    if (x >= 10) {
        v.kind = CVM_PTR;
        v.as.p = address(x-10);
    } else if (x >= 0) {
        v.kind = CVM_FELT;
        v.as.f.limb[0] = x;
    }
    return v;
}

static int dest(int i, int a, int b)
{
    return i < 4 ? i : i < 6 ? a+i-4 : b+i-6;
}

static int matches(CvmValue v, int x)
{
    if (x == -1) return v.kind == CVM_EMPTY;
    if (x < 10)
        return v.kind == CVM_FELT && v.as.f.limb[0] == x &&
            !v.as.f.limb[1] && !v.as.f.limb[2] && !v.as.f.limb[3];
    return v.kind == CVM_PTR && v.as.p.seg == address(x-10).seg &&
        v.as.p.off == address(x-10).off;
}

int main(void)
{
    Cvm v = {0};
    CvmProgram p = {0};
    Temps t = {0};
    Segment seg[3] = {{0}}, tmp[2] = {{0}};
    CvmAddr flat[2], dst[2];
    CvmValue perm[4], t0[2], t1[2];
    CvmUndo undo[4];
    int src[8], out[4] = {-1,-1,-1,-1}, i, j, x, end = 0, ok = 1;
    CvmError rc;
    int a = BASE_A, b = BASE_B;
    v.program = &p;
    p.count = seg[0].cap = seg[0].used = 1;
    v.count = 3;
    v.segments = seg;
    seg[2].data = perm;
    seg[2].cap = 4;
    t.count = v.temp_count = 2;
    t.flat = flat;
    t.rows = tmp;
    t.undo = undo;
    v.temps = &t;
    tmp[0].data = t0;
    tmp[1].data = t1;
    tmp[0].cap = tmp[1].cap = 2;
    dst[0] = address(a);
    dst[1] = address(b);
    /* Also cover both possible two-node chain directions, retaining
     * exactly the same mathematical flattened rules. */
    if (a >= b && nondet_bool()) {
        dst[0].seg = -2; dst[0].off = a-b;
    } else if (b >= a && nondet_bool()) {
        dst[1].seg = -1; dst[1].off = b-a;
    }
    for (i = 0; i < 8; ++i) {
        unsigned choice = nondet_uint();
        __CPROVER_assume(choice < 11);
        src[i] = x = choice < 3 ? (int)choice-1 : (int)choice+7;
        if (i < 4) {
            perm[i] = item(x);
            if (x >= 0) seg[2].used = i+1;
        } else if (i < 6) {
            t0[i-4] = item(x);
            if (x >= 0) tmp[0].used = i-3;
        } else {
            t1[i-6] = item(x);
            if (x >= 0) tmp[1].used = i-5;
        }
        /* Declarative compatibility of the original translated pairs.
         * Any two occupied values at one destination must agree. */
        if (x == -1) continue;
        j = dest(i,a,b);
        if (x >= 10) x = 10+dest(x-10,a,b);
        if (out[j] != -1 && out[j] != x) ok = 0;
        out[j] = x;
    }
    rc = cvm_temp_finish(&v,dst,2);
    assert(rc == (ok ? CVM_OK : CVM_CONFLICT));
    assert(v.temp_count == (ok ? 0 : 2));
    for (i = 0; i < 4; ++i) {
        x = ok ? out[i] : src[i];
        assert(matches(perm[i],x));
        if (x != -1) end = i+1;
    }
    assert(seg[2].used == end && !seg[1].used && seg[0].used == 1);
    if (!ok) {
        assert(matches(t0[0],src[4]) && matches(t0[1],src[5]));
        assert(matches(t1[0],src[6]) && matches(t1[1],src[7]));
        assert(tmp[0].used == (src[5] >= 0 ? 2 : src[4] >= 0));
        assert(tmp[1].used == (src[7] >= 0 ? 2 : src[6] >= 0));
    }
    return 0;
}
