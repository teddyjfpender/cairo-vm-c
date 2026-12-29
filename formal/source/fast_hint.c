/* The class runner uses specialized RC128 writes, inverse deduction and
 * four-limb equality instead of the checked interpreter's primitives.
 * Enter those very helpers on the generated u64_safe_divmod image. */
#include "internal.h"

#ifdef TRACE_PRODUCT
/* Record the real kernel's operands and return value for PC 6. */
static int calls;
static Felt left, right, result;
static void observe_mul(Felt *out, const Felt *a, const Felt *b)
{
    ++calls;
    left = *a;
    right = *b;
    felt_mul(out,a,b);
    result = *out;
}
#define felt_mul observe_mul
#endif
#include "cpu.c"
#undef felt_mul
#include "../../src/hints.c"            /* to fill the table below */
#include "hint_image.h"

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif

static Cvm v;
static Segment segments[4];
static CvmValue frame[13], rc[3], words[13];
static CvmProgram program;
static Plan plan[13];
/* The parts of the table of hints. cvm_plan_hints allocates them as one. Each is an array of
 * its own here, or CBMC would not know the tags that lead through the plan. `room` in width.c
 * proves that the parts of the allocation are as long as these and do not overlap. */
static unsigned bounds[14];
static CvmPrepared prepared[13];
static unsigned char ops[14], direct[1];
static CvmHint copy[1];
static CvmHints spans = {&program,bounds,copy,ops,direct,prepared};

static void prepare_frame(void)
{
    CvmHint row = {0};
    size_t i;
    int ordinary = 1;
    program.count = 13;
    program.image = words;
    program.plan = plan;
    for (i = 0; i < 13; ++i) {
        words[i].kind = CVM_FELT;
        words[i].as.f.limb[0] = image[i];
        plan[i].valid = cvm_decode(&plan[i].insn, image[i], 0);
    }
    cvm_prepare(&program);
    /* One hint at PC 0, none later. Let the real functions derive the
     * barriers that indirect_run reads. */
    row.kind = CVM_DIVMOD;
    CHECK(!cvm_hints_refused(&row,1,13,&i), "a table may have this hint");
    fill_table(&spans,&row,1);
    /* The eight eligible instructions start at 0,1,3,4,5,6,7,8.
     * The missing addend at 3 still requires the inverse helper. */
    for (i = 1; i < 13; ++i) ordinary &= ops[i] < OP_HINT;
    CHECK(ops[0] == OP_WITNESS+5 && ordinary,
          "only PC 0 is a hint barrier and its prepared span ends at PC 10");
    v.program = &program;
    v.count = 4;
    v.strict_v4 = 1;
    v.segments = segments;
    segments[0].used = segments[0].cap = 13;
    segments[1].data = frame;
    segments[1].used = 10;
    segments[1].cap = 13;
    segments[2].data = rc;
    segments[2].cap = 3;
    segments[2].builtin = CVM_RANGE128;
    v.r.ap = v.r.fp = 5;
    frame[0].kind = frame[3].kind = frame[4].kind = CVM_PTR;
    frame[0].as.p.seg = 2;
    frame[3].as.p.seg = 1;
    frame[4].as.p.seg = 3;
    frame[1].kind = frame[2].kind = CVM_FELT;
    CHECK(plan[0].kind == CVM_INDIRECT && !plan[0].argument &&
          plan[1].kind == CVM_EQUATION && plan[3].kind == CVM_EQUATION &&
          plan[4].kind == CVM_INDIRECT && plan[4].argument == 2 &&
          plan[5].kind == CVM_INDIRECT && !plan[5].argument &&
          plan[6].kind == CVM_EQUATION && plan[7].kind == CVM_EQUATION,
          "strict plan selects the helpers at the expected PCs");
}

static int at(size_t pc, size_t ap, size_t used)
{
    return !v.r.pc.seg && v.r.pc.off == pc && v.r.ap == ap && v.r.fp == 5 &&
        segments[1].used == 10 && segments[2].used == used;
}

static int small(const Value *x)
{
    return x->kind == CVM_FELT && !x->as.f.limb[2] && !x->as.f.limb[3];
}

static int same_cell(const Value *a, const Value *b)
{
    return a->kind == b->kind && a->as.f.limb[0] == b->as.f.limb[0] &&
        a->as.f.limb[1] == b->as.f.limb[1] && a->as.f.limb[2] == b->as.f.limb[2] &&
        a->as.f.limb[3] == b->as.f.limb[3];
}

/* Arbitrary proposals, including pointers and noncanonical bit patterns.
 * A rejected specialized instruction returns control for slow diagnosis. */
void fast_ranges(void)
{
    Value q, r;
    Word a, b, low, high;
    Addr stop = {3,0};
    int below;
    size_t n, want;
    __CPROVER_havoc_object(&a);
    __CPROVER_havoc_object(&b);
    __CPROVER_havoc_object(&q);
    __CPROVER_havoc_object(&r);
    prepare_frame();
    frame[1].as.f.limb[0] = a;
    frame[2].as.f.limb[0] = b;
    frame[8] = q;
    frame[9] = r;
    n = cvm_indirect(&v, &plan[0].insn);
    CHECK(n == small(&r) && at(n, 5+n, n), "PC 0 accepts exactly RC128 remainders");
    CHECK(n ? same_cell(&rc[0],&r) : !rc[0].kind, "PC 0 RC publication");
    COVER(!n && r.kind == CVM_PTR);
    COVER(!n && r.kind == CVM_FELT);
    if (!n) return;

    /* Re-state proved constants at each cut so the checker has concrete
     * indices. Each re-statement is preceded by the equality it relies on. */
    CHECK(same_cell(&frame[9],&r), "PC 0 preserves the proposal");
    v.r.pc.off = 1;
    v.r.ap = 6;
    segments[2].used = 1;
    frame[9].kind = CVM_FELT;
    frame[9].as.f.limb[2] = frame[9].as.f.limb[3] = 0;
    n = cvm_equation(&v, &plan[1].insn);
    low = r.as.f.limb[0]+1;
    high = r.as.f.limb[1]+(low == 0);
    CHECK(n == 1 && at(3,7,1) && frame[5].kind == CVM_FELT &&
          frame[5].as.f.limb[0] == low && frame[5].as.f.limb[1] == high &&
          frame[5].as.f.limb[2] == (!low && !high) && !frame[5].as.f.limb[3],
          "PC 1 computes r+1 with both carries");
    v.r.pc.off = 3;
    v.r.ap = 7;
    n = cvm_equation(&v, &plan[3].insn);
    below = !r.as.f.limb[1] && r.as.f.limb[0] < b;
    CHECK(n == 1 && at(4,8,1) && frame[6].kind == CVM_FELT &&
          small(&frame[6]) == below, "PC 3 inverse gives RC128 slack iff r < b");
    if (below) CHECK(FITS_WORD(frame[6].as.f) && frame[6].as.f.limb[0] == b-r.as.f.limb[0]-1,
                     "PC 3 accepted slack equals natural difference");
    COVER(!below && !low && !high);
    COVER(!below && !b && r.as.f.limb[0] == 0 && r.as.f.limb[1] == 0);

    v.r.pc.off = 4;
    v.r.ap = 8;
    want = !below ? 0 : small(&q) ? 2 : 1;
    n = indirect_run(&v, &plan[4], 9, &stop, &spans, NULL, NULL, NULL);
    CHECK(n == want && at(4+n,8+n,1+n), "PCs 4 and 5 publish the maximal RC prefix");
    CHECK(same_cell(&rc[0],&r) && (n ? same_cell(&rc[1],&frame[6]) : !rc[1].kind) &&
          (n == 2 ? same_cell(&rc[2],&q) : !rc[2].kind), "exact grouped range cells");
    if (n < 2) {
        size_t retry;
        if (n) {
            v.r.pc.off = 5;
            v.r.ap = 9;
            segments[2].used = 2;
            retry = cvm_indirect(&v,&plan[5].insn);
        } else {
            v.r.pc.off = 4;
            v.r.ap = 8;
            segments[2].used = 1;
            retry = cvm_indirect(&v,&plan[4].insn);
        }
        CHECK(!retry && at(4+n,8+n,1+n) && !rc[1+n].kind,
              "single-step retry cannot admit a failing range cell");
    }
    CHECK(!frame[7].kind && same_cell(&frame[8],&q) && same_cell(&frame[9],&r) &&
          frame[1].kind == CVM_FELT && frame[2].kind == CVM_FELT &&
          FITS_WORD(frame[1].as.f) && FITS_WORD(frame[2].as.f) &&
          frame[1].as.f.limb[0] == a && frame[2].as.f.limb[0] == b,
          "range checks preserve both inputs and proposals");
    COVER(n == 0);
    COVER(n == 1 && q.kind == CVM_FELT);
    COVER(n == 1 && q.kind == CVM_PTR);
    COVER(n == 2 && b == ULONG_MAX && r.as.f.limb[0] == b-1);
}

#ifdef TRACE_PRODUCT
/* PC 6 calls the checked word-by-RC128 kernel unless b is zero. */
void fast_product(void)
{
    Word a, b;
    Value q, r;
    __CPROVER_havoc_object(&a);
    __CPROVER_havoc_object(&b);
    __CPROVER_havoc_object(&q);
    __CPROVER_havoc_object(&r);
    q.kind = r.kind = CVM_FELT;
    q.as.f.limb[2] = q.as.f.limb[3] = 0;
    r.as.f.limb[2] = r.as.f.limb[3] = 0;
    prepare_frame();
    v.r.ap = 10;
    v.r.pc.off = 6;
    segments[2].used = 3;
    frame[1].as.f.limb[0] = a;
    frame[2].as.f.limb[0] = b;
    frame[8] = q;
    frame[9] = r;
    size_t n = cvm_equation(&v,&plan[6].insn);
    CHECK(n == 1 && at(7,10,3) && frame[7].kind == CVM_FELT &&
          !frame[7].as.f.limb[3], "PC 6 publishes a product below 2^192");
    CHECK(calls == (b != 0), "PC 6 skips multiplication exactly for zero divisor");
    if (b) {
        CHECK(FITS_WORD(left) && left.limb[0] == b, "PC 6 reads the divisor");
        for (size_t i = 0; i < 4; ++i) {
            CHECK(right.limb[i] == q.as.f.limb[i], "PC 6 reads the quotient");
            CHECK(frame[7].as.f.limb[i] == result.limb[i], "PC 6 stores each result limb");
        }
    } else CHECK(FITS_WORD(frame[7].as.f) && !frame[7].as.f.limb[0],
                 "PC 6 zero shortcut gives zero");
    CHECK(same_cell(&frame[8],&q) && same_cell(&frame[9],&r) &&
          frame[1].kind == CVM_FELT && FITS_WORD(frame[1].as.f) &&
          frame[1].as.f.limb[0] == a && frame[2].kind == CVM_FELT && FITS_WORD(frame[2].as.f) &&
          frame[2].as.f.limb[0] == b, "PC 6 preserves operands");
    COVER(!b && !calls);
    COVER(b == ULONG_MAX && calls && q.as.f.limb[1] == ULONG_MAX);
}
#endif

/* Cut at the already established PC 6 product bound. The rejection
 * predicate covers any 192-bit m and RC128 remainder, including m=0. */
void fast_equality(void)
{
    Word a;
    Value m = {0}, r = {0};
    __CPROVER_havoc_object(&a);
    __CPROVER_havoc_object(&m);
    __CPROVER_havoc_object(&r);
    m.kind = r.kind = CVM_FELT;
    m.as.f.limb[3] = 0;
    r.as.f.limb[2] = r.as.f.limb[3] = 0;
    prepare_frame();
    v.r.ap = 10;
    v.r.pc.off = 7;
    segments[2].used = 3;
    frame[1].as.f.limb[0] = a;
    frame[7] = m;
    frame[9] = r;
    int matches = FITS_WORD(m.as.f) && FITS_WORD(r.as.f) &&
                  m.as.f.limb[0] <= a && a-m.as.f.limb[0] == r.as.f.limb[0];
    size_t n = cvm_equation(&v,&plan[7].insn);
    CHECK(n == matches && at(7+n,10,3), "PC 7 advances iff m+r = a as naturals");
    CHECK(same_cell(&frame[7],&m) && same_cell(&frame[9],&r) &&
          frame[1].kind == CVM_FELT && FITS_WORD(frame[1].as.f) &&
          frame[1].as.f.limb[0] == a, "PC 7 does not overwrite a preassigned input");
    COVER(n && !m.as.f.limb[0] && a);
    COVER(n && m.as.f.limb[0] && r.as.f.limb[0]);
    COVER(!n && m.as.f.limb[0] == ULONG_MAX && r.as.f.limb[0] == 1 && !a);
    COVER(!n && m.as.f.limb[2] == 1);
}
