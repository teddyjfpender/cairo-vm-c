/* Steps that the loop of a class takes together against the same steps one at a time: a
 * call with the return behind it, returns that land on returns, an adjustment with the
 * jump that tests it, and a jump behind an append. Both sides are the production code:
 * the loop of a class in its three forms, and cvm_step, which decodes each word anew.
 *
 * The programs are small and fixed, and so are the first instruction and AP, sometimes FP.
 * Everything else is any: the cells of a stack of four, how many there are, the budget and
 * where the caller stops, see CASES in grouped.py. The loop takes its first turn. Count,
 * error, registers, every cell, the used length, the rows and the marks of touched cells have
 * to be those of as many single steps, none of which begins at the stop or behind the budget.
 * formal/spec/Class.lean proves of the definitions, for any program and any number of steps,
 * that such chains are single steps (chain_rows). */
#include <string.h>
#include "internal.h"
#include "touch.h"

/* One turn. CBMC sees that the second one never begins, so it need not look at it. */
static int turns;
#define CVM_MORE(n,budget) (turns++ == 0 && (n) < (budget))
#if WAY == 0
#include "../../src/cpu.c"
#else
#include "../../src/touch.c"
#endif
#undef CVM_MORE

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif
extern size_t nondet_size(void);
extern _Bool nondet_bool(void);
extern CvmValue nondet_value(void);

/* There are no builtins and no temporary segments here. */
CvmError cvm_deduce(const Cvm *v, CvmAddr a, CvmValue *x)
{
    (void)v; (void)a; (void)x;
    return CVM_MISSING;
}

Segment *cvm_temp_segment(const Cvm *v, long seg)
{
    (void)v; (void)seg;
    return NULL;
}

CvmError cvm_blake_step(Cvm *v, const CvmInsn *d, const CvmAddr a[3])
{
    (void)v; (void)d; (void)a;
    CHECK(0, "no BLAKE2s step runs");
    return CVM_HINT;
}

CvmError cvm_hint_run(Cvm *v, const CvmHint *h, CvmHost *host)
{
    (void)v; (void)h; (void)host;
    CHECK(0, "no hint runs");
    return CVM_HINT;
}

CvmError cvm_class_hint(Cvm *v, const CvmHint *h, CvmHost *host)
{
    (void)v; (void)h; (void)host;
    CHECK(0, "no hint of a class runs");
    return CVM_HINT;
}
#define cvm_hint_run hint_run_unused
#define cvm_class_hint class_hint_unused
CvmError hint_run_unused(Cvm *v, const CvmHint *h, CvmHost *host);
#include "../../src/hints.c"            /* for the tags of the instructions */
#undef cvm_class_hint
#undef cvm_hint_run

#define CALL 0x1104800180018000UL       /* call rel */
#define RET 0x208b7fff7fff7ffeUL
#define LOAD 0x480680017fff8000UL       /* [ap] = constant, ap++ */
#define ADJUST 0x482480017fff8000UL     /* [ap] = [ap-1] + constant, ap++ */
#define TEST 0x20680017fff7fffUL        /* jump rel if [ap-1] != 0 */
#define TEST_UP 0xa0680017fff7fffUL     /* the same, ap++ */
#define TOP 0x0800000000000010UL
enum { CELLS = 4, WORDS = PROGRAM == 2 ? 6 : 4, MOST = PROGRAM == 2 ? 3 : 2, ROWS = MOST+2 };
static const Felt code[WORDS] = {
#if PROGRAM == 0                /* a call of a return */
    {{CALL,0,0,0}}, {{2,0,0,0}}, {{RET,0,0,0}}, {{RET,0,0,0}}
#elif PROGRAM == 1              /* a loop that counts down */
    {{ADJUST,0,0,0}}, {{0,0,0,TOP+1}}, {{TEST,0,0,0}}, {{~0UL,~0UL,~0UL,TOP}}
#elif PROGRAM == 2              /* the adjustment comes straight behind an append */
    {{LOAD,0,0,0}}, {{1,0,0,0}}, {{ADJUST,0,0,0}}, {{0,0,0,TOP+1}}, {{TEST,0,0,0}}, {{~0UL-2,~0UL,~0UL,TOP}}
#elif PROGRAM == 3              /* the jump behind an append raises AP too */
    {{ADJUST,0,0,0}}, {{1,0,0,0}}, {{TEST_UP,0,0,0}}, {{~0UL,~0UL,~0UL,TOP}}
#else                           /* returns to any place */
    {{RET,0,0,0}}, {{RET,0,0,0}}, {{RET,0,0,0}}, {{RET,0,0,0}}
#endif
};

/* Is this word an instruction, or the constant of the one before? */
#define BEGINS(i) (PROGRAM == 4 || (i)%2 == 0 || (PROGRAM == 0 && (i) == 3))

typedef struct {
    Cvm vm;
    Segment segments[2];
    size_t done, count[2];
    long full;
    CvmError error;
} Side;

/* The loop and the single steps. What is written at a place that the solver does not know is
 * an object of its own. Inside a Side each such write would change all of its bytes. */
static Side a, b;
static CvmValue a_stack[CELLS], b_stack[CELLS];
static CvmRegs a_rows[ROWS], b_rows[ROWS];
static unsigned char a_seen[CELLS], b_seen[CELLS];

/* Both are static and zero. A memset would make bytes of them, and then the solver would
 * not know that there is no module, for example. */
static void side(Side *s, CvmValue *stack, const CvmProgram *p)
{
    s->segments[0].cap = s->segments[0].used = WORDS;
    s->segments[1].data = stack;
    s->segments[1].cap = CELLS;
    s->vm.segments = s->segments;
    s->vm.count = 2;
    s->vm.program = p;
    s->vm.full = &s->full;
}

/* The cells of the stack that a step looks at: destination and both operands. No program
 * here follows a pointer. Those behind the stack are left out, as cvm_touch_rows does. */
static void touches(const CvmInsn *d, const CvmRegs *r, unsigned char *seen)
{
    size_t at[3];
    int i;
    at[0] = (d->dst_fp ? r->fp : r->ap)+(size_t)d->dst;
    at[1] = (d->op0_fp ? r->fp : r->ap)+(size_t)d->op0;
    at[2] = d->source == 2 ? r->fp+(size_t)d->op1 : CELLS;
    for (i = 0; i < 3; ++i) if (at[i] < CELLS) seen[at[i]] = 1;
}

void grouped(void)
{
    static CvmProgram program;
    static CvmValue image[WORDS];
    static Plan plan[WORDS];
    static unsigned char whole[2];
    static CvmHost host;
    static CvmHints table;
    static unsigned none[WORDS+1];
    static unsigned char tags[WORDS+1];
    CvmHints *h = &table;
    CvmAddr stop;
    const CvmAddr *at;
    CvmTouch one;
    static CvmRegs start;
#ifdef HELD
    static const Felt held = {{HELD,0,0,0}};
#endif
    size_t i, k, used, n, budget, skipped = 0;
    program.count = WORDS;
    program.image = image;
    program.plan = plan;
    program.plain_ops = tags;
    for (i = 0; i < WORDS; ++i) {
        image[i].kind = CVM_FELT;
        image[i].as.f = code[i];
        plan[i].valid = !(code[i].limb[2] | code[i].limb[3]) &&
            cvm_decode(&plan[i].insn,code[i].limb[0],code[i].limb[1]);
    }
    cvm_prepare(&program);
    cvm_plain_ops(&program);
    table.program = &program;
    table.bounds = none;
    table.ops = tags;
    CHECK(tags[0] == (PROGRAM == 0 ? OP_LEAF : PROGRAM == 1 ? OP_TEST : PROGRAM == 2 ? OP_CONSTANT :
                      PROGRAM == 3 ? OP_BUMP : CVM_RET) && (PROGRAM != 2 || tags[2] == OP_TEST),
          "the plan joins these steps");

    side(&a,a_stack,&program);
    side(&b,b_stack,&program);
#ifdef USED
    used = USED;
#else
    used = nondet_size();
#endif
    __CPROVER_assume(used <= CELLS);
    a.segments[1].used = used;
    for (i = 0; i < CELLS; ++i) {
        a_stack[i] = nondet_value();
#ifdef HELD                     /* the number that is adjusted */
        if (i == AP-1) {
            a_stack[i].kind = CVM_FELT;
            a_stack[i].as.f = held;
        }
#endif
        if (i >= used) __CPROVER_assume(a_stack[i].kind == CVM_EMPTY);
        __CPROVER_assume(a_stack[i].kind == CVM_EMPTY || a_stack[i].kind == CVM_PTR ||
                         (a_stack[i].kind == CVM_FELT && a_stack[i].as.f.limb[3] <= TOP));
        b_stack[i] = a_stack[i];
    }
    start.ap = AP;
#ifdef FP
    start.fp = FP;
#else
    start.fp = nondet_size();
    __CPROVER_assume(start.fp <= CELLS+1);
#endif
    a.vm.r = start;
    b.segments[1].used = used;
    b.vm.r = start;
    a.vm.strict_v4 = b.vm.strict_v4 = nondet_bool();
    a.full = b.full = -1000;
    budget = nondet_size();
#if PROGRAM == 4                /* returns go on for as long as they find each other */
    __CPROVER_assume(budget <= MOST);
#endif
    stop.seg = nondet_bool();
    stop.off = nondet_size();
    at = nondet_bool() ? &stop : NULL;
    for (i = 0; i < ROWS; ++i) a_rows[i].pc.seg = 77;
    one.seen = a_seen;
    one.count = a.count;
    one.whole = whole;

#if WAY == 0
    a.error = cvm_run_hinted(&a.vm,h,&host,budget,at,NULL,&a.done,1);
#elif WAY == 1
    a.error = cvm_observe_hinted(&a.vm,h,&host,budget,at,a_rows,&a.done);
#else
    a.error = cvm_meter_hinted(&a.vm,h,&host,budget,at,a_rows,&a.done,&one,&skipped);
#endif
    CHECK(a.done <= budget && a.done+(a.error != 0) <= MOST, "no step behind the budget");
    CHECK(a.done || a.error || !budget || (at && SAME(stop,start.pc)), "no turn without a step");
    b.error = CVM_OK;
    for (n = 0; n < MOST && n < a.done+(a.error != 0); ++n) {
        CHECK(!at || !SAME(stop,b.vm.r.pc), "no step begins at the stop");
        b_rows[n] = b.vm.r;
        /* Each place on its own, so that the solver knows the instruction. */
        for (i = 0; i < WORDS; ++i) if (BEGINS(i) && !b.vm.r.pc.seg && b.vm.r.pc.off == i) {
            b.vm.r.pc.seg = 0;
            b.vm.r.pc.off = i;
            b.error = cvm_step(&b.vm);
            if (!b.error) touches(&plan[i].insn,b_rows+n,b_seen);
            break;
        }
        CHECK(i < WORDS, "each step begins at an instruction of the program");
        if (b.error) break;
    }

    CHECK(a.error == b.error && a.done == n, "the same error after the same number of steps");
    CHECK(SAME(a.vm.r.pc,b.vm.r.pc) && a.vm.r.ap == b.vm.r.ap && a.vm.r.fp == b.vm.r.fp,
          "the same registers");
    CHECK(a.segments[1].used == b.segments[1].used && a.full == b.full, "the same length");
    i = nondet_size();
    __CPROVER_assume(i < CELLS);
    CHECK(a_stack[i].kind == b_stack[i].kind && cvm_equal(a_stack+i,b_stack+i), "the same cells");
    CHECK(i < a.segments[1].used || !a_stack[i].kind, "nothing behind the used length");
#if WAY == 1
    i = nondet_size();
    __CPROVER_assume(i < ROWS);
    CHECK(i >= n || (SAME(a_rows[i].pc,b_rows[i].pc) && a_rows[i].ap == b_rows[i].ap &&
                     a_rows[i].fp == b_rows[i].fp), "the same rows");
    CHECK(i < budget || a_rows[i].pc.seg == 77, "no row behind the budget");
#elif WAY == 2
    CHECK(skipped <= a.done, "no more steps marked than taken");
    for (n = 0; n < MOST; ++n) for (k = 0; k < WORDS; ++k)
        if (n < a.done-skipped && !a_rows[n].pc.seg && a_rows[n].pc.off == k)
            touches(&plan[k].insn,a_rows+n,a_seen);
    CHECK(i >= a.segments[1].used || a_seen[i] == b_seen[i], "the same cells are marked");
#endif
    (void)k; (void)one; (void)skipped;
#ifdef NO_ROOM
    COVER(a.error && budget >= MOST && !at);
#else
    COVER(!a.error && a.done == MOST);
    COVER(!a.error && a.done == 1 && budget >= MOST);
#ifndef USED
    COVER(a.error);
#endif
#endif
}
