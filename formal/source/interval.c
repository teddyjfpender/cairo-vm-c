/* Check the segment interval independently of the relocation write loop.
 * One arbitrary pointer or hole per segment including the program suffix.
 * Negative pointers may be invalid or overflow. Old cells stay untouched
 * by preflight. New resolved pointers may fill any previously empty slot. */
#include <assert.h>
#include "internal.h"
#include "../../src/temporary.c"

extern long nondet_long(void);
extern unsigned long nondet_word(void);
extern _Bool nondet_bool(void);

int main(void)
{
    Cvm v = {0};
    CvmProgram p = {0};
    Temps t = {0};
    Segment seg[4] = {{0}};
    CvmValue cells[4] = {{0}}, before[4], after[4];
    CvmAddr base = {2,nondet_word()};
    PointerSpan span = {4,0};
    size_t i, lo = 4, hi = 0;
    int valid = 1;
    CvmError rc;
    v.count = 4;
    v.program = &p;
    p.count = 1;
    v.temps = &t;
    t.flat = &base;
    v.temp_count = t.count = 1;
    v.segments = seg;
    for (i = 0; i < 4; ++i) {
        seg[i].data = cells+i;
        seg[i].cap = seg[i].used = 1 + !i;
        if (nondet_bool()) {
            cells[i].kind = CVM_PTR;
            cells[i].as.p.seg = nondet_long();
            cells[i].as.p.off = nondet_word();
        }
        before[i] = after[i] = cells[i];
        if (cells[i].kind && cells[i].as.p.seg < 0) {
            if (lo == 4) lo = i;
            hi = i+1;
            if (cells[i].as.p.seg != -1 || base.off > ULONG_MAX-cells[i].as.p.off)
                valid = 0;
            else {
                after[i].as.p.seg = 2;
                after[i].as.p.off += base.off;
            }
        }
    }
    rc = pointers(&v,0,4,&span);
    assert(rc == (valid ? CVM_OK : CVM_ADDRESS));
    for (i = 0; i < 4; ++i) {
        assert(cells[i].kind == before[i].kind);
        if (cells[i].kind) assert(SAME(cells[i].as.p,before[i].as.p));
    }
    if (!valid) return 0;
    assert(span.begin == lo && span.end == hi);
    for (i = 1; i < 4; ++i) {
        if (cells[i].kind || !nondet_bool()) continue;
        cells[i].kind = CVM_PTR;
        cells[i].as.p.seg = 2;
        cells[i].as.p.off = nondet_word();
        after[i] = cells[i];
    }
    if (span.begin < span.end) rc = pointers(&v,span.begin,span.end,NULL);
    assert(rc == CVM_OK);
    for (i = 0; i < 4; ++i) {
        assert(cells[i].kind == after[i].kind);
        if (cells[i].kind) assert(SAME(cells[i].as.p,after[i].as.p));
    }
    return 0;
}
