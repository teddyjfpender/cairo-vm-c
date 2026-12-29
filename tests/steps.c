/* Instructions that follow each other, run at once and one at a time: BLAKE2s
 * steps, which vector builds run together, equal copies, and assertions. Whatever they read, wherever the caller
 * stops them, and whichever of them fails, the result is that of single steps:
 * registers, memory, count, error, the limit that was full, and what a syscall
 * in between can see. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "touch.h"

enum { MOST = 20, SEGMENTS = 6, STACK = 8*MOST };
enum { STATE = 2, MESSAGE, DIGEST, NARROW };
#define NEVER (-1000L)          /* nothing was full */

typedef struct { size_t done; CvmRegs r; CvmAddr at; } Seen;
/* One way to run, and what a syscall saw. */
typedef struct {
    Cvm *vm;
    CvmHost host;
    size_t base, done, calls;
    Seen seen[MOST];
    CvmError status;
    CvmRegs rows[2*MOST+2];
} Side;

typedef struct {
    CvmValue stack[STACK], state[8], message[16*MOST];
    size_t used;                /* cells on the stack */
    size_t written;             /* cells of the digests before the first step */
    CvmRegs start;
    int strict;
} Input;

static CvmWord seed = 7693;
/* The table of hints for single steps, if it is not the one of the joined steps. */
static const CvmHints *alone;
static unsigned long runs, steps, ends[CVM_IDENTITY+1], joined;

static unsigned pick(unsigned n)
{
    seed = seed*0xad3d5873731daa19UL+1;
    return (unsigned)(seed >> 33)%n;
}

static CvmValue pointer(long seg, CvmWord off)
{
    CvmValue x = {CVM_PTR, {{{0,0,0,0}}}};
    x.as.p.seg = seg;
    x.as.p.off = off;
    return x;
}

static CvmValue number(void)
{
    CvmValue x = {CVM_FELT, {{{0,0,0,0}}}};
    x.as.f.limb[0] = pick(5) ? pick(~0U) : 0xffffffffUL;
    return x;
}

/* [fp+1] is the counter. Step i takes its state from [fp+2+i], its message from
 * [fp+2+n+i] and the place of its digest from [ap], which starts at fp+2+2n. */
static void program(Felt *code, unsigned n)
{
    unsigned i;
    memset(code,0,n*sizeof *code);
    for (i = 0; i < n; ++i) {
        code[i].limb[1] = pick(2);
        code[i].limb[0] = (code[i].limb[1] ? 0x080b000080008001UL : 0x880b000080008001UL)
            +((CvmWord)(2+i) << 16)+((CvmWord)(32768+2+n+i) << 32);
    }
    if (pick(3)) return;
    i = pick(n);
    if (pick(3)) code[i].limb[0] ^= 1UL << 59;      /* ap stays */
    else code[i].limb[0] ^= 1UL << pick(64);
}

/* Something is wrong, or lies where an earlier step writes. */
static void spoil(Input *t, unsigned n)
{
    CvmValue *state, *message, *digest, *x;
    unsigned i;
    i = pick(n);
    state = t->stack+2;
    message = state+n;
    digest = message+n;
    switch (pick(14)) {
    case 0: state[i] = pointer(DIGEST,pick(8*n)); break;
    case 1: message[i] = pointer(DIGEST,pick(8*n)); break;
    case 2: digest[i] = pointer(DIGEST,8*pick(n)); break;
    case 3: digest[i] = pointer(DIGEST,~0UL-pick(12)); break;
    case 4: state[i] = pointer(MESSAGE,~0UL-pick(12)); break;
    case 5: state[i] = pointer((long)pick(9)-1,i); break;
    case 6: message[i] = pointer((long)pick(9)-1,i); break;
    case 7: digest[i] = pointer((long)pick(9)-1,8*i); break;
    case 8: t->stack[pick((unsigned)t->used)].kind = CVM_EMPTY; break;
    case 9: t->stack[pick((unsigned)t->used)] = number(); break;
    case 10: t->written = 1+pick(8*n); break;
    case 11:
        if (pick(2)) t->start.fp = pick(3) ? pick(2*n) : ~0UL-pick(n);
        else t->start.ap = pick(3) ? pick(3*n+2) : ~0UL-pick(n);
        break;
    default:
        x = pick(4) ? t->message+pick(16*n) : pick(2) ? t->stack+1 : t->state+pick(8);
        switch (pick(4)) {
        case 0: x->kind = CVM_EMPTY; break;
        case 1: *x = pointer(1,i); break;
        case 2: x->as.f.limb[0] |= 1UL << (32+pick(32)); break;
        default: x->as.f.limb[1+pick(3)] = 1;
        }
    }
}

static void input(Input *t, unsigned n, int chain, int onto_stack)
{
    unsigned i;
    memset(t,0,sizeof *t);
    t->used = 2+3*n;
    t->start.ap = 2+2*n;
    t->stack[0] = pointer(STATE,0);
    t->stack[1] = number();
    for (i = 0; i < 8; ++i) t->state[i] = number();
    for (i = 0; i < 16*n; ++i) t->message[i] = number();
    for (i = 0; i < n; ++i) {
        /* A chain takes the last digest, now and then an older one. */
        t->stack[2+i] = chain && i && pick(24) ? pointer(DIGEST,8*(i-1)) : pointer(STATE,0);
        if (chain && i && !pick(24)) t->stack[2+i] = pointer(DIGEST,8*pick(i));
        t->stack[2+n+i] = pointer(MESSAGE,16*i);
        t->stack[2+2*n+i] = onto_stack ? pointer(1,t->used+8*i) : pointer(DIGEST,8*i);
    }
    for (i = pick(3); i; --i) spoil(t,n);
    t->strict = (int)pick(2);
}

static CvmError look(void *context, Cvm *v, CvmAddr at)
{
    Side *s = context;
    assert(s->calls < MOST);
    s->seen[s->calls].at = at;
    s->seen[s->calls].done = s->base+s->done;
    s->seen[s->calls++].r = cvm_regs(v);
    return CVM_OK;
}

static void load(Cvm *v, long seg, const CvmValue *x, size_t n)
{
    CvmAddr a;
    a.seg = seg;
    for (a.off = 0; a.off < n; ++a.off)
        if (x[a.off].kind) assert(!cvm_write(v,a,x[a.off]));
}

static void begin(Side *s, const Input *t)
{
    CvmAddr a;
    CvmValue zero = {CVM_FELT, {{{0,0,0,0}}}};
    cvm_reset(s->vm);
    assert(!s->vm->blakes);
    cvm_require_v4(s->vm,t->strict);
    load(s->vm,1,t->stack,t->used);
    load(s->vm,STATE,t->state,8);
    load(s->vm,MESSAGE,t->message,16*MOST);
    a.seg = DIGEST;
    a.off = t->written-1;
    if (t->written && a.off < s->vm->segments[DIGEST].cap) assert(!cvm_write(s->vm,a,zero));
    cvm_start(s->vm,t->start);
    *s->vm->full = NEVER;
    memset(&s->host,0,sizeof s->host);
    s->host.next_segment = SEGMENTS;
    s->host.syscall = look;
    s->host.context = s;
    s->base = s->done = s->calls = 0;
    s->status = CVM_OK;
}

static int same_regs(CvmRegs a, CvmRegs b)
{
    return SAME(a.pc,b.pc) && a.ap == b.ap && a.fp == b.fp;
}

static void compare(const Side *a, const Side *b, int traced)
{
    const Segment *x, *y;
    size_t i, j, cells;
    assert(a->status == b->status && a->done == b->base);
    assert(same_regs(cvm_regs(a->vm),cvm_regs(b->vm)));
    assert(a->vm->blakes == b->vm->blakes);
    assert(*a->vm->full == *b->vm->full && (*a->vm->full != NEVER) == (a->status == CVM_LIMIT));
    assert(a->calls == b->calls);
    for (i = 0; i < a->calls; ++i)
        assert(a->seen[i].done == b->seen[i].done && same_regs(a->seen[i].r,b->seen[i].r) &&
               SAME(a->seen[i].at,b->seen[i].at));
    if (traced) for (i = 0; i < a->done; ++i) assert(same_regs(a->rows[i],b->rows[i]));
    for (i = 0; i < SEGMENTS; ++i) {
        x = a->vm->segments+i;
        y = b->vm->segments+i;
        assert(x->used == y->used);
        cells = x->cap-(i ? 0 : a->vm->program->count);
        for (j = 0; j < cells; ++j) assert(cvm_equal(x->data+j,y->data+j));
    }
    ++runs;
    steps += a->done;
    ++ends[a->status];
}

/* The ways to run: without hints, the loop of a class and the older loop with hints.
 * Each also with registers, and the loop of a class by both its names. The callers
 * below look at what the last one leaves. */
enum { PLAIN, PLAIN_TRACED, OLD, OLD_TRACED, CLASS, OBSERVED, TRACED, WAYS };

static int keeps_rows(int way)
{
    return way == PLAIN_TRACED || way == OBSERVED || way == TRACED || way == OLD_TRACED;
}

/* Nothing may be written after the row of the last step that the budget allows. */
static void guard(CvmRegs *rows, size_t budget, int look)
{
    size_t i;
    for (i = budget; i < budget+2; ++i) {
        if (!look) {
            rows[i].pc.seg = 0x5a5a5a;
            rows[i].pc.off = rows[i].ap = rows[i].fp = 0x5a5a5a5aUL+i;
        }
        assert(rows[i].pc.seg == 0x5a5a5a && rows[i].pc.off == 0x5a5a5a5aUL+i &&
               rows[i].ap == rows[i].pc.off && rows[i].fp == rows[i].pc.off);
    }
}

static void run_at_once(Side *s, const CvmHints *h, int way, size_t budget, const CvmAddr *stop)
{
    CvmHost *host = way == OLD || way == OLD_TRACED ? NULL : &s->host;
    CvmRegs *rows = keeps_rows(way) ? s->rows : NULL;
    guard(s->rows,budget,0);
    if (way == PLAIN || way == PLAIN_TRACED)
        s->status = cvm_run(s->vm,budget,stop,rows,&s->done,1);
    else if (way == OBSERVED)
        s->status = cvm_observe_hinted(s->vm,h,host,budget,stop,s->rows,&s->done);
    else s->status = cvm_run_hinted(s->vm,h,host,budget,stop,rows,&s->done,1);
    guard(s->rows,budget,1);
}

/* One instruction at a time, on the loop that knows no shortcut. */
static void run_singly(Side *s, const CvmHints *h, int way, size_t budget, const CvmAddr *stop)
{
    CvmHost *host = way == OLD || way == OLD_TRACED ? NULL : &s->host;
    if (alone) h = alone;
    for (; !s->status && s->base < budget; ++s->base) {
        s->rows[s->base] = cvm_regs(s->vm);
        if (stop && SAME(*stop,s->rows[s->base].pc)) break;
        s->status = way == PLAIN || way == PLAIN_TRACED ? cvm_run(s->vm,1,stop,NULL,&s->done,0) :
            cvm_run_hinted(s->vm,h,host,1,stop,NULL,&s->done,0);
        s->done = 0;
        if (s->status) break;
    }
}

/* Re-run the same prefix with the untraced worker meter. Check individual
 * marks and counts against the single-step register history, including
 * successful prefixes of rejected calls and early budget/stop cuts. */
static void metered(Side *a, Side *b, const Input *t, const CvmHints *h,
                    size_t budget, const CvmAddr *stop)
{
    enum { CELLS = 2*MOST+8 + STACK+8*MOST + 8 + 16*MOST + 8*MOST + 7 };
    unsigned char seen[2][CELLS] = {{0}}, whole[SEGMENTS] = {0};
    size_t count[2][SEGMENTS] = {{0}}, skipped, i, cells = 0;
    CvmTouch fast, slow;
    CvmError err;
    for (i = 0; i < SEGMENTS; ++i) cells += a->vm->segments[i].cap;
    assert(cells <= CELLS);
    fast.seen = seen[0];
    slow.seen = seen[1];
    fast.whole = slow.whole = whole;
    fast.count = count[0];
    slow.count = count[1];
    begin(a,t);
    /* The rows of the run before would hide that one is counted and not written. */
    for (i = 0; i < budget; ++i) a->rows[i].pc.seg = SEGMENTS;
    guard(a->rows,budget,0);
    a->status = cvm_meter_hinted(a->vm,h,&a->host,budget,stop,a->rows,&a->done,&fast,&skipped);
    guard(a->rows,budget,1);
    compare(a,b,0);
    assert(skipped <= a->done);
    err = cvm_touch_rows(b->vm,&slow,b->rows,b->base);
    assert(err == cvm_touch_rows(a->vm,&fast,a->rows,a->done-skipped));
    if (err) return;
    assert(!memcmp(count[0],count[1],sizeof count[0]));
    assert(!memcmp(seen[0],seen[1],cells));
    assert(cvm_touch_holes(a->vm,&fast,0) == cvm_touch_holes(b->vm,&slow,0));
}

static void both(Side side[2], const Input *t, const CvmHints *h, int way, size_t budget,
                 const CvmAddr *stop)
{
    begin(side,t);
    begin(side+1,t);
    run_at_once(side,h,way,budget,stop);
    run_singly(side+1,h,way,budget,stop);
    compare(side,side+1,keeps_rows(way));
    if (way == OBSERVED) metered(side,side+1,t,h,budget,stop);
}

/* All ways, each for all numbers of steps and all places to stop. */
static void every_way(Side side[2], const Input *t, const CvmHints *h, size_t n)
{
    CvmAddr stop;
    size_t i;
    int way;
    stop.seg = 0;
    for (way = 0; way < WAYS; ++way) {
        for (i = 0; i <= n+1; ++i) both(side,t,h,way,i,NULL);
        for (stop.off = 0; stop.off <= n; ++stop.off) both(side,t,h,way,n+1,&stop);
    }
}

/* A class may have more hints than two bytes can count. Put 65,536 at the last word of p, behind those given. The first of them reads a missing
 * cell, so no other runs. A table with only that one has to give the same run. */
static CvmHints *long_table(const CvmProgram *p, const CvmHint *hints, size_t n, size_t more)
{
    CvmHint *rows;
    CvmHints *h;
    size_t i;
    rows = calloc(n+more,sizeof *rows);
    assert(rows);
    memcpy(rows,hints,n*sizeof *rows);
    for (i = n; i < n+more; ++i) {
        rows[i].pc = p->count-1;
        rows[i].kind = CVM_LT;
        rows[i].args[0].kind = CVM_DEREF;
        rows[i].args[0].a.offset = 32767;
    }
    h = cvm_hints(p,rows,n+more);
    assert(h && h->bounds[p->count] == n+more);
    free(rows);
    return h;
}

static void with_long_table(Side side[2], const Input *t, const CvmHint *hints, size_t hint_count)
{
    const CvmProgram *p = side->vm->program;
    CvmHints *h = long_table(p,hints,hint_count,65536);
    CvmHints *few = long_table(p,hints,hint_count,1);
    alone = few;
    every_way(side,t,h,p->count);
    alone = NULL;
    cvm_hints_free(few);
    cvm_hints_free(h);
}

static void trial(unsigned k)
{
    static Side side[2];
    static Input t;
    Felt code[MOST+1];
    CvmHint hints[2];
    CvmProgram *p;
    CvmHints *h;
    size_t caps[SEGMENTS], hint_count, i;
    unsigned n, extensions;
    n = 1+pick(MOST);
    program(code,n);
    memset(code+n,0,sizeof *code);
    /* Another word for the hints of a long table. */
    p = cvm_program(code,n+(k%100 == 37));
    assert(p);
    memset(hints,0,sizeof hints);
    hint_count = k%4 ? pick(3) : 0;
    for (i = 0; i < hint_count; ++i) {
        hints[i].pc = i ? hints[0].pc+pick(n-(unsigned)hints[0].pc) : pick(n);
        /* A syscall, or a division by an empty cell. */
        hints[i].kind = pick(4) ? CVM_SYSCALL : CVM_DIVMOD;
        hints[i].args[0].kind = CVM_ADD_IMM;
        hints[i].args[0].a.fp = 1;
    }
    h = cvm_hints(p,hints,hint_count);
    assert(h);
    caps[0] = n+8;
    caps[1] = STACK+8*MOST;
    caps[STATE] = 8;
    caps[MESSAGE] = 16*MOST;
    caps[DIGEST] = pick(6) ? 8*n : pick(8*n);
    caps[NARROW] = 7;
    extensions = k%16 ? 3 : pick(4);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,extensions);
        assert(side[i].vm);
        if (k%8 == 7) assert(!cvm_bind(side[i].vm,DIGEST,CVM_RANGE128));
    }
    input(&t,n,k & 1,!pick(8));
    every_way(side,&t,h,n);
    if (k%100 == 37) with_long_table(side,&t,hints,hint_count);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* A felt of any size, often next to where a carry or the prime matters. */
static CvmValue wide(void)
{
    CvmValue x = number();
    unsigned i;
    for (i = 0; i < 4; ++i) switch (pick(3)) {
    case 0: x.as.f.limb[i] = 0; break;
    case 1: x.as.f.limb[i] = ~0UL-pick(2); break;
    default: x.as.f.limb[i] = (CvmWord)pick(~0U) << 32 | pick(~0U);
    }
    if (pick(2)) x.as.f.limb[3] = 0;
    x.as.f.limb[3] &= 0x07ffffffffffffffUL;
    return x;
}

/* Runs of equal copies: of a constant, of a cell of the frame, or of the cell
 * before. Between them are assertions about the frame, that two cells are equal
 * or that one is a sum or product, which may also fill an empty one. The stack
 * may have gaps, be written ahead of ap, or fill up. */
static void copies(unsigned k)
{
    static Side side[2];
    static Input t;
    Felt code[2*MOST];
    CvmHint hints[2];
    CvmProgram *p;
    CvmHints *h;
    size_t caps[SEGMENTS] = {0,0,8,16*MOST,1,1};
    size_t n, i, hint_count;
    CvmWord word;
    unsigned kind, cell, length;
    memset(code,0,sizeof code);
    memset(&t,0,sizeof t);
    for (n = 0; n < MOST;) {
        kind = pick(8);
        cell = pick(6);
        word = kind < 3 ? 0x480680017fff8000UL : kind < 5 ? 0x48127fff7fff8000UL :
            0x480a80007fff8000UL+((CvmWord)cell << 32);
        if (kind == 7) word = 0x48307fff7fff8000UL;             /* a sum in between */
        if (kind >= 5 && pick(3)) {
            kind = 7;
            word = (pick(3) ? pick(2) ? 0x402b80008000UL : 0x404b80008000UL : 0x400b80008000UL)
                << 16 | 0x8000UL;
            word += (CvmWord)cell << 32;
            word += (CvmWord)pick(4) << 16;
            word += pick(6);
        }
        for (length = kind == 7 ? 1 : 1+pick(12); length && n < MOST; --length) {
            code[n++].limb[0] = word;
            if (kind < 3) code[n++].limb[0] = pick(9) ? 5 : 6;
        }
    }
    t.used = 1+pick(8);
    for (i = 0; i < t.used; ++i) {
        t.stack[i] = pick(6) ? wide() : pointer(STATE,i);
        if (i > 1 && !pick(3) && t.stack[i-1].kind == CVM_FELT && t.stack[i-2].kind == CVM_FELT) {
            t.stack[i].kind = CVM_FELT;             /* a sum that holds */
            felt_add(&t.stack[i].as.f,&t.stack[i-1].as.f,&t.stack[i-2].as.f);
        }
        if (!pick(9)) t.stack[i].kind = CVM_EMPTY;
    }
    t.start.ap = pick(5) ? t.used : pick((unsigned)t.used+3);
    t.start.fp = pick(9) ? pick(3) : t.start.ap;
    memset(hints,0,sizeof hints);
    hint_count = pick(3);
    for (i = 0; i < hint_count; ++i) {
        hints[i].pc = i ? hints[0].pc+pick((unsigned)(n-hints[0].pc)) : pick((unsigned)n);
        hints[i].kind = CVM_SYSCALL;
        hints[i].args[0].kind = CVM_ADD_IMM;
    }
    p = cvm_program(code,n+(k%100 == 37));
    assert(p);
    h = cvm_hints(p,hints,hint_count);
    assert(h);
    caps[0] = n+1;
    caps[1] = pick(2) ? STACK : t.used+pick(MOST);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    every_way(side,&t,h,n);
    if (k%100 == 37) with_long_table(side,&t,hints,hint_count);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Do steps without a fault run together? Else nothing here compares anything. */
static void together(void)
{
#if defined(CVM_BLAKE_WIDTH) && CVM_BLAKE_WIDTH >= 8
    static Side s;
    static Input t;
    size_t caps[SEGMENTS] = {MOST,STACK,8,16*MOST,8*MOST,1};
    Felt code[MOST];
    CvmProgram *p;
    unsigned i;
    int chain;
    for (chain = 0; chain < 2; ++chain) {
        memset(code,0,sizeof code);
        memset(&t,0,sizeof t);
        t.used = 2+3*MOST;
        t.start.ap = 2+2*MOST;
        t.stack[0] = pointer(STATE,0);
        t.stack[1] = number();
        for (i = 0; i < 8; ++i) t.state[i] = number();
        for (i = 0; i < 16*MOST; ++i) t.message[i] = number();
        for (i = 0; i < MOST; ++i) {
            code[i].limb[0] = 0x880b000080008001UL+((CvmWord)(2+i) << 16)+
                ((CvmWord)(32768+2+MOST+i) << 32);
            t.stack[2+i] = chain && i ? pointer(DIGEST,8*(i-1)) : pointer(STATE,0);
            t.stack[2+MOST+i] = pointer(MESSAGE,16*i);
            t.stack[2+2*MOST+i] = pointer(DIGEST,8*i);
        }
        p = cvm_program(code,MOST);
        assert(p);
        s.vm = cvm_new(p,caps,SEGMENTS,3);
        assert(s.vm);
        begin(&s,&t);
        assert(cvm_blake_run(s.vm,MOST,NULL,NULL) == CVM_BLAKE_WIDTH);
        assert(s.vm->r.pc.off == CVM_BLAKE_WIDTH && s.vm->blakes == CVM_BLAKE_WIDTH);
        cvm_free(s.vm);
        cvm_program_free(p);
        joined += CVM_BLAKE_WIDTH;
    }
#endif
}

/* The same digest again changes nothing, also not what lies behind it. Another
 * one is a conflict. */
static void again(void)
{
    static Input t;
    const size_t caps[SEGMENTS] = {2,STACK,8,16*MOST,9,1};
    Felt code[2];
    CvmProgram *p;
    CvmAddr a;
    Side s;
    int same;
    memset(code,0,sizeof code);
    code[0].limb[0] = code[1].limb[0] = 0x800b000080008001UL+(2UL << 16)+(32771UL << 32);
    p = cvm_program(code,2);
    assert(p);
    s.vm = cvm_new(p,caps,SEGMENTS,3);
    assert(s.vm);
    for (same = 0; same < 2; ++same) {
        memset(&t,0,sizeof t);
        t.used = 5;
        t.start.ap = 4;
        t.stack[1] = number();
        t.stack[2] = pointer(STATE,0);
        t.stack[3] = pointer(MESSAGE,0);
        t.stack[4] = pointer(DIGEST,0);
        for (a.off = 0; a.off < 8; ++a.off) t.state[a.off] = number();
        for (a.off = 0; a.off < 16; ++a.off) t.message[a.off] = number();
        begin(&s,&t);
        a.seg = DIGEST;
        a.off = same ? 8 : 5;
        assert(!cvm_write(s.vm,a,pointer(1,0)));
        assert(cvm_step(s.vm) == (same ? CVM_OK : CVM_CONFLICT));
        assert(s.vm->blakes == (size_t)same && cvm_size(s.vm,DIGEST) == (same ? 9U : 6U));
        if (!same) continue;
        assert(cvm_step(s.vm) == CVM_OK && s.vm->blakes == 2 && s.vm->r.pc.off == 2);
        assert(cvm_size(s.vm,DIGEST) == 9 && cvm_read(s.vm,a).kind == CVM_PTR);
        /* Now another message, and with it another digest. */
        s.vm->r.pc.off = 1;
        s.vm->segments[MESSAGE].data[3].as.f.limb[0] ^= 1;
        assert(cvm_step(s.vm) == CVM_CONFLICT && s.vm->blakes == 2);
    }
    cvm_free(s.vm);
    cvm_program_free(p);
}

/* [ap] = [[fp-1]], [ap] = [ap-1], [ap] = [ap-1]+1, each with AP++.
 * Direct operands, duplicate reads and the pointer target all live in one
 * sparse stack. Every split of the trace must count their union once. */
static void stack_holes(void)
{
    static const Felt code[] = {
        {{0x480280007fff8000UL,0,0,0}}, {{0x48127fff7fff8000UL,0,0,0}},
        {{0x482480017fff8000UL,0,0,0}}, {{1,0,0,0}}
    };
    static const size_t caps[] = {5,8193};
    static unsigned char seen[8194];
    unsigned char whole[2] = {0,0};
    size_t counts[2] = {0,0}, split, done;
    CvmProgram *p;
    Cvm *v;
    CvmRegs rows[3], start;
    CvmTouch touches;
    CvmAddr at;
    CvmValue zero = {CVM_FELT, {{{0,0,0,0}}}};
    p = cvm_program(code,4);
    assert(p);
    v = cvm_new(p,caps,2,0);
    assert(v);
    touches.seen = seen;
    touches.count = counts;
    touches.whole = whole;
    at.seg = 1;
    at.off = 0;
    assert(!cvm_write(v,at,pointer(1,caps[1]-1)));
    at.off = caps[1]-1;
    assert(!cvm_write(v,at,zero));
    memset(&start,0,sizeof start);
    start.ap = 3;
    start.fp = 1;
    cvm_start(v,start);
    assert(!cvm_run(v,3,NULL,rows,&done,0) && done == 3);
    for (split = 0; split <= done; ++split) {
        assert(!cvm_touch_rows(v,&touches,rows,split));
        assert(!cvm_touch_rows(v,&touches,rows+split,done-split));
        /* The touched cells are 0,1 (arguments), 3,4,5 and 8192. */
        assert(cvm_touch_holes(v,&touches,2) == caps[1]-6);
        assert(cvm_touch_holes(v,&touches,0) == 0);
        assert(cvm_touch_holes(v,&touches,2) == caps[1]-2);
    }
    cvm_free(v);
    cvm_program_free(p);
}

/* Cross from a solved addend into a hinted conditional jump. A call
 * and a return surround an indirect read. The AP gap on the
 * untaken edge makes the indirect read fail. Check every budget and PC cut in each case. */
static void mixed_meter(void)
{
    static const size_t caps[SEGMENTS] = {14,STACK,8,16*MOST,1,1};
    static const CvmWord words[] = {
        0x4824800180007fffUL,1,       /* [ap-1] = [ap] + 1, ap++ */
        0x0a0680017fff8000UL,4,       /* [ap] from hint, jnz to 6, ap++ */
        0x040780017fff7fffUL,2,       /* ap += 2 */
        0x1104800180018000UL,4,       /* call 10 */
        0x010780017fff7fffUL,4,       /* jump to 12 */
        0x480280007ffa8000UL,         /* [ap] = [[fp-6]], ap++ */
        0x208b7fff7fff7ffeUL,         /* ret */
        0x040780017fff7fffUL,2        /* ap += 2 */
    };
    static Side side[2];
    static Input t;
    CvmHint hint;
    Felt code[14];
    CvmProgram *p;
    CvmHints *h;
    unsigned i;
    memset(code,0,sizeof code);
    for (i = 0; i < 14; ++i) code[i].limb[0] = words[i];
    p = cvm_program(code,14);
    assert(p);
    memset(&hint,0,sizeof hint);
    hint.pc = 2;
    hint.kind = CVM_LT;
    hint.args[0].kind = CVM_DEREF;
    hint.args[0].a.offset = -1;
    hint.args[1].kind = CVM_IMM;
    hint.args[1].imm.limb[0] = 5;
    h = cvm_hints(p,&hint,1);
    assert(h);
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0] = pointer(STATE,0);
    t.stack[1].kind = t.state[0].kind = CVM_FELT;
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.stack[1].as.f.limb[0] = 3;
    every_way(side,&t,h,14);
    assert(!side[0].status && side[0].done == 7);
    t.stack[1].as.f.limb[0] = 8;
    every_way(side,&t,h,14);
    assert(side[0].status && side[0].done == 4);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Three nested calls tail-return through distinct PCs. Stop at every
 * boundary and check a truncated outer frame as well as a valid exit. */
static void return_chain(void)
{
    static const size_t caps[SEGMENTS] = {10,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[10];
    CvmProgram *p;
    CvmHints *h;
    unsigned i;
    memset(code,0,sizeof code);
    for (i = 0; i < 9; i += 3) {
        code[i].limb[0] = 0x1104800180018000UL;
        code[i+1].limb[0] = 3;
        code[i+2].limb[0] = 0x208b7fff7fff7ffeUL;
    }
    code[9] = code[2];
    p = cvm_program(code,10);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == CVM_CALL && h->ops[9] == CVM_RET);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0].kind = t.stack[1].kind = CVM_PTR;
    t.stack[0].as.p.seg = 1;
    t.stack[1].as.p.off = 10;
    every_way(side,&t,h,10);
    assert(!side->status && side->done == 7);
    t.stack[1].kind = CVM_FELT;
    every_way(side,&t,h,10);
    assert(side->status && side->done == 6);

    /* Recursive returns can keep landing on the same instruction.
     * Every frame must still consume its own step. */
    t.start.pc.off = 9;
    t.start.ap = t.start.fp = t.used = 6;
    for (i = 0; i < 6; i += 2) {
        t.stack[i] = pointer(1,i);
        t.stack[i+1] = pointer(0,i ? 9 : 10);
    }
    every_way(side,&t,h,10);
    assert(!side->status && side->done == 3);
    t.stack[1].kind = CVM_FELT;
    every_way(side,&t,h,10);
    assert(side->status && side->done == 2);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* [ap] = [ap-2] + 0, ap++ then jnz through [ap-1], ap++.
 * The jump alone reads the dummy [fp-1]. The zero case falls through
 * to an AP advance. A pointer to offset zero still takes the jump. */
static void appended_branch(void)
{
    static const size_t caps[SEGMENTS] = {6,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[6];
    CvmProgram *p;
    CvmHints *h;
    unsigned i;
    memset(code,0,sizeof code);
    code[0].limb[0] = 0x482480017ffe8000UL;
    code[2].limb[0] = 0x0a0680017fff7fffUL;
    code[3].limb[0] = 4;
    code[4].limb[0] = 0x040780017fff7fffUL;
    code[5].limb[0] = 1;
    p = cvm_program(code,6);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == OP_BUMP && h->ops[2] == CVM_BRANCH);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0].kind = t.stack[1].kind = CVM_FELT;
    every_way(side,&t,h,6);
    assert(!side->status && side->done == 3 && side->vm->r.ap == 5);
    t.stack[0].as.f.limb[2] = 1;
    every_way(side,&t,h,6);
    assert(!side->status && side->done == 2 && side->vm->r.ap == 4);
    t.stack[0] = pointer(STATE,0);
    every_way(side,&t,h,6);
    assert(!side->status && side->done == 2 && side->vm->r.ap == 4);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* A leaf, then a call whose first instruction branches on a caller
 * argument. Keep the return frame observable on both sides of a cut. */
static void call_targets(void)
{
    static const size_t caps[SEGMENTS] = {10,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[10];
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    unsigned i;
    memset(code,0,sizeof code);
    code[0].limb[0] = 0x1104800180018000UL;
    code[1].limb[0] = 5;
    code[2] = code[0];
    code[3].limb[0] = 4;
    code[4].limb[0] = 0x208b7fff7fff7ffeUL;
    code[5] = code[8] = code[9] = code[4];
    code[6].limb[0] = 0x20780017fff7ffdUL;
    code[7].limb[0] = 3;
    p = cvm_program(code,10);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == OP_LEAF && h->ops[2] == CVM_CALL);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0] = pointer(1,0);
    t.stack[1] = pointer(0,10);
    every_way(side,&t,h,10);
    assert(!side->status && side->done == 6);
    /* Enter the second call with a zero branch operand instead. */
    t.start.pc.off = 2;
    t.used = t.start.ap = 3;
    t.stack[2].kind = CVM_FELT;
    every_way(side,&t,h,10);
    assert(!side->status && side->done == 4);
    t.start.pc.off = 0;
    t.used = t.start.ap = 2;
    cvm_hints_free(h);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_LT;
    hint.args[0].kind = hint.args[1].kind = CVM_IMM;
    for (i = 5; i <= 6; ++i) {
        hint.pc = i;
        h = cvm_hints(p,&hint,1);
        assert(h && h->ops[i == 5 ? 0 : 2] == CVM_CALL);
        every_way(side,&t,h,10);
        cvm_hints_free(h);
    }
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_program_free(p);
}

/* An adjustment terminates a group after one preceding append.
 * Check both edges of the back jump and an intervening hint. */
static void tested_adjustment(void)
{
    static const size_t caps[SEGMENTS] = {6,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    Felt code[6], one = {{1,0,0,0}}, two = {{2,0,0,0}};
    unsigned i;
    memset(code,0,sizeof code);
    code[0].limb[0] = 0x480680017fff8000UL;
    code[1] = two;
    code[2].limb[0] = 0x482480017fff8000UL;
    felt_neg(&code[3],&one);
    code[4].limb[0] = 0x20680017fff7fffUL;
    felt_neg(&code[5],&two);
    p = cvm_program(code,6);
    assert(p);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0].kind = t.stack[1].kind = CVM_FELT;
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[2] == OP_TEST && h->ops[4] == CVM_BRANCH);
    every_way(side,&t,h,6);
    assert(!side->status && side->done == 5 && side->vm->r.ap == 5);
    /* The jump also reads [fp-1]. Alone it fails if that is empty or outside of the stack. */
    t.start.pc.off = 2;
    t.used = t.start.ap = 3;
    t.stack[0].as.f = t.stack[2].as.f = two;
    t.stack[2].kind = CVM_FELT;
    t.stack[1].kind = CVM_EMPTY;
    every_way(side,&t,h,6);
    assert(side->status == CVM_MISSING && side->done == 1);
    t.start.fp = 0;
    every_way(side,&t,h,6);
    assert(side->status && side->done == 1);
    t.start.fp = 2;
    memset(&t.stack[0].as.f,0,sizeof(Felt));
    t.stack[1].kind = CVM_FELT;
    /* Enter at the adjustment. Nothing else reads its input. */
    t.start.pc.off = 2;
    t.used = t.start.ap = 3;
    t.stack[2] = t.stack[1];
    t.stack[2].as.f.limb[0] = 1;
    every_way(side,&t,h,6);
    assert(!side->status && side->done == 2);
    t.start.pc.off = 0;
    t.used = t.start.ap = 2;
    cvm_hints_free(h);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_LT;
    hint.args[0].kind = hint.args[1].kind = CVM_IMM;
    hint.pc = 4;
    h = cvm_hints(p,&hint,1);
    assert(h && h->ops[2] == OP_BUMP && h->ops[4] >= OP_HINT);
    every_way(side,&t,h,6);
    cvm_hints_free(h);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_program_free(p);
}

/* A guarded append followed by an ordinary relative jump through
 * [ap-3]. Only the jump reads stack cell zero. Its deferred row
 * needs the AP after the append, even at the first compacted slot. */
static void deferred_meter(void)
{
    static const size_t caps[SEGMENTS] = {3,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[3];
    CvmProgram *p;
    CvmHints *h;
    unsigned i;
    memset(code,0,sizeof code);
    code[0].limb[0] = 0x480680017fff8000UL;
    code[1].limb[0] = 7;
    code[2].limb[0] = 0x01137ffd7fff7fffUL;
    p = cvm_program(code,3);
    assert(p && p->plan[2].kind == CVM_PLAIN);
    h = cvm_hints(p,NULL,0);
    assert(h);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0].kind = t.stack[1].kind = CVM_FELT;
    t.stack[0].as.f.limb[0] = 1;
    every_way(side,&t,h,3);
    assert(!side->status && side->done == 2);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Two runs of [ap] = [[fp-2]+i], ap++, for i = 0..3. A syscall
 * splits the first run. Repeating the same source range must count
 * each nonbuiltin cell once, even across that hint barrier. */
static void indirect_meter(void)
{
    static const size_t caps[SEGMENTS] = {8,STACK,8,16*MOST,3,1};
    static Side side[2];
    static Input t;
    Felt code[8];
    CvmHint hint;
    CvmProgram *p;
    CvmHints *h;
    unsigned i;
    memset(code,0,sizeof code);
    for (i = 0; i < 8; ++i)
        code[i].limb[0] = 0x480280007ffe8000UL+((CvmWord)(i%4) << 32);
    p = cvm_program(code,8);
    assert(p && p->plan[0].argument == 4 && p->plan[4].argument == 4);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_SYSCALL;
    hint.pc = 2;
    hint.args[0].kind = CVM_DEREF;
    hint.args[0].a.fp = 1;
    hint.args[0].a.offset = -2;
    h = cvm_hints(p,&hint,1);
    assert(h);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0] = pointer(STATE,2);
    for (i = 0; i < 8; ++i) {
        t.state[i].kind = CVM_FELT;
        t.state[i].as.f.limb[0] = i;
    }
    every_way(side,&t,h,8);
    assert(!side->status && side->done == 8 && side->calls == 1 && side->seen[0].done == 2);

    /* A gap leaves a partial load. The uncommitted suffix has no marks. */
    t.state[5].kind = CVM_EMPTY;
    every_way(side,&t,h,8);
    assert(side->status == CVM_MISSING && side->done == 3);

    /* The next source is the previous destination on the same stack. */
    t.stack[0] = pointer(1,1);
    t.stack[1] = t.state[2];
    every_way(side,&t,h,8);
    assert(!side->status && side->done == 8);

    /* Reverse direction into a three-cell segment. The fourth store
     * fails without losing marks for the three committed stores. */
    t.stack[0] = pointer(DIGEST,0);
    t.used = 6;
    for (i = 0; i < 4; ++i) t.stack[2+i] = t.state[i];
    every_way(side,&t,h,8);
    assert(side->status == CVM_LIMIT && side->done == 3 && *side->vm->full == DIGEST);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Repeated arithmetic inside a mixed block. Cut the group at every stop,
 * including immediate data. Check trace rows and stack marks on a narrow
 * stack, across a word carry, and with a hint in the middle of the run. */
static void arithmetic_spans(void)
{
    static const CvmWord op[] = {
        0x482480017fff8000UL, 0x484480017fff8000UL, /* [ap-1] op 3 */
        0x48307ffe7fff8000UL, 0x48507ffe7fff8000UL  /* [ap-1] op [ap-2] */
    };
    size_t caps[SEGMENTS] = {0,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[20];
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    size_t i, j, n, k;
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_SYSCALL;
    hint.args[0].kind = CVM_ADD_IMM;
    t.strict = 1;
    t.start.ap = t.used = 3;
    t.start.fp = 1;
    t.stack[0] = pointer(STATE,0);
    t.stack[1].kind = CVM_FELT;
    t.stack[1].as.f.limb[0] = 7;
    for (i = 0; i < sizeof op/sizeof op[0]; ++i) {
        memset(code,0,sizeof code);
        for (j = n = 0; j < 8; ++j) {
            code[n++].limb[0] = op[i];
            if (i < 2) code[n++].limb[0] = 3;
        }
        code[n++].limb[0] = 0x48127fff7fff8000UL;
        code[n++].limb[0] = 0x482480017fff8000UL;
        code[n++].limb[0] = 9;
        caps[0] = n;
        p = cvm_program(code,n);
        assert(p && p->plain_ops && p->plain_ops[0] == OP_REPEAT);
        for (k = 0; k < 3; ++k) {
            hint.pc = i < 2 ? 6 : 3;
            h = cvm_hints(p,&hint,k == 2);
            assert(h && (h->ops[0] == OP_REPEAT) == (k != 2));
            caps[1] = k == 1 ? 8 : STACK;
            for (j = 0; j < 2; ++j) {
                side[j].vm = cvm_new(p,caps,SEGMENTS,0);
                assert(side[j].vm);
            }
            memset(&t.stack[2],0,sizeof t.stack[2]);
            t.stack[2].kind = CVM_FELT;
            t.stack[2].as.f.limb[0] = ULONG_MAX-7;
            every_way(side,&t,h,n);
            if (!k) {
                /* If the optional tag allocation fails, the older driver
                 * must still obey the same budget, stop and trace rules. */
                unsigned char *tags = p->plain_ops;
                p->plain_ops = NULL;
                every_way(side,&t,h,n);
                p->plain_ops = tags;
            }
            t.stack[2] = pointer(STATE,ULONG_MAX-7);
            every_way(side,&t,h,n);
            t.stack[2].kind = CVM_EMPTY;
            every_way(side,&t,h,n);
            for (j = 0; j < 2; ++j) cvm_free(side[j].vm);
            cvm_hints_free(h);
        }
        cvm_program_free(p);
    }
}

/* Alternate target segments so no two reads share a pointer slot.
 * The mark for a target on the stack can alias the pointer itself.
 * Nonbuiltin visits must count once, including after the first store. */
static void indirect_targets(void)
{
    static const size_t caps[SEGMENTS] = {4,STACK,8,16*MOST,3,1};
    static const Felt code[] = {
        {{0x480280007ffd8000UL,0,0,0}}, {{0x480280007ffe8000UL,0,0,0}},
        {{0x480280007fff8000UL,0,0,0}}, {{0x480280007ffe8000UL,0,0,0}}
    };
    static Side side[2];
    static Input t;
    CvmProgram *p;
    CvmHints *h;
    size_t i;
    p = cvm_program(code,4);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h);
    for (i = 0; i < 4; ++i) assert(h->ops[i] == CVM_INDIRECT && !p->plan[i].argument);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm && !cvm_bind(side[i].vm,DIGEST,CVM_RANGE128));
    }
    t.start.fp = 3;
    t.start.ap = t.used = 4;
    t.stack[0] = pointer(1,3);
    t.stack[1] = pointer(STATE,7);
    t.stack[2] = pointer(0,2);
    t.stack[3].kind = CVM_FELT;
    t.stack[3].as.f.limb[0] = 17;
    t.state[7] = t.stack[3];
    every_way(side,&t,h,4);
    assert(!side->status && side->done == 4);
    t.stack[0] = pointer(1,0);
    t.stack[2] = pointer(DIGEST,0);
    t.written = 1;
    t.state[7].kind = CVM_EMPTY;
    t.stack[5] = t.stack[3];
    t.used = 6;
    every_way(side,&t,h,4);
    assert(!side->status && side->done == 4);
    t.stack[7] = t.stack[5];
    ++t.stack[7].as.f.limb[0];
    t.used = 8;
    every_way(side,&t,h,4);
    assert(side->status && side->done == 3);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Mixed single and double words, FP and AP reads and dependencies on
 * earlier outputs. Exercise every budget and stop, including literals.
 * Neither a missing source in the middle nor a failing adjustment may
 * publish a later write or mark. */
static void prepared_appends(void)
{
    static const size_t caps[SEGMENTS] = {10,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    static const Felt code[] = {
        {{0x480a7ffc7fff8000UL,0,0,0}}, /* [fp-4] */
        {{0x48127fff7fff8000UL,0,0,0}}, /* [ap-1] */
        {{0x480680017fff8000UL,0,0,0}}, {{9,0,0,0}},
        {{0x480a7ffd7fff8000UL,0,0,0}}, /* [fp-3] */
        {{0x482480017fff8000UL,0,0,0}}, {{1,0,0,0}},
        {{0x48127ffe7fff8000UL,0,0,0}}, /* [ap-2] */
        {{0x480680017fff8000UL,0,0,0}}, {{11,0,0,0}}
    };
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    size_t i;
    p = cvm_program(code,10);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == OP_RUN+8*4+2 && h->ops[1] == OP_AP);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 4;
    for (i = 0; i < 4; ++i) t.stack[i] = number();
    t.strict = 1;
    every_way(side,&t,h,10);
    assert(!side->status && side->done == 7 && side->vm->r.ap == 11);
    t.stack[1].kind = CVM_EMPTY;
    every_way(side,&t,h,10);
    assert(side->status == CVM_MISSING && side->done == 3);
    t.stack[1] = pointer(STATE,ULONG_MAX);
    every_way(side,&t,h,10);
    assert(side->status == CVM_ADDRESS && side->done == 4);
    t.stack[1] = number();
    t.start.pc.off = 1;
    every_way(side,&t,h,10);
    t.start.pc.off = 0;
    t.start.ap = STACK-4;
    every_way(side,&t,h,10);
    t.start.ap = 4;
    t.start.fp = 3;
    every_way(side,&t,h,10);
    t.start.fp = 4;
    t.stack[4] = number();
    t.used = 5;
    every_way(side,&t,h,10);
    t.used = 4;
    cvm_hints_free(h);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_LT;
    hint.args[0].kind = hint.args[1].kind = CVM_IMM;
    hint.pc = 4;
    h = cvm_hints(p,&hint,1);
    assert(h && h->ops[0] == OP_RUN+2 && h->ops[4] >= OP_HINT);
    every_way(side,&t,h,10);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Exercise the maximum literal count, AP operands that read the
 * prior result, and a frame slot used only by the final copy. Before
 * that copy commits, [fp-1] is checked but has no access mark. */
static void packed_appends(void)
{
    enum { WORDS = 2*CVM_RUN_MAX };
    static const size_t caps[SEGMENTS] = {WORDS,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[WORDS];
    CvmAddr stop;
    CvmProgram *p;
    CvmHints *h;
    size_t i, copy;
    int way;

    memset(code,0,sizeof code);
    t.start.ap = t.start.fp = t.used = 3;
    t.stack[1].kind = t.stack[2].kind = CVM_FELT;
    t.stack[1].as.f.limb[0] = 16;
    stop.seg = 0;
    for (copy = 0; copy < 2; ++copy) {
        for (i = 0; i < CVM_RUN_MAX; ++i) {
            code[2*i].limb[0] = i%2 ? 0x482480017fff8000UL : 0x482680017ffe8000UL;
            code[2*i+1].limb[0] = 1;
        }
        if (copy) code[WORDS-2].limb[0] = 0x480680017fff8000UL;
        p = cvm_program(code,WORDS);
        assert(p);
        h = cvm_hints(p,NULL,0);
        assert(h && h->ops[0] == OP_RUN+8*(CVM_RUN_MAX-3)+1);
        for (i = 0; i < CVM_RUN_MAX; ++i) {
            assert((h->prepared[i].code >> 3) == (int)i+1);
            if (copy && i == CVM_RUN_MAX-1) assert(h->prepared[i].delta == 127);
            else assert(h->prepared[i].delta == (i%2 ? 127+i : 126));
        }
        for (i = 0; i < 2; ++i) {
            side[i].vm = cvm_new(p,caps,SEGMENTS,0);
            assert(side[i].vm);
        }
        /* Budget by instruction, stop by word, including literals. */
        for (way = 0; way < WAYS; ++way) {
            for (i = 0; i <= CVM_RUN_MAX; ++i) both(side,&t,h,way,i,NULL);
            for (stop.off = 0; stop.off <= WORDS; ++stop.off)
                both(side,&t,h,way,CVM_RUN_MAX,&stop);
        }
        assert(!side->status && side->done == CVM_RUN_MAX);
        assert(side->vm->r.pc.off == WORDS);
        for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
        cvm_hints_free(h);
        cvm_program_free(p);
    }
}

/* Bulk moves must read a hole before writing anything beyond it. In
 * the AP case a short seed feeds the rest of the same run. In the FP
 * case the entire source is disjoint even when AP skips locals. */
static void prepared_moves(void)
{
    static const size_t caps[SEGMENTS] = {MOST,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[MOST];
    CvmProgram *p;
    CvmHints *h;
    unsigned mode, i;
    for (mode = 0; mode < 2; ++mode) {
        memset(code,0,sizeof code);
        memset(&t,0,sizeof t);
        for (i = 0; i < MOST; ++i) {
            code[i].limb[0] = mode ? 0x480a7fff7fff8000UL-((CvmWord)(MOST-1-i) << 32)
                                   : 0x48127ffd7fff8000UL;
            t.stack[i] = i%3 ? number() : pointer(STATE,i);
        }
        t.used = t.start.fp = t.start.ap = MOST;
        p = cvm_program(code,MOST);
        assert(p);
        h = cvm_hints(p,NULL,0);
        assert(h && h->ops[0] == OP_MOVE+MOST-3);
        for (i = 0; i < 2; ++i) {
            side[i].vm = cvm_new(p,caps,SEGMENTS,0);
            assert(side[i].vm);
        }
        every_way(side,&t,h,MOST);
        assert(!side->status && side->done == MOST);
        t.stack[MOST-2].kind = CVM_EMPTY;
        every_way(side,&t,h,MOST);
        assert(side->status == CVM_MISSING && side->done == (mode ? MOST-2 : 1));
        t.stack[MOST-2] = number();
        t.start.ap = mode ? STACK-7 : MOST;
        t.start.fp = mode ? MOST : 0;
        every_way(side,&t,h,MOST);
        for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
        cvm_hints_free(h);
        cvm_program_free(p);
    }
}

/* Exceed a byte tag's run length and double a three-cell seed.
 * Check every cut, a missing source and a hint inside the span. */
static void prepared_period(void)
{
    enum { LENGTH = 37 };
    static const size_t caps[SEGMENTS] = {LENGTH,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[LENGTH];
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint, *many;
    unsigned i;

    memset(code,0,sizeof code);
    for (i = 0; i < LENGTH; ++i) code[i].limb[0] = 0x48127ffd7fff8000UL;
    t.stack[0] = pointer(STATE,2);
    t.stack[1] = number();
    t.stack[2] = number();
    t.used = t.start.fp = t.start.ap = 3;
    p = cvm_program(code,LENGTH);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == OP_PERIOD);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    every_way(side,&t,h,LENGTH);
    assert(!side->status && side->done == LENGTH);
    t.stack[1].kind = CVM_EMPTY;
    every_way(side,&t,h,LENGTH);
    assert(side->status == CVM_MISSING && side->done == 1);
    t.stack[1] = number();
    cvm_hints_free(h);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_SYSCALL;
    hint.pc = 17;
    hint.args[0].kind = CVM_ADD_IMM;
    hint.args[0].a.fp = 1;
    h = cvm_hints(p,&hint,1);
    assert(h && h->ops[0] != OP_PERIOD && h->ops[17] >= OP_HINT);
    every_way(side,&t,h,LENGTH);
    cvm_hints_free(h);
    /* More hints than two bytes can count stand before the period. Both
     * endpoints of the remaining, unhinted period are still equal. */
    many = calloc(USHRT_MAX+1U,sizeof *many);
    assert(many);
    hint.pc = 0;
    for (i = 0; i <= USHRT_MAX; ++i) many[i] = hint;
    h = cvm_hints(p,many,USHRT_MAX+1U);
    free(many);
    assert(h && h->bounds[1] == USHRT_MAX+1U && h->ops[1] == OP_PERIOD);
    t.start.pc.off = 1;
    every_way(side,&t,h,LENGTH);
    assert(!side->status && side->done == LENGTH-1);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* The deepest encoded negative displacement on both bases. A small
 * FP misses the whole-run guard, yet the AP load at entry is valid.
 * A stop behind entry must not shorten the selected prefix. */
static void prepared_depth(void)
{
    static const size_t caps[SEGMENTS] = {CVM_RUN_MAX+1,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[CVM_RUN_MAX+1];
    CvmProgram *p;
    CvmHints *h;
    size_t i;

    memset(code,0,sizeof code);
    for (i = 1; i <= CVM_RUN_MAX; ++i)
        code[i].limb[0] = i%2 ? 0x48127f807fff8000UL : 0x480a7f807fff8000UL;
    p = cvm_program(code,CVM_RUN_MAX+1);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[1] == OP_RUN+8*(CVM_RUN_MAX-3)+7);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.pc.off = 1;
    t.used = t.start.ap = t.start.fp = 128;
    for (i = 0; i < t.used; ++i) t.stack[i] = number();
    every_way(side,&t,h,CVM_RUN_MAX+1);
    assert(side->status == CVM_OK && side->done == CVM_RUN_MAX);
    /* AP and FP both read stack zero before AP reaches the hole.
     * The two committed copies and only their marks must survive. */
    t.stack[2].kind = CVM_EMPTY;
    every_way(side,&t,h,CVM_RUN_MAX+1);
    assert(side->status == CVM_MISSING && side->done == 2);
    t.stack[2].kind = CVM_FELT;
    t.start.fp = 2;
    every_way(side,&t,h,CVM_RUN_MAX+1);
    assert(side->done == 1);
    t.start.fp = 128;
    t.start.ap = STACK-5;
    every_way(side,&t,h,CVM_RUN_MAX+1);
    assert(side->done == 5 && side->status == CVM_LIMIT);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Pin the tag layout in formal/Guards.lean to actual tables. Test
 * every length including both neighbours of the 3..11 interval,
 * with and without a hint. All three inputs are stack operands,
 * and the destination aliases the first addend. */
static void calculation_tags(void)
{
    static const size_t caps[SEGMENTS] = {CVM_CALC_MAX+1,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    Felt code[CVM_CALC_MAX+1];
    size_t i, n, taken, hinted;

    assert(OP_AP == 11 && OP_ARITH == 16 && CVM_EQUATION == 8);
    assert(OP_CALC == 236 && OP_HINT == 245 && OP_WITNESS == 246 &&
           OP_FUSED == 255 && CVM_CALC_MAX == 11);
    memset(code,0,sizeof code);
    for (i = 0; i <= CVM_CALC_MAX; ++i) code[i].limb[0] = 0x402b7ffe7fff7fffUL;
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0].kind = t.stack[1].kind = CVM_FELT;
    t.stack[1].as.f.limb[0] = 1;
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_LT;
    hint.args[1].imm.limb[0] = 1;
    for (n = 2; n <= CVM_CALC_MAX+1; ++n) {
        p = cvm_program(code,n);
        assert(p);
        for (i = 0; i < 2; ++i) {
            side[i].vm = cvm_new(p,caps,SEGMENTS,0);
            assert(side[i].vm);
        }
        for (hinted = 0; hinted < 2; ++hinted) {
            h = cvm_hints(p,&hint,hinted);
            assert(h);
            taken = n > CVM_CALC_MAX ? CVM_CALC_MAX : n;
            if (n < 3) assert(h->ops[0] == (hinted ? OP_HINT : CVM_EQUATION));
            else assert(h->ops[0] == (hinted ? OP_WITNESS : OP_CALC)+taken-3);
            for (i = 1; i < n; ++i) assert(h->ops[i] == CVM_EQUATION);
            every_way(side,&t,h,n);
            assert(!side->status && side->done == n);
            cvm_hints_free(h);
        }
        for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
        cvm_program_free(p);
    }
}

/* A division hint proposes [ap] and [ap+1]. Multiply, send two
 * operands to a range segment, check the sum, append an adjustment
 * and check it in place. The final missing addend needs the ordinary
 * inverse path after six successful arithmetic steps. */
static void prepared_arithmetic(void)
{
    static const CvmWord words[] = {
        0x4844800180008002UL, 2,      /* [ap+2] = [ap]*2, ap++ */
        0x480280007ffd8000UL,         /* [ap] = [[fp-3]], ap++ */
        0x480280017ffd8000UL,         /* [ap] = [[fp-3]+1], ap++ */
        0x40317ffe7fff7ffeUL,         /* [fp-2] = [ap-1]+[ap-2] */
        0x482480017ffe8000UL, 1,      /* [ap] = [ap-2]+1, ap++ */
        0x404480017fff7fffUL, 1,      /* [ap-1] = [ap-1]*1 */
        0x4824800180007fffUL, 1       /* [ap-1] = [ap]+1, ap++ */
    };
    static const size_t caps[SEGMENTS] = {11,STACK,8,16*MOST,2,1};
    static Side side[2];
    static Input t;
    CvmHint hint[2];
    Felt code[11];
    CvmProgram *p;
    CvmHints *h;
    size_t i;

    memset(code,0,sizeof code);
    for (i = 0; i < 11; ++i) code[i].limb[0] = words[i];
    p = cvm_program(code,11);
    assert(p);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm && !cvm_bind(side[i].vm,DIGEST,CVM_RANGE128));
    }
    t.start.ap = t.start.fp = t.used = 3;
    t.stack[0] = pointer(DIGEST,0);
    t.stack[1].kind = t.stack[2].kind = CVM_FELT;
    t.stack[1].as.f.limb[0] = 23;
    memset(hint,0,sizeof hint);
    hint[0].kind = CVM_DIVMOD;
    hint[0].args[0].kind = CVM_DEREF;
    hint[0].args[0].a.offset = -2;
    hint[0].args[1].imm.limb[0] = 2;
    hint[0].out[1].offset = 1;
    h = cvm_hints(p,hint,1);
    assert(h && h->ops[0] == OP_WITNESS+4);
    every_way(side,&t,h,11);
    assert(!side->status && side->done == 7 && side->vm->r.ap == 8);
    t.written = 1;
    every_way(side,&t,h,11);
    assert(side->status && side->done == 1);
    t.written = 0;
    t.stack[1].as.f.limb[2] = 1;
    every_way(side,&t,h,11);
    assert(side->status && side->done == 2);
    t.stack[1].as.f.limb[2] = 0;
    t.used = 6;
    t.stack[5].kind = CVM_FELT;
    every_way(side,&t,h,11);
    assert(side->status && !side->done && side->vm->segments[1].data[3].as.f.limb[0] == 11);
    t.used = 3;
    cvm_hints_free(h);

    /* The syscall sees the completed prefix and cuts the prepared span. */
    hint[1].pc = 5;
    hint[1].kind = CVM_SYSCALL;
    hint[1].args[0].kind = CVM_ADD_IMM;
    hint[1].args[0].imm.limb[0] = 7;
    hint[1].args[0].a.offset = -3;
    hint[1].args[0].a.fp = 1;
    h = cvm_hints(p,hint,2);
    assert(h && h->ops[0] == OP_WITNESS+1 && h->ops[5] == OP_HINT);
    every_way(side,&t,h,11);
    assert(!side->status && side->done == 7 && side->calls == 1 && side->seen[0].done == 4);
    assert(side->seen[0].at.seg == DIGEST && side->seen[0].at.off == 7);
    cvm_hints_free(h);

    /* Enter the same body with the quotient and remainder already present. */
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == OP_CALC+4);
    t.used = 5;
    t.stack[3].kind = t.stack[4].kind = CVM_FELT;
    t.stack[3].as.f.limb[0] = 11;
    t.stack[4].as.f.limb[0] = 1;
    every_way(side,&t,h,11);
    assert(!side->status && side->done == 7);
    ++t.stack[3].as.f.limb[0];
    every_way(side,&t,h,11);
    assert(side->status && side->done == 3);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* Check exact powers and nearby non-powers on both sides of each
 * runtime bound. A preassigned destination still uses the ordinary
 * field multiplication check, including on the reduction boundary. */
static void witness_products(void)
{
    static const Felt factors[] = {
        {{0,1,0,0}}, {{0,1UL<<59,0,0}}, {{0,0,1,0}},
        {{1,1,0,0}}, {{0,1UL<<59,1,0}}, {{0,0,1,1}},
        {{0,1UL<<58,0,0}}, {{0,0,2,0}}
    };
    static const unsigned shifts[] = {64,123,128,0,0,0,0,0};
    static const Felt inputs[] = {
        {{0,0,0,0}}, {{ULONG_MAX,0,0,0}}, {{ULONG_MAX,(1UL<<59)-1,0,0}},
        {{0,1UL<<59,0,0}}, {{0,(1UL<<59)+18,0,0}},
        {{ULONG_MAX,ULONG_MAX,0,0}}, {{0,0,1,0}}, {{0,0,0,0x0800000000000011UL}}
    };
    enum { COUNT = sizeof factors/sizeof *factors, WORDS = 2+2*COUNT };
    static const size_t caps[SEGMENTS] = {WORDS,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[WORDS];
    CvmProgram *p;
    CvmHints *h;
    size_t i, j;

    memset(code,0,sizeof code);
    code[0].limb[0] = 0x402780017fff7fffUL;
    for (i = 0; i < COUNT; ++i) {
        code[2+2*i].limb[0] = 0x484680017ffe8000UL;
        code[3+2*i] = factors[i];
    }
    p = cvm_program(code,WORDS);
    assert(p);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == OP_CALC+COUNT-2);
    for (i = 0; i < COUNT; ++i) assert(h->prepared[2+2*i].code == shifts[i]);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0].kind = t.stack[1].kind = CVM_FELT;
    for (i = 0; i < sizeof inputs/sizeof *inputs; ++i) {
        t.stack[0].as.f = inputs[i];
        every_way(side,&t,h,WORDS);
        assert(!side->status && side->done == COUNT+1);
        for (j = 0; j < COUNT; ++j) {
            Felt expected;
            felt_mul(&expected,inputs+i,factors+j);
            assert(!memcmp(expected.limb,side->vm->segments[1].data[2+j].as.f.limb,
                           sizeof expected.limb));
        }
    }
    t.used = 5;
    t.stack[4].kind = CVM_FELT;
    every_way(side,&t,h,WORDS);
    assert(side->status && side->done == 3);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* The three range witnesses use AP-relative op0 slots. Each AP++
 * changes the encoded displacement while keeping the pointer fixed.
 * Addresses cross offset zero, and the middle source uses FP. */
static void range_witnesses(void)
{
    static const Felt code[] = {
        {{0x402480017fff7fffUL,0,0,0}}, {{0,0,0,0}},
        {{0x48007fff7ffa7ffeUL,0,0,0}}, /* [ap-2] = [[ap-6]-1], ap++ */
        {{0x480180007ff97ffdUL,0,0,0}}, /* [fp-3] = [[ap-7]],   ap++ */
        {{0x480080017ff87ffaUL,0,0,0}}, /* [ap-6] = [[ap-8]+1], ap++ */
        {{0x402780017fff7fffUL,0,0,0}}, {{0,0,0,0}}
    };
    static Side side[2];
    static Input t;
    size_t caps[SEGMENTS] = {7,STACK,8,16*MOST,0,1};
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    size_t i, n;

    p = cvm_program(code,7);
    assert(p && p->plan[2].argument == 3);
    h = cvm_hints(p,NULL,0);
    assert(h && h->ops[0] == OP_CALC+2);
    t.start.fp = t.start.ap = t.used = 6;
    t.stack[0] = pointer(DIGEST,1);
    for (i = 2; i < 6; ++i) {
        t.stack[i].kind = CVM_FELT;
        t.stack[i].as.f.limb[0] = i;
    }
    for (n = 1; n <= 3; ++n) {
        caps[DIGEST] = n;
        for (i = 0; i < 2; ++i) {
            side[i].vm = cvm_new(p,caps,SEGMENTS,0);
            assert(side[i].vm && !cvm_bind(side[i].vm,DIGEST,CVM_RANGE128));
        }
        every_way(side,&t,h,7);
        if (n == 3) break;
        assert(side->status == CVM_LIMIT && side->done == 1+n);
        for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    }
    assert(!side->status && side->done == 5 && side->vm->r.ap == 9);
    for (i = 0; i < 3; ++i)
        assert(side->vm->segments[DIGEST].data[i].as.f.limb[0] == 4-i);
    for (i = 0; i < 3; ++i) {
        t.stack[4-i].as.f.limb[2] = 1;
        every_way(side,&t,h,7);
        assert(side->status && side->done == 1+i);
        t.stack[4-i].as.f.limb[2] = 0;
    }
    t.stack[2].kind = CVM_EMPTY;
    every_way(side,&t,h,7);
    assert(side->status == CVM_MISSING && side->done == 3);
    t.stack[2].kind = CVM_FELT;
    cvm_hints_free(h);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_SYSCALL;
    hint.pc = 4;
    hint.args[0].kind = CVM_DEREF;
    hint.args[0].a.fp = 1;
    hint.args[0].a.offset = -6;
    h = cvm_hints(p,&hint,1);
    assert(h && h->ops[0] == OP_CALC && h->ops[4] == OP_HINT);
    every_way(side,&t,h,7);
    assert(!side->status && side->done == 5 && side->calls == 1 && side->seen[0].done == 3);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* A syscall precedes a reservation. It runs once even when the
 * dummy frame operand is missing or AP cannot advance. */
static void hinted_reservation(void)
{
    static const Felt code[] = {
        {{0x040780017fff7fffUL,0,0,0}}, {{3,0,0,0}}
    };
    static const size_t caps[SEGMENTS] = {2,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    size_t i;
    p = cvm_program(code,2);
    assert(p && p->plan[0].kind == CVM_ADVANCE);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_SYSCALL;
    hint.args[0].kind = CVM_DEREF;
    hint.args[0].a.fp = 1;
    hint.args[0].a.offset = -2;
    h = cvm_hints(p,&hint,1);
    assert(h && h->ops[0] == OP_HINT);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0] = pointer(STATE,0);
    t.stack[1].kind = CVM_FELT;
    every_way(side,&t,h,2);
    assert(!side->status && side->done == 1 && side->calls == 1 && side->vm->r.ap == 5);
    t.stack[1].kind = CVM_EMPTY;
    every_way(side,&t,h,2);
    assert(side->status && !side->done && side->calls == 1);
    t.stack[1].kind = CVM_FELT;
    t.start.ap = ULONG_MAX-2;
    every_way(side,&t,h,2);
    assert(side->status && !side->done && side->calls == 1);
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_hints_free(h);
    cvm_program_free(p);
}

/* A plan keeps four bytes of a constant or a target. A larger one is not
 * planned, and the step must still move AP or PC by all of it. */
static void wide_argument(void)
{
    static const size_t caps[SEGMENTS] = {2,STACK,8,16*MOST,1,1};
    static const CvmWord by[] = {UINT_MAX, (CvmWord)UINT_MAX+1, (CvmWord)UINT_MAX+4};
    static Side side[2];
    static Input t;
    Felt code[2] = {{{0,0,0,0}},{{0,0,0,0}}};
    CvmProgram *p;
    CvmHints *h;
    size_t i, k;
    int jump;
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[1].kind = CVM_FELT;
    for (jump = 0; jump < 2; ++jump) for (k = 0; k < 3; ++k) {
        code[0].limb[0] = jump ? 0x010780017fff7fffUL : 0x040780017fff7fffUL;
        code[1].limb[0] = by[k];
        p = cvm_program(code,2);
        assert(p && p->plan[0].kind == (k ? CVM_PLAIN : jump ? CVM_JUMP : CVM_ADVANCE));
        h = cvm_hints(p,NULL,0);
        assert(h);
        for (i = 0; i < 2; ++i) {
            side[i].vm = cvm_new(p,caps,SEGMENTS,0);
            assert(side[i].vm);
        }
        every_way(side,&t,h,1);
        assert(side->done == 1);        /* there is no code at the end of the move */
        assert(side->vm->r.ap == (jump ? 2 : 2+by[k]));
        assert(side->vm->r.pc.off == (jump ? by[k] : 2));
        for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
        cvm_hints_free(h);
        cvm_program_free(p);
    }
}

/* Test both orders of a comparison on a sum, including reduction
 * at the prime, a missing input and a pointer taking the slow path. */
static void prepared_comparison(void)
{
    static const size_t caps[SEGMENTS] = {4,STACK,8,16*MOST,1,1};
    static Side side[2];
    static Input t;
    Felt code[4] = {{{0x0a0680017fff8000UL,0,0,0}},{{4,0,0,0}},
                    {{0x040780017fff7fffUL,0,0,0}},{{1,0,0,0}}};
    Felt one = {{1,0,0,0}};
    CvmProgram *p;
    CvmHints *h;
    CvmHint hint;
    unsigned i;

    p = cvm_program(code,4);
    assert(p);
    for (i = 0; i < 2; ++i) {
        side[i].vm = cvm_new(p,caps,SEGMENTS,0);
        assert(side[i].vm);
    }
    t.start.ap = t.start.fp = t.used = 2;
    t.stack[0].kind = t.stack[1].kind = CVM_FELT;
    t.stack[0].as.f = one;
    felt_neg(&t.stack[1].as.f,&one);
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_LT;
    hint.args[0].kind = CVM_ADD_REF;
    hint.args[0].a.offset = -1;
    hint.args[0].b.fp = 1;
    hint.args[0].b.offset = -2;
    hint.args[1].imm = one;
    h = cvm_hints(p,&hint,1);
    assert(h && h->ops[0] == OP_FUSED && !h->direct[0]);
    every_way(side,&t,h,4);
    assert(!side->status && side->done == 1);
    t.stack[0].kind = CVM_EMPTY;
    every_way(side,&t,h,4);
    assert(side->status == CVM_MISSING && !side->done);
    cvm_hints_free(h);

    memset(&hint,0,sizeof hint);
    hint.kind = CVM_LE;
    hint.args[1].kind = CVM_ADD_IMM;
    hint.args[1].a.offset = -1;
    hint.args[1].imm = one;
    h = cvm_hints(p,&hint,1);
    assert(h && h->ops[0] == OP_FUSED && !h->direct[0]);
    every_way(side,&t,h,4);
    assert(!side->status && side->done == 1);
    t.stack[1] = pointer(STATE,3);
    every_way(side,&t,h,4);
    assert(!side->status && side->done == 2);
    cvm_hints_free(h);

    /* The hint writes one, the branch tests a different zero cell.
     * Matching the offset alone would incorrectly take the jump. */
    memset(&hint,0,sizeof hint);
    hint.kind = CVM_LT;
    hint.args[1].imm = one;
    t.start.fp = t.used = 3;
    t.stack[2].kind = CVM_FELT;
    for (i = 0; i < 2; ++i) {
        hint.out[0].fp = i;
        hint.out[0].offset = 1-i;
        h = cvm_hints(p,&hint,1);
        assert(h && h->ops[0] == OP_HINT);
        every_way(side,&t,h,4);
        assert(!side->status && side->done == 2);
        assert(side->vm->segments[1].data[3].as.f.limb[0] == 1);
        cvm_hints_free(h);
    }
    for (i = 0; i < 2; ++i) cvm_free(side[i].vm);
    cvm_program_free(p);
}

int main(void)
{
    unsigned k;
    calculation_tags();
    prepared_arithmetic();
    range_witnesses();
    witness_products();
    prepared_comparison();
    hinted_reservation();
    wide_argument();
    prepared_depth();
    prepared_period();
    prepared_moves();
    prepared_appends();
    packed_appends();
    arithmetic_spans();
    indirect_meter();
    indirect_targets();
    deferred_meter();
    appended_branch();
    call_targets();
    tested_adjustment();
    return_chain();
    mixed_meter();
    stack_holes();
    again();
    together();
    for (k = 0; k < 1500; ++k) trial(k);
    for (k = 0; k < 1000; ++k) copies(k);
    printf("%lu runs and %lu steps, BLAKE2s %s, end like single steps:",runs,steps,
           joined ? "several at once" : "each alone in this build");
    for (k = 0; k <= CVM_IDENTITY; ++k)
        if (ends[k]) printf(" %lu %s",ends[k],cvm_error((CvmError)k));
    puts("");
    return 0;
}
