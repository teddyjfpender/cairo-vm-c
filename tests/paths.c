/* Differentially exercise guards and deoptimisation on partial stacks.
 * No dependence on Lean or on dynamic program generation at test time. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "internal.h"
#include "compact.h"
#include "specialize.h"

static CvmWord seed = 218;
static CvmWord next_word(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
}

static CvmWord coordinate(void)
{
    CvmWord x;
    x = next_word();
    switch (x & 15) {
    case 0: return ULONG_MAX;
    case 1: return ULONG_MAX-2;
    case 2: return 0;
    case 3: return 8;
    default: return (x >> 8)%12;
    }
}

static CvmValue value(void)
{
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    CvmWord k;
    k = next_word();
    if (k%3 == 0) {
        x.kind = CVM_PTR;
        x.as.p.seg = (long)((k >> 3)%5);
        x.as.p.off = coordinate();
    } else if (k%3 == 1) x.as.f.limb[0] = k;
    return x;
}

static int same_regs(CvmRegs a, CvmRegs b)
{
    return SAME(a.pc,b.pc) && a.ap == b.ap && a.fp == b.fp;
}

static void compare(Cvm *a, Cvm *b, CvmCompact *c)
{
    CvmRegs r, ta[4], tb[4], tc[4];
    CvmValue x, y;
    CvmAddr at, stop;
    const CvmAddr *end;
    CvmError e1, e2;
    int assigned, trace;
    size_t size, n, m, l;
    cvm_reset(a);
    cvm_reset(b);
    cvm_compact_reset(c);
    cvm_assigned_only(a,0);
    cvm_assigned_only(b,0);
    cvm_compact_assigned_only(c,0);
    for (at.seg = 1; at.seg < 3; ++at.seg) {
        size = next_word()%14;
        for (at.off = 0; at.off < size; ++at.off) {
            if (next_word()%6 == 0) continue;
            x = value();
            assert(!cvm_write(a,at,x));
            assert(!cvm_write(b,at,x));
            assert(!cvm_compact_write(c,at,x));
        }
    }
    r.pc.seg = 0;
    r.pc.off = 0;
    r.ap = next_word()%3 ? cvm_size(a,1) : coordinate();
    r.fp = next_word()%2 ? r.ap : coordinate();
    cvm_start(a,r);
    cvm_start(b,r);
    cvm_compact_start(c,r);
    assigned = next_word()%3 == 0;
    cvm_assigned_only(a,assigned);
    cvm_assigned_only(b,assigned);
    cvm_compact_assigned_only(c,assigned);
    trace = next_word() & 1;
    stop.seg = 0;
    stop.off = next_word()%5;
    end = next_word()%3 ? NULL : &stop;
    e1 = cvm_run(a,4,end,trace ? ta : NULL,&n,0);
    e2 = cvm_run(b,4,end,trace ? tb : NULL,&m,1);
    assert(e1 == e2 && n == m && same_regs(cvm_regs(a),cvm_regs(b)));
    assert(e1 == cvm_compact_run(c,4,end,trace ? tc : NULL,&l,1));
    assert(n == l && same_regs(cvm_regs(a),cvm_compact_regs(c)));
    if (trace) while (n) {
        --n;
        assert(same_regs(ta[n],tb[n]));
        assert(same_regs(ta[n],tc[n]));
    }
    for (at.seg = 0; at.seg < 3; ++at.seg) {
        assert(cvm_size(a,at.seg) == cvm_size(b,at.seg));
        assert(cvm_size(a,at.seg) == cvm_compact_size(c,at.seg));
        for (at.off = 0; at.off < cvm_size(a,at.seg); ++at.off) {
            x = cvm_read(a,at);
            y = cvm_read(b,at);
            assert(cvm_equal(&x,&y));
            y = cvm_compact_read(c,at);
            assert(cvm_equal(&x,&y));
        }
    }
}

/* A stale inverse in either slot must cause a clean side exit. Feed the
 * actual helper a wrong, but canonical, inverse for the equation 7 = q*3.
 * The interpreter must still be able to finish the original instruction. */
static void stale_inverse(void)
{
    static const Felt code = {{0x48507fff80007ffeUL,0,0,0}};
    static const size_t caps[] = {1,3};
    CvmValue x = {CVM_FELT, {{{7,0,0,0}}}};
    CvmValue y = {CVM_FELT, {{{3,0,0,0}}}};
    CvmRegs start = {{0,0},2,2};
    CvmDivisors m = {0};
    CvmProgram *p;
    Cvm *v;
    CvmAddr at;
    CvmValue q;
    Felt checked;
    int i;
    (void)cvm_control;
    (void)cvm_append;
    p = cvm_program(&code,1);
    assert(p && p->plan[0].kind == CVM_EQUATION);
    v = cvm_new(p,caps,2,0);
    assert(v);
    at.seg = 1;
    at.off = 0;
    assert(!cvm_write(v,at,x));
    at.off = 1;
    assert(!cvm_write(v,at,y));
    cvm_start(v,start);
    at.off = 2;
    m.inverse.limb[0] = m.reciprocal.limb[0] = 1;
    m.quotient = y.as.f;
    for (i = 1; i <= 2; ++i) {
        m.count = i;
        m.divisor = i == 1 ? y.as.f : x.as.f;
        assert(!cvm_equation_with(v,&p->plan[0].insn,&m));
        assert(same_regs(cvm_regs(v),start) && cvm_size(v,1) == 2);
        assert(cvm_equal(v->segments[1].data,&x) && cvm_equal(v->segments[1].data+1,&y));
        assert(!v->segments[1].data[2].kind);
    }
    assert(!cvm_step(v));
    q = cvm_read(v,at);
    assert(q.kind == CVM_FELT && felt_valid(&q.as.f));
    felt_mul(&checked,&q.as.f,&y.as.f);
    assert(cvm_felt_equal(&checked,&x.as.f));
    cvm_free(v);
    cvm_program_free(p);
}

/* [ap] = [ap-1] + [ap-2] for all inputs below 2^192 with limbs at their borders: the sum is that
 * of the field, a cell with another limb is refused, and a missing one is only written if
 * the run may write. */
static void short_sums(void)
{
    static const Felt code = {{0x40307ffe7fff8000UL,0,0,0}};
    static const size_t caps[] = {1,3};
    static const CvmWord limbs[] = {0,1,ULONG_MAX};
    CvmRegs start = {{0,0},2,2};
    CvmValue x[3];
    CvmProgram *p;
    Cvm *v;
    CvmAddr at;
    int i, j, k, way;
    p = cvm_program(&code,1);
    assert(p && p->plan[0].kind == CVM_EQUATION);
    v = cvm_new(p,caps,2,0);
    assert(v);
    at.seg = 1;
    memset(x,0,sizeof x);
    for (i = 0; i < 3; ++i) x[i].kind = CVM_FELT;
    for (i = 0; i < 729; ++i) {
        for (j = 0, k = i; j < 6; ++j, k /= 3) x[j/3].as.f.limb[j%3] = limbs[k%3];
        felt_add(&x[2].as.f,&x[0].as.f,&x[1].as.f);
        for (way = 0; way < 7; ++way) {     /* 0 to 3: another limb, 4: right, 5 and 6: missing */
            cvm_reset(v);
            cvm_assigned_only(v,0);
            if (way < 4) x[2].as.f.limb[way] ^= 1;
            for (at.off = 0; at.off < (way < 5 ? 3U : 2U); ++at.off) assert(!cvm_write(v,at,x[at.off]));
            if (way < 4) x[2].as.f.limb[way] ^= 1;
            cvm_assigned_only(v,way == 6);
            cvm_start(v,start);
            assert(cvm_equation_with(v,&p->plan[0].insn,NULL) == (way == 4 || way == 5));
            assert(cvm_regs(v).pc.off == (way == 4 || way == 5) && cvm_size(v,1) == (way == 6 ? 2 : 3));
            if (way == 5) assert(cvm_equal(v->segments[1].data+2,x+2));
            if (way == 6) assert(!v->segments[1].data[2].kind);
        }
    }
    cvm_free(v);
    cvm_program_free(p);
}

int main(void)
{
    static const CvmWord insns[] = {
        0x48127fff7fff8000UL, 0x48307fff7ffe8000UL, 0x480680017fff8000UL,
        0x484480017fff8000UL, 0x482680017ffe8000UL, 0x480a80017fff8000UL,
        0x40027fff7fff8000UL, 0x400080007fff7ffeUL, 0x480280017fff8000UL,
        0x480080007fff8000UL, 0x020680017fff7fffUL, 0x020780017fff7ffeUL,
        0x0a0680017fff8000UL, 0x040780017fff7fffUL, 0x010780017fff7fffUL,
        0x208b7fff7fff7ffeUL, 0x1104800180018000UL,
        0x40307ffe7fff7ffdUL, 0x404480017ffe7ffdUL, 0x48307ffe7fff7ffdUL,
        0x482480017ffe7ffdUL, 0x482980017ffe7ffbUL, 0x483080017ffe8000UL,
        0x40317fff7ffe8001UL, 0x4824800180008000UL, 0x4030800080008000UL
    };
    Felt words[8] = {{{0,0,0,0}}};
    size_t caps[] = {16,16,16};
    static const CvmWord constants[] = {0, 1, 2, UINT_MAX, ULONG_MAX};
    size_t i, j, k, w;
    CvmProgram *p;
    const CvmInsn *d;
    Cvm *a, *b;
    CvmCompact *c;
    int wide;
    stale_inverse();
    short_sums();
    for (i = 0; i < sizeof insns/sizeof *insns; ++i) {
        w = (insns[i] >> 50) & 1 ? 2 : 1;
        for (k = 0; k < 5; ++k) {
            for (j = 0; j < 8; ++j)
                words[j].limb[0] = j%w ? constants[k] : insns[i];
            p = cvm_program(words,8);
            assert(p);
            /* Only a constant or a target of more than four bytes has no plan. */
            d = &p->plan[0].insn;
            wide = k == 4 && d->source == 1 && (d->ap == 1 || d->pc == 2 || d->pc == 4);
            assert((p->plan[0].kind == CVM_PLAIN) == wide);
            a = cvm_new(p,caps,3,0);
            b = cvm_new(p,caps,3,0);
            c = cvm_compact_new(p,caps,3);
            assert(a && b && c);
            for (j = 0; j < 300; ++j) compare(a,b,c);
            cvm_compact_free(c);
            cvm_free(a);
            cvm_free(b);
            cvm_program_free(p);
        }
    }
    puts("39000 execution prefixes agree on registers, memory and verdict");
    return 0;
}
