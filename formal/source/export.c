/* Compare the streaming exporter to a flat logical image. Two program
 * words, two optional program suffix cells, two optional stack cells and
 * an empty segment. Arbitrary LP64 widths, offsets and pointer segments.
 * Use wider sums for the specification, including one-past-end pointers. */
#include <assert.h>
#include "internal.h"
#include "runner.h"

typedef __uint128_t Wide;
extern CvmWord nondet_word(void);
extern long nondet_long(void);
extern _Bool nondet_bool(void);

/* Checking one arbitrary output position avoids dynamic arrays of felts
 * in the solver. The count and first error are checked for every run. */
typedef struct {
    size_t rank, fail, count, seen;
    CvmWord key;
    Felt value;
    CvmError status;
} Stream;

static CvmError observe(void *ctx, CvmWord key, const Felt *value)
{
    Stream *s = ctx;
    assert(s->seen < s->count);
    if (s->seen == s->rank) {
        assert(key == s->key);
        assert(value->limb[0] == s->value.limb[0]);
        assert(value->limb[1] == s->value.limb[1]);
        assert(value->limb[2] == s->value.limb[2]);
        assert(value->limb[3] == s->value.limb[3]);
    }
    return s->seen++ == s->fail ? CVM_HINT : CVM_OK;
}

static CvmValue cell(int code)
{
    CvmValue v = {0};
    if (code || nondet_bool()) {
        /* Include every canonical felt, even values using all four limbs. */
        v.kind = CVM_FELT;
        v.as.f.limb[0] = nondet_word();
        v.as.f.limb[1] = nondet_word();
        v.as.f.limb[2] = nondet_word();
        v.as.f.limb[3] = nondet_word();
    } else if (nondet_bool()) {
        v.kind = CVM_PTR;
        v.as.p.seg = nondet_long();
        v.as.p.off = nondet_word();
    }
    return v;
}

static Wide pointer(CvmAddr a, Wide stack, Wide end)
{
    if (a.seg < 0 || a.seg > 2) return (Wide)ULONG_MAX+1;
    return (a.seg == 0 ? 1 : a.seg == 1 ? stack : end) + a.off;
}

/* Layout.cell requires an offset below its segment width. Layout.pointer and the
 * register projection only require a present segment and a host sum. */
static void addresses(const CvmRange *r, const size_t *sizes, Wide stack, Wide end)
{
    CvmRegs regs = {{nondet_long(),nondet_word()},nondet_word(),nondet_word()};
    CvmAbsolute out = {0};
    CvmWord key = 0;
    CvmError rc;
    Wide pc = pointer(regs.pc,stack,end);
    Wide ap = stack + regs.ap, fp = stack + regs.fp;
    int inside = regs.pc.seg >= 0 && regs.pc.seg < 3 && regs.pc.off < sizes[regs.pc.seg];
    rc = cvm_relocate_cell(r,3,regs.pc,&key);
    assert(rc == (inside ? CVM_OK : CVM_ADDRESS));
    if (inside) assert(key == pc);
    rc = cvm_relocate_regs(r,3,regs,&out);
    if (pc <= ULONG_MAX && ap <= ULONG_MAX && fp <= ULONG_MAX) {
        assert(rc == CVM_OK && out.pc == pc && out.ap == ap && out.fp == fp);
    } else {
        assert(rc == CVM_ADDRESS);
        assert(out.pc == 0 && out.ap == 0 && out.fp == 0);
    }
}

static void expect(Stream *s, CvmValue v, Wide key, Wide stack, Wide end)
{
    Wide x;
    Felt f = {{0}};
    if (!v.kind || s->status) return;
    if (v.kind == CVM_PTR) {
        x = pointer(v.as.p,stack,end);
        if (x > ULONG_MAX) {
            s->status = CVM_ADDRESS;
            return;
        }
        f.limb[0] = (CvmWord)x;
    } else f = v.as.f;
    if (s->count == s->rank) {
        s->key = (CvmWord)key;
        s->value = f;
    }
    if (s->count++ == s->fail) s->status = CVM_HINT;
}

int main(void)
{
    Cvm v = {0};
    CvmProgram p = {0};
    Segment seg[3] = {{0}};
    CvmValue code[2], suffix[2], data[2];
    CvmRange r[3];
    Stream s = {0};
    size_t sizes[3], i;
    int custom = nondet_bool(), valid;
    Wide stack, end;
    CvmError rc;
    for (i = 0; i < 2; ++i) {
        code[i] = cell(1);
        suffix[i] = cell(0);
        data[i] = cell(0);
    }
    p.image = code;
    p.count = 2;
    v.program = &p;
    v.count = 3;
    v.segments = seg;
    v.temp_count = nondet_bool();
    seg[0].cap = 4;
    seg[0].data = suffix;
    seg[0].used = 2 + (suffix[1].kind ? 2 : !!suffix[0].kind);
    seg[1].cap = 2;
    seg[1].data = data;
    seg[1].used = data[1].kind ? 2 : !!data[0].kind;
    for (i = 0; i < 3; ++i) sizes[i] = custom ? nondet_word() : seg[i].used;
    stack = (Wide)1 + sizes[0];
    end = stack + sizes[1];
    valid = !v.temp_count && sizes[0] >= seg[0].used && sizes[1] >= seg[1].used
        && end + sizes[2] <= ULONG_MAX;
    rc = cvm_ranges(&v,custom ? sizes : NULL,r,3);
    assert(rc == (valid ? CVM_OK : CVM_ADDRESS));
    if (!valid || nondet_bool()) {
        /* Test caller-supplied malformed tables with a nonfailing sink.
         * A late error permits a partial prefix. Pending transfers forbid
         * every callback, including for otherwise valid ranges. */
        for (i = 0; i < 3; ++i) {
            r[i].base = nondet_word();
            r[i].width = sizes[i];
        }
        if (valid && r[0].base == 1 && r[1].base == stack && r[2].base == end) return 0;
        s.rank = s.fail = 6;
        s.count = v.temp_count ? 0 : 6;
        rc = cvm_relocate_memory(&v,r,3,observe,&s);
        assert(rc == CVM_ADDRESS);
        return 0;
    }
    assert(r[0].base == 1 && r[1].base == stack && r[2].base == end);
    for (i = 0; i < 3; ++i) assert(r[i].width == sizes[i]);
    addresses(r,sizes,stack,end);

    s.fail = nondet_word();
    s.rank = nondet_word();
    expect(&s,code[0],1,stack,end);
    expect(&s,code[1],2,stack,end);
    expect(&s,suffix[0],3,stack,end);
    expect(&s,suffix[1],4,stack,end);
    expect(&s,data[0],stack,stack,end);
    expect(&s,data[1],stack+1,stack,end);
    rc = cvm_relocate_memory(&v,r,3,observe,&s);
    assert(rc == s.status && s.seen == s.count);
    return 0;
}
