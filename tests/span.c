/* Span entry, feedback, capacity boundaries, carry and deoptimization. */
#include <assert.h>
#include <string.h>
#include "internal.h"

static void compare(Cvm *a, Cvm *b, CvmWord x, CvmWord y, size_t budget)
{
    CvmRegs start = {{0,0},2,1}, r, t;
    CvmAddr at = {1,0};
    CvmValue f, g;
    CvmError err;
    size_t n, m;
    cvm_reset(a);
    cvm_reset(b);
    cvm_start(a,start);
    cvm_start(b,start);
    f.kind = CVM_FELT;
    f.as.f.limb[1] = f.as.f.limb[2] = f.as.f.limb[3] = 0;
    f.as.f.limb[0] = y;
    assert(!cvm_write(a,at,f) && !cvm_write(b,at,f));
    ++at.off;
    f.as.f.limb[0] = x;
    assert(!cvm_write(a,at,f) && !cvm_write(b,at,f));
    err = cvm_run(a,budget,NULL,NULL,&n,0);
    assert(err == cvm_run(b,budget,NULL,NULL,&m,1));
    r = cvm_regs(a);
    t = cvm_regs(b);
    assert(n == m && SAME(r.pc,t.pc) && r.ap == t.ap && r.fp == t.fp);
    assert(cvm_size(a,1) == cvm_size(b,1));
    for (at.off = 0; at.off < cvm_size(a,1); ++at.off) {
        f = cvm_read(a,at);
        g = cvm_read(b,at);
        assert(cvm_equal(&f,&g));
    }
}

/* Verify the structural side of COperands.same_slot. AP++ changes only
 * AP-relative addressing. A discontinuity in either signed offset must
 * end the run even if a 16-bit addition would appear to wrap around. */
static void indirect_neighbors(void)
{
    static const struct {
        CvmWord first, second;
        size_t span;
    } cases[] = {
        {0x48007fff7fff7ffbUL, 0x400180007ffe7ffcUL, 2}, /* AP++ compensates */
        {0x48007fff7fff7ffbUL, 0x400180007fff7ffcUL, 0},
        {0x40007fff7fff7ffbUL, 0x400180007fff7ffcUL, 2}, /* fixed AP */
        {0x40007fff7fff7ffbUL, 0x400180007ffe7ffcUL, 0},
        {0x48027fff7fff7ffbUL, 0x400380007fff7ffcUL, 2}, /* fixed FP */
        {0x48027fff7fff7ffbUL, 0x400380007ffe7ffcUL, 0},
        {0x48027fff7fff7ffbUL, 0x400180007ffe7ffcUL, 0}, /* changed base */
        {0x48007fff7fff7ffbUL, 0x400180017ffe7ffcUL, 0}, /* hole in op1 */
        {0x4800ffff7fff7ffbUL, 0x400100007ffe7ffcUL, 0}, /* op1 wraps */
        {0x48007fff00007ffbUL, 0x40018000ffff7ffcUL, 0}  /* op0 wraps */
    };
    Felt code[2] = {{{0,0,0,0}}};
    CvmProgram *p;
    size_t i;
    for (i = 0; i < sizeof cases/sizeof *cases; ++i) {
        code[0].limb[0] = cases[i].first;
        code[1].limb[0] = cases[i].second;
        p = cvm_program(code,2);
        assert(p && p->plan[0].kind == CVM_INDIRECT && p->plan[1].kind == CVM_INDIRECT);
        assert(p->plan[0].argument == cases[i].span && !p->plan[1].argument);
        cvm_program_free(p);
    }
}

/* Mixed dst bases, alternating AP++, and a fixed op0 slot. The hinted
 * class loop must not pass a stop, a hint, capacity or an invalid value. */
static void indirect(void)
{
    static const Felt code[] = {
        {{0x48007fff7fff7ffbUL,0,0,0}}, /* [ap-5] = [[ap-1]-1], ap++ */
        {{0x400180007ffe7ffcUL,0,0,0}}, /* [fp-4] = [[ap-2]] */
        {{0x480080017ffe7ffcUL,0,0,0}}, /* [ap-4] = [[ap-2]+1], ap++ */
        {{0x400180027ffd7ffeUL,0,0,0}}  /* [fp-2] = [[ap-3]+2] */
    };
    size_t caps[] = {4,7,4};
    CvmRegs start = {{0,0},5,5};
    CvmAddr at = {1,0}, stop = {0,0};
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    CvmHost host = {3,NULL,NULL};
    CvmHint row = {0};
    CvmProgram *p;
    CvmHints *h;
    Cvm *v;
    CvmError err;
    size_t hint, budget, n, end, bad;
    p = cvm_program(code,4);
    assert(p && p->plan[0].argument == 4 && p->plan[1].argument == 3 &&
           p->plan[2].argument == 2 && !p->plan[3].argument);
    row.kind = CVM_DICT_NEXT;  /* fails: there is no dictionary */
    for (caps[2] = 0; caps[2] <= 4; ++caps[2]) {
        v = cvm_new(p,caps,3,0);
        assert(v && !cvm_bind(v,2,CVM_RANGE128));
        for (hint = 0; hint <= 4; ++hint) {
            row.pc = hint;
            h = cvm_hints(p,&row,hint < 4);
            assert(h);
            for (bad = 0; bad <= 4; ++bad)
                for (budget = 0; budget <= 4; ++budget)
                    for (stop.off = 0; stop.off <= 4; ++stop.off) {
                        cvm_reset(v);
                        cvm_start(v,start);
                        x.kind = CVM_FELT;
                        at.seg = 1;
                        for (at.off = 0; at.off < 4; ++at.off) {
                            x.as.f.limb[0] = at.off+11;
                            x.as.f.limb[2] = at.off == bad;
                            assert(!cvm_write(v,at,x));
                        }
                        x.kind = CVM_PTR;
                        x.as.p.seg = 2;
                        x.as.p.off = 1;
                        assert(!cvm_write(v,at,x));
                        end = budget < stop.off ? budget : stop.off;
                        if (end > hint) end = hint;
                        if (end > bad) end = bad;
                        if (end > caps[2]) end = caps[2];
                        err = cvm_run_hinted(v,h,&host,budget,&stop,NULL,&n,1);
                        assert(n == end && cvm_regs(v).pc.off == end);
                        assert(cvm_regs(v).ap == 5+(end+1)/2 && cvm_size(v,2) == end);
                        if (end == budget || end == stop.off) assert(!err);
                        else if (end == hint) assert(err == CVM_HINT);
                        else if (end == caps[2]) assert(err == CVM_LIMIT);
                        else assert(err == CVM_BUILTIN);
                        at.seg = 2;
                        for (at.off = 0; at.off < n; ++at.off) {
                            x = cvm_read(v,at);
                            assert(x.kind == CVM_FELT && x.as.f.limb[0] == at.off+11);
                        }
                    }
            cvm_hints_free(h);
        }
        cvm_free(v);
    }
    cvm_program_free(p);
}

typedef struct {
    CvmAddr *stop;
    const size_t *done;
} StopContext;

static CvmError change_stop(void *context, Cvm *v, CvmAddr system)
{
    StopContext *c;
    c = context;
    assert(cvm_regs(v).pc.off == 1 && *c->done == 1);
    *c->stop = system;
    return CVM_OK;
}

/* The host may use its own context to change the next stop without
 * changing the VM registers or configuration. */
static void syscall_stop(void)
{
    Felt code[4] = {{{0,0,0,0}}};
    size_t caps[2] = {4,5};
    CvmRegs start = {{0,0},1,1};
    CvmAddr at = {1,0}, stop;
    CvmValue x = {CVM_PTR,{{{0,0,0,0}}}};
    CvmHost host = {2,change_stop,NULL};
    StopContext observer;
    CvmHint row = {0};
    CvmProgram *p;
    CvmHints *h;
    Cvm *v;
    size_t n, i, j;
    int fast;
    for (i = 0; i < 4; ++i) code[i].limb[0] = 0x48127fff7fff8000UL;
    p = cvm_program(code,4);
    v = cvm_new(p,caps,2,0);
    observer.stop = &stop;
    observer.done = &n;
    host.context = &observer;
    row.pc = 1;
    row.kind = CVM_SYSCALL;
    row.args[0].kind = CVM_DEREF;
    row.args[0].a.offset = -1;
    h = cvm_hints(p,&row,1);
    assert(p && v && h);
    for (i = 2; i <= 4; ++i)
        for (j = 2; j <= 4; ++j)
            for (fast = 0; fast <= 1; ++fast) {
                cvm_reset(v);
                cvm_start(v,start);
                x.as.p.off = i;
                stop.seg = j == 4;
                stop.off = j;
                assert(!cvm_write(v,at,x));
                assert(!cvm_run_hinted(v,h,&host,4,&stop,NULL,&n,fast));
                assert(!stop.seg && stop.off == i && n == i);
                assert(cvm_regs(v).pc.off == i && cvm_size(v,1) == 1+i);
            }
    cvm_hints_free(h);
    cvm_free(v);
    cvm_program_free(p);
}

/* Cover zero, holes, the used boundary, positive displacement space
 * and both ends of the half-word guard. Every rejected shortcut must
 * preserve the scalar error and all prior cells. */
static void frame_bounds(void)
{
    static const Felt code[] = {
        {{0x480680017fff8000UL,0,0,0}}, {{17,0,0,0}},
        {{0x480680017fff8000UL,0,0,0}}, {{18,0,0,0}}
    };
    static const CvmWord indices[] = {0,1,2,3,4,5,ULONG_MAX/2,ULONG_MAX/2+1,ULONG_MAX};
    const size_t caps[] = {4,4};
    CvmRegs r = {{0,0},2,0}, a, b;
    CvmHost host = {2,NULL,NULL};
    CvmValue f = { CVM_FELT, {{{9,0,0,0}}} }, x, y;
    CvmAddr slot = {1,1};
    CvmProgram *p;
    CvmHints *h;
    Cvm *v, *w;
    CvmError e;
    size_t i, n, m;
    p = cvm_program(code,4);
    assert(p);
    h = cvm_hints(p,NULL,0);
    v = cvm_new(p,caps,2,0);
    w = cvm_new(p,caps,2,0);
    assert(h && v && w);
    for (i = 0; i < sizeof indices/sizeof *indices; ++i) {
        r.fp = indices[i];
        cvm_reset(v);
        cvm_reset(w);
        cvm_start(v,r);
        cvm_start(w,r);
        slot.off = 1;
        assert(!cvm_write(v,slot,f) && !cvm_write(w,slot,f));
        e = cvm_run_hinted(v,h,&host,2,NULL,NULL,&n,0);
        assert(e == cvm_run_hinted(w,h,&host,2,NULL,NULL,&m,1));
        a = cvm_regs(v);
        b = cvm_regs(w);
        assert(n == m && SAME(a.pc,b.pc) && a.ap == b.ap && a.fp == b.fp);
        assert(cvm_size(v,1) == cvm_size(w,1));
        if (r.fp == 2) assert(!e && n == 2 && a.ap == 4);
        else assert(e && !n);
        for (slot.off = 0; slot.off < caps[1]; ++slot.off) {
            x = cvm_read(v,slot);
            y = cvm_read(w,slot);
            assert(x.kind == y.kind && (!x.kind || cvm_equal(&x,&y)));
        }
    }
    cvm_free(v);
    cvm_free(w);
    cvm_hints_free(h);
    cvm_program_free(p);
}

enum {
    PLAIN, FIRST_RANGE, FAILED_CALL, NEXT_HINT, INNER_HINT, INNER_RANGE, MODES
};

typedef struct {
    const size_t *completed;
    CvmAddr *stop;
    size_t next;
    unsigned mode, calls;
} Effects;

static CvmError supply_source(void *context, Cvm *v, CvmAddr arg)
{
    Effects *c;
    CvmAddr slot = {1,0};
    CvmValue x = { CVM_FELT, {{{11,0,0,0}}} };
    c = context;
    assert(*c->completed == 1 && cvm_regs(v).pc.off == 1 && !c->calls);
    assert(arg.seg == 2 && arg.off == 1);
    ++c->calls;
    c->stop->seg = 0;
    c->stop->off = c->next;
    if (c->mode == FIRST_RANGE) x.as.f.limb[2] = 1;
    assert(!cvm_write(v,slot,x));
    return c->mode == FAILED_CALL ? CVM_HINT : CVM_OK;
}

/* The syscall at the first indirect PC supplies a missing stack source
 * and changes the stop. Keep both effects through deoptimization, an
 * immediately failing CPU step, or failure of the next hint. The first
 * unexecuted row can also be an interior hint or a rejected range cell. */
static void hint_effects(void)
{
    static const Felt code[] = {
        {{0x40127fff7fff7fffUL,0,0,0}},
        {{0x48007fff7fff7ffbUL,0,0,0}}, {{0x400180007ffe7ffcUL,0,0,0}},
        {{0x480080017ffe7ffcUL,0,0,0}}, {{0x400180027ffd7ffeUL,0,0,0}}
    };
    static const size_t halts[] = {0,1,2,3,4,5,ULONG_MAX};
    const size_t caps[] = {5,8,4};
    CvmRegs start = {{0,0},5,5}, rows[5], r;
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    CvmHost host = {3,supply_source,NULL};
    CvmHint hints[2];
    CvmProgram *p;
    CvmHints *h;
    Cvm *v;
    Effects c;
    CvmAddr a, stop;
    CvmError err, expected;
    size_t i, j, n, end, budget;
    int run;
    p = cvm_program(code,5);
    assert(p && p->plan[1].argument == 4);
    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_bind(v,2,CVM_RANGE128));
    c.completed = &n;
    c.stop = &stop;
    host.context = &c;
    memset(hints,0,sizeof hints);
    hints[0].pc = 1;
    hints[0].kind = CVM_SYSCALL;
    hints[0].args[0].kind = CVM_DEREF;
    hints[0].args[0].a.offset = -1;
    hints[1].kind = CVM_DICT_NEXT;  /* fails: there is no dictionary */
    for (c.mode = PLAIN; c.mode < MODES; ++c.mode) {
        hints[1].pc = c.mode == NEXT_HINT ? 1 : 3;
        h = cvm_hints(p,hints,c.mode == NEXT_HINT || c.mode == INNER_HINT ? 2 : 1);
        assert(h);
        for (i = 0; i < sizeof halts/sizeof *halts; ++i)
            for (budget = 0; budget <= 5; ++budget)
                for (run = 0; run < 4; ++run) {
                    cvm_reset(v);
                    cvm_start(v,start);
                    a.seg = 1;
                    for (a.off = 1; a.off < 4; ++a.off) {
                        x.kind = CVM_FELT;
                        x.as.f.limb[0] = 11+a.off;
                        x.as.f.limb[1] = x.as.f.limb[3] = 0;
                        x.as.f.limb[2] = c.mode == INNER_RANGE && a.off == 2;
                        assert(!cvm_write(v,a,x));
                    }
                    x.kind = CVM_PTR;
                    x.as.p.seg = 2;
                    x.as.p.off = 1;
                    assert(!cvm_write(v,a,x));
                    c.calls = 0;
                    c.next = halts[i];
                    stop.seg = 1;
                    stop.off = 0;
                    end = c.next > 1 && c.next < budget ? c.next : budget;
                    expected = CVM_OK;
                    if (end > 1 && (c.mode == FIRST_RANGE || c.mode == FAILED_CALL ||
                                    c.mode == NEXT_HINT)) {
                        end = 1;
                        expected = c.mode == FIRST_RANGE ? CVM_BUILTIN : CVM_HINT;
                    } else if (end > 3 && (c.mode == INNER_HINT || c.mode == INNER_RANGE)) {
                        end = 3;
                        expected = c.mode == INNER_HINT ? CVM_HINT : CVM_BUILTIN;
                    }
                    err = cvm_run_hinted(v,h,&host,budget,&stop,
                                         run & 2 ? rows : NULL,&n,run & 1);
                    assert(err == expected && n == end && c.calls == (budget > 1));
                    r = cvm_regs(v);
                    assert(!r.pc.seg && r.pc.off == n && r.fp == 5 && r.ap == 5+n/2);
                    if (run & 2)
                        for (j = 0; j < n; ++j)
                            assert(!rows[j].pc.seg && rows[j].pc.off == j &&
                                   rows[j].ap == 5+j/2 && rows[j].fp == 5);
                    a.off = 0;
                    x = cvm_read(v,a);
                    if (c.calls) {
                        assert(!stop.seg && stop.off == c.next);
                        assert(x.kind == CVM_FELT && x.as.f.limb[0] == 11 &&
                               x.as.f.limb[2] == (c.mode == FIRST_RANGE));
                    } else assert(!x.kind && stop.seg && !stop.off);
                    assert(cvm_size(v,2) == (n ? n-1 : 0));
                    a.seg = 2;
                    for (a.off = 0; a.off+1 < n; ++a.off) {
                        x = cvm_read(v,a);
                        assert(x.kind == CVM_FELT && x.as.f.limb[0] == 11+a.off);
                    }
                }
        cvm_hints_free(h);
    }
    cvm_free(v);
    cvm_program_free(p);
}

int main(void)
{
    static const CvmWord ops[] = {
        0x482480017fff8000UL, /* AP[-1] + immediate */
        0x48287fff7fff8000UL, /* AP[-1] + FP[-1] */
        0x48307fff7fff8000UL  /* AP[-1] + AP[-1] */
    };
    Felt code[50] = {{{0,0,0,0}}};
    const size_t caps[] = {50,23};
    CvmProgram *p;
    Cvm *a, *b;
    size_t i, j, k, width;
    frame_bounds();
    syscall_stop();
    hint_effects();
    indirect_neighbors();
    indirect();
    for (i = 0; i < 3; ++i) {
        width = i ? 1 : 2;
        for (j = 0; j < 50; ++j) code[j].limb[0] = j%width ? 3 : ops[i];
        p = cvm_program(code,50);
        assert(p && p->plan[0].argument == 50/width);
        a = cvm_new(p,caps,2,0);
        b = cvm_new(p,caps,2,0);
        assert(a && b);
        for (j = 0; j <= 25; ++j) {
            compare(a,b,7,0,j);
            compare(a,b,1,ULONG_MAX,j);
            for (k = 0; k < 23; ++k) compare(a,b,ULONG_MAX-3*k,3,j);
        }
        cvm_free(a);
        cvm_free(b);
        cvm_program_free(p);
    }
    return 0;
}
