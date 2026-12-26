/* Two reserved rows, with arbitrary signed target segments and LP64
 * offsets, extents, target capacities and pointer values. The independent
 * specification takes at most two hops. Do not assume distinct targets. */
#include <assert.h>
#include "internal.h"
#include "../../src/temporary.c"

extern long nondet_long(void);
extern unsigned long nondet_word(void);
extern _Bool nondet_bool(void);

static int path(CvmAddr from, CvmAddr other, long sibling, CvmAddr *answer)
{
    /* Only the other negative row can lead to a second hop. */
    if (from.seg == sibling) {
        if (other.off > ULONG_MAX-from.off) return 0;
        from.seg = other.seg;
        from.off += other.off;
    }
    if (from.seg != 1 && from.seg != 2) return 0;
    *answer = from;
    return 1;
}

static int fits(CvmAddr a, size_t size, const Segment *seg)
{
    if (!size) return 1;
    return size <= seg[a.seg].cap && a.off <= seg[a.seg].cap-size;
}

int main(void)
{
    Cvm v = {0};
    Temps t = {0};
    Segment tmp[2] = {{0}}, seg[3] = {{0}};
    CvmAddr dst[2], flat[2], left, right, base, p, raw;
    int valid;
    CvmError rc;
    dst[0].seg = nondet_long(); dst[0].off = nondet_word();
    dst[1].seg = nondet_long(); dst[1].off = nondet_word();
    tmp[0].used = nondet_word(); tmp[1].used = nondet_word();
    seg[1].cap = nondet_word(); seg[2].cap = nondet_word();
    seg[2].builtin = nondet_bool() ? CVM_RANGE128 : CVM_NONE;
    seg[2].arena_info = nondet_bool();
    v.temps = &t; v.temp_count = t.count = 2;
    v.segments = seg; v.count = 3;
    t.flat = flat; t.rows = tmp;

    valid = path(dst[0],dst[1],-2,&left) && path(dst[1],dst[0],-1,&right)
        && ((left.seg == 1 && right.seg == 1) || (!seg[2].builtin && !seg[2].arena_info))
        && fits(left,tmp[0].used,seg) && fits(right,tmp[1].used,seg);
    rc = flatten(&v,dst,2);
    assert((rc == CVM_OK) == valid);
    if (valid) {
        assert(SAME(left,flat[0]) && SAME(right,flat[1]));
        p.seg = nondet_long(); p.off = nondet_word();
        raw = p;
        rc = resolve(&v,&p);
        if (raw.seg >= 0) assert(rc == CVM_OK && SAME(p,raw));
        else if (raw.seg < -2) assert(rc == CVM_ADDRESS);
        else {
            base = raw.seg == -1 ? left : right;
            if (base.off > ULONG_MAX-raw.off) assert(rc == CVM_ADDRESS);
            else assert(rc == CVM_OK && p.seg == base.seg && p.off == base.off+raw.off);
        }
    }
    return 0;
}
