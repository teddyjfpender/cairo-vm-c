#include <assert.h>
#include <string.h>
#include "aot.h"
#include "hints.h"
#include "internal.h"

extern const CvmModule cvm_pair_module;
CvmError cvm_pair(Cvm *v, size_t budget, const CvmAddr *stop,
                  CvmRegs *trace, size_t *done);

extern const CvmModule cvm_block_module;
extern const CvmModule cvm_mixed_module;

static void straight_line(void)
{
    const size_t caps[3] = {6,5,2};
    const size_t offsets[5] = {0,2,4,5,6};
    CvmValue x = { CVM_FELT, {{{9,0,0,0}}} };
    CvmRegs r = {{0,0},1,1}, trace[4];
    CvmAddr a = {1,0}, stop = {0,0};
    CvmHint row = {0};
    CvmHost host = {2,NULL,NULL};
    CvmHints *h;
    CvmProgram *p;
    Cvm *v;
    size_t i, n;
    p = cvm_program(cvm_block_module.image,cvm_block_module.count);
    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_attach(v,&cvm_block_module));
    for (i = 0; i <= 4; ++i) {
        cvm_reset(v);
        cvm_start(v,r);
        assert(!cvm_write(v,a,x));
        stop.off = offsets[i];
        assert(!cvm_run(v,4,&stop,NULL,&n,1) && n == i);
        assert(cvm_regs(v).ap == i+1 && cvm_regs(v).pc.off == stop.off);
        cvm_reset(v);
        cvm_start(v,r);
        assert(!cvm_write(v,a,x));
        assert(!cvm_run(v,i,NULL,NULL,&n,1) && n == i);
        assert(cvm_regs(v).pc.off == stop.off);
        if (i == 4) continue;
        row.pc = stop.off;
        row.kind = CVM_DICT_NEXT;  /* fails: there is no dictionary */
        h = cvm_hints(p,&row,1);
        cvm_reset(v);
        cvm_start(v,r);
        assert(!cvm_write(v,a,x));
        assert(cvm_run_hinted(v,h,&host,4,NULL,NULL,&n,1) == CVM_HINT);
        assert(n == i && cvm_regs(v).pc.off == stop.off);
        cvm_hints_free(h);
    }
    cvm_reset(v);
    cvm_start(v,r);
    assert(!cvm_write(v,a,x));
    assert(cvm_block_module.dispatch(v,4,NULL,NULL) == 4);
    a.off = 4;
    x = cvm_read(v,a);
    assert(x.kind == CVM_FELT && x.as.f.limb[0] == 24);
    cvm_reset(v);
    cvm_start(v,r);
    a.off = 0;
    assert(!cvm_write(v,a,x));
    assert(!cvm_run(v,4,NULL,trace,&n,1) && n == 4);
    for (i = 0; i < n; ++i)
        assert(trace[i].pc.off == offsets[i] && trace[i].ap == i+1);
    /* An unexpected third result must stop after the two good appends. */
    cvm_reset(v);
    cvm_start(v,r);
    assert(!cvm_write(v,a,x));
    a.off = 3;
    assert(!cvm_write(v,a,x));
    assert(cvm_run(v,4,NULL,NULL,&n,1) == CVM_ASSERT);
    assert(n == 2 && cvm_regs(v).pc.off == 4);
    cvm_free(v);
    cvm_program_free(p);
}

/* The generated code itself, and how many steps it did at once. */
static size_t largest;

static size_t watched(Cvm *v, size_t remain, const CvmAddr *stop, const CvmHints *h)
{
    size_t n;
    n = cvm_mixed_module.dispatch(v,remain,stop,h);
    assert(n <= remain);
    if (n > largest) largest = n;
    return n;
}

/* The program of build/cvm_mixed.c: three equal constants, AP += 2, a copy, an
 * assertion about the frame, three reads through one pointer, a call, a jump to
 * itself, and the function: a constant, return. */
enum { WORDS = 20, STEPS = 24 };
/* What is wrong in the memory at the start. */
enum { NOTHING, HOLE, OTHER_SUM, WRONG_CELL, NO_POINTER, SHORT_STACK, FAULTY };

static int moved;                       /* the system call changes AP */

static CvmError answer(void *context, Cvm *v, CvmAddr at)
{
    CvmRegs r;
    (void)context;
    (void)at;
    r = cvm_regs(v);
    ++r.ap;
    if (moved) cvm_start(v,r);
    return CVM_OK;
}

static void put(Cvm *v, long seg, size_t off, CvmWord number)
{
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    CvmAddr a;
    a.seg = seg;
    a.off = off;
    x.as.f.limb[0] = number;
    assert(!cvm_write(v,a,x));
}

static void frame(Cvm *v, int fault)
{
    CvmRegs r = {{0,0},4,2};
    CvmAddr a = {1,0};
    CvmValue x = { CVM_PTR, {{{2,0,0,0}}} };
    size_t i;
    cvm_reset(v);
    cvm_start(v,r);
    x.as.p.seg = 2;
    x.as.p.off = 0;
    if (fault == NO_POINTER) put(v,1,0,3);
    else assert(!cvm_write(v,a,x));
    put(v,1,1,11);
    put(v,1,2,4);
    put(v,1,3,fault == OTHER_SUM ? 9 : 8);
    if (fault == WRONG_CELL) put(v,1,12,77);    /* where the second read goes */
    for (i = 0; i < 3; ++i) if (fault != HOLE || i != 1) put(v,2,i,20+i);
}

static int equal_regs(CvmRegs a, CvmRegs b)
{
    return SAME(a.pc,b.pc) && a.ap == b.ap && a.fp == b.fp;
}

/* Generated code with a record of the registers against single steps without it. */
static void record(const CvmProgram *p, const CvmHints *h, int fault, size_t budget,
                   const CvmAddr *stop)
{
    static CvmModule module;
    size_t caps[3] = {WORDS+1,40,3};
    CvmRegs rows[STEPS+2], slow[STEPS];
    CvmHost host = {3,NULL,NULL};
    CvmValue x, y;
    CvmError err[2];
    CvmAddr a;
    Cvm *v[2];
    size_t done[2], n, i;
    int k;
    host.syscall = answer;
    module = cvm_mixed_module;
    module.dispatch = watched;
    if (fault == SHORT_STACK) caps[1] = 12;
    for (k = 0; k < 2; ++k) {
        v[k] = cvm_new(p,caps,3,0);
        assert(v[k]);
        frame(v[k],fault);
    }
    memset(rows,0x5a,sizeof rows);
    assert(!cvm_attach(v[0],&module));
    err[0] = h ? cvm_run_hinted(v[0],h,&host,budget,stop,rows,done,1) :
        cvm_run(v[0],budget,stop,rows,done,1);
    err[1] = CVM_OK;
    for (done[1] = 0; done[1] < budget; ++done[1]) {
        slow[done[1]] = cvm_regs(v[1]);
        if (stop && SAME(*stop,slow[done[1]].pc)) break;
        err[1] = h ? cvm_run_hinted(v[1],h,&host,1,NULL,slow+done[1],&n,0) :
            cvm_run(v[1],1,NULL,slow+done[1],&n,0);
        if (err[1]) break;
    }
    assert(err[0] == err[1] && done[0] == done[1]);
    assert(equal_regs(cvm_regs(v[0]),cvm_regs(v[1])));
    for (i = 0; i < done[0]; ++i) assert(equal_regs(rows[i],slow[i]));
    for (i = budget; i < STEPS+2; ++i)
        for (n = 0; n < sizeof *rows; ++n) assert(((unsigned char *)(rows+i))[n] == 0x5a);
    for (a.seg = 1; a.seg < 3; ++a.seg) {
        assert(cvm_size(v[0],a.seg) == cvm_size(v[1],a.seg));
        for (a.off = 0; a.off < caps[a.seg]; ++a.off) {
            x = cvm_read(v[0],a);
            y = cvm_read(v[1],a);
            assert(x.kind == y.kind && (!x.kind || cvm_equal(&x,&y)));
        }
    }
    for (k = 0; k < 2; ++k) cvm_free(v[k]);
}

/* Every fault, budget and stop, without hints and with a system call at each place.
 * Every stop also lies inside a group once, or inside a constant. */
static void recorded(void)
{
    CvmProgram *p;
    CvmHints *h;
    CvmHint row;
    CvmAddr stop = {0,0};
    size_t budget, pc;
    int fault;
    p = cvm_program(cvm_mixed_module.image,cvm_mixed_module.count);
    assert(p && cvm_mixed_module.count == WORDS);
    memset(&row,0,sizeof row);
    row.kind = CVM_SYSCALL;
    row.args[0].kind = CVM_DEREF;       /* [fp-2], the pointer */
    row.args[0].a.fp = 1;
    row.args[0].a.offset = -2;
    for (fault = NOTHING; fault < FAULTY; ++fault) {
        largest = 0;
        for (budget = 0; budget <= STEPS; ++budget) record(p,NULL,fault,budget,NULL);
        if (fault == NOTHING) assert(largest >= 9);     /* up to the call, together */
        assert(largest > 1);
        for (stop.off = 0; stop.off < WORDS; ++stop.off) record(p,NULL,fault,STEPS,&stop);
        for (pc = 0; pc < WORDS; ++pc) {
            row.pc = pc;
            h = cvm_hints(p,&row,1);
            if (!h) continue;           /* not an instruction */
            for (moved = 0; moved < 2; ++moved)
                for (budget = 0; budget <= STEPS; ++budget) record(p,h,fault,budget,NULL);
            moved = 0;
            for (stop.off = 0; stop.off < WORDS; ++stop.off) record(p,h,fault,STEPS,&stop);
            cvm_hints_free(h);
        }
    }
    cvm_program_free(p);
}

int main(void)
{
    const size_t caps[3] = {4,10,2};
    Felt code[4] = {{{0x480680017fff8000UL,0,0,0}}, {{3,0,0,0}},
                    {{0x480680017fff8000UL,0,0,0}}, {{3,0,0,0}}};
    CvmValue x = { CVM_FELT, {{{9,0,0,0}}} };
    CvmRegs regs = {{0,0},1,1}, trace[2];
    CvmAddr a = {1,0}, stop = {0,2};
    CvmHint row = {0};
    CvmHost host = {2,NULL,NULL};
    CvmHints *h;
    CvmProgram *p;
    Cvm *v;
    size_t n;
    straight_line();
    recorded();
    p = cvm_program(code,4);
    assert(p);
    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_write(v,a,x));
    cvm_start(v,regs);
    assert(!cvm_pair(v,2,&stop,trace,&n) && n == 1 && trace[0].ap == 1);
    assert(cvm_regs(v).pc.off == 2 && cvm_regs(v).ap == 2);
    assert(!cvm_pair(v,1,NULL,NULL,&n) && n == 1 && cvm_regs(v).ap == 3);
    cvm_reset(v);
    assert(!cvm_write(v,a,x) && !cvm_attach(v,&cvm_pair_module));
    cvm_start(v,regs);
    row.pc = 2;
    row.kind = CVM_DICT_NEXT;  /* fails: there is no dictionary */
    h = cvm_hints(p,&row,1);
    assert(h);
    assert(cvm_run_hinted(v,h,&host,2,NULL,NULL,&n,1) == CVM_HINT);
    assert(n == 1 && cvm_regs(v).pc.off == 2);
    cvm_hints_free(h);
    cvm_reset(v);
    assert(!cvm_write(v,a,x));
    cvm_start(v,regs);
    assert(!cvm_run(v,2,NULL,NULL,&n,1) && n == 2 && cvm_regs(v).ap == 3);
    assert(!cvm_attach(v,NULL));
    cvm_free(v);
    cvm_program_free(p);
    /* Same byte count, but an altered immediate. Reject before dispatch. */
    code[3].limb[2] = 1;
    p = cvm_program(code,4);
    v = cvm_new(p,caps,3,0);
    assert(v && cvm_pair(v,2,NULL,NULL,&n) == CVM_IDENTITY && !n);
    assert(!cvm_size(v,1));
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
