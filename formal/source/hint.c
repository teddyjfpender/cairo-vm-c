/* Compile the actual inline handler, including its slot/operand checks.
 * Nondeterministic objects represent all bit patterns, not test vectors. */
#include "hint_word.h"

/* Observe the one call of the verified arithmetic function without modifying
 * its inputs, outputs or result. Ignore output bytes on a miss. */
static Felt input_a, input_b, result_q, result_r;
static int called, produced;
static int observe(const Felt *a, const Felt *b, Felt *q, Felt *r)
{
    input_a = *a;
    input_b = *b;
    ++called;
    produced = hint_divmod(a,b,q,r);
    if (produced) {
        result_q = *q;
        result_r = *r;
    }
    return produced;
}
#define hint_divmod observe
#include "quick.h"
#undef hint_divmod
#include "admitted.h"

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif

static int fits(const Felt *x)
{
    return x->limb[1] == 0 && x->limb[2] == 0 && x->limb[3] == 0;
}

static int unchanged(CvmValue x, CvmValue y)
{
    return x.kind == y.kind && x.as.f.limb[0] == y.as.f.limb[0] &&
        x.as.f.limb[1] == y.as.f.limb[1] && x.as.f.limb[2] == y.as.f.limb[2] &&
        x.as.f.limb[3] == y.as.f.limb[3];
}

/* Independent mathematical check of the signed displacement. This covers
 * every register value, allocatable capacity and admitted reference. */
void slot_guard(void)
{
    Cvm v = {0};
    Segment segments[2] = {0};
    CvmRef ref;
    size_t i, base;
    int ok;
    __CPROVER_havoc_object(&ref);
    __CPROVER_assume(admitted_ref(&ref));
    __CPROVER_havoc_object(&v.r);
    v.segments = segments;
    __CPROVER_havoc_object(&segments[1].cap);
    /* cvm_new bounds every mutable segment by this allocation limit. */
    __CPROVER_assume(segments[1].cap <= ULONG_MAX / sizeof(CvmValue));
    base = ref.fp ? v.r.fp : v.r.ap;
    __int128 mathematical = (__int128)base + ref.offset;
    ok = quick_registers(&v) && stack_slot(&v, &ref, &i);
    CHECK(ok == (v.r.ap <= ULONG_MAX/2 && v.r.fp <= ULONG_MAX/2 &&
                 mathematical >= 0 &&
                 mathematical < (__int128)segments[1].cap),
          "slot guard iff mathematical address is representable and in range");
    if (ok) CHECK(i == mathematical, "slot guard returns the correct cell");
    COVER(ok && ref.offset < 0);
    COVER(!ok && ref.offset == 1 && base == ULONG_MAX);
}

/* The concrete 13-cell ABI of CvmHint.word_iff. The whole stack, both
 * operand tags, all eight input limbs, target tags and extent are symbolic. */
void proposal(void)
{
    Cvm v = {0};
    Segment segments[2] = {0};
    CvmHint hint = {0};
    CvmValue cells[13], before[13];
    Felt a, b;
    size_t i, used;
    int eligible, word, split64, split123, split128, ok, consistent;
    __CPROVER_havoc_object(cells);
    __CPROVER_havoc_object(&used);
    for (i = 0; i < 13; ++i) before[i] = cells[i];
    segments[1].data = cells;
    segments[1].cap = 13;
    segments[1].used = used;
    v.segments = segments;
    v.count = 2;
    v.r.ap = v.r.fp = 5;
    hint.kind = CVM_DIVMOD;
    hint.args[0].kind = hint.args[1].kind = CVM_DEREF;
    hint.args[0].a.fp = hint.args[1].a.fp = 1;
    hint.args[0].a.offset = -4;
    hint.args[1].a.offset = -3;
    hint.out[0].offset = 3;
    hint.out[1].offset = 4;

    a = before[1].as.f;
    b = before[2].as.f;
    eligible = before[1].kind == CVM_FELT && before[2].kind == CVM_FELT &&
               before[8].kind == CVM_EMPTY;
    word = fits(&a) && fits(&b) && b.limb[0] != 0;
    split64 = !b.limb[0] && b.limb[1] == 1 && !b.limb[2] && !b.limb[3];
    split123 = !b.limb[0] && b.limb[1] == (1UL << 59) && !b.limb[2] && !b.limb[3];
    split128 = !b.limb[0] && !b.limb[1] && b.limb[2] == 1 && !b.limb[3];

    /* Outside this domain quick_divide can enter general long division.
     * Its body is deliberately absent. Any call would fail verification. */
    __CPROVER_assume(!eligible || word || split64 || split123 || split128 ||
                     (fits(&b) && !b.limb[0]));
    ok = simple_hint(&v, &hint, CVM_DIVMOD);
    consistent = before[9].kind == CVM_EMPTY ||
                 (before[9].kind == CVM_FELT &&
                  before[9].as.f.limb[0] == result_r.limb[0] &&
                  before[9].as.f.limb[1] == result_r.limb[1] &&
                  before[9].as.f.limb[2] == result_r.limb[2] &&
                  before[9].as.f.limb[3] == result_r.limb[3]);
    CHECK(ok == (eligible && consistent && (word || split64 || split123 || split128)),
          "exact eligibility including a repeated remainder");
    CHECK(v.r.ap == 5 && v.r.fp == 5 && !v.r.pc.seg && !v.r.pc.off,
          "proposal preserves registers");
    CHECK(segments[1].data == cells && segments[1].cap == 13 &&
          segments[1].used == (ok && used < 10 ? 10 : used), "exact stack extent");
    for (i = 0; i < 13; ++i)
        if (!ok || (i != 8 && i != 9))
            CHECK(unchanged(cells[i],before[i]), "no writes on fallback, exact footprint otherwise");
    CHECK(called == eligible &&
          produced == (eligible && (word || split64 || split123 || split128)),
          "exact call sites");
    for (i = 0; i < 4; ++i) {
        if (called) {
            CHECK(a.limb[i] == input_a.limb[i], "same dividend");
            CHECK(b.limb[i] == input_b.limb[i], "same divisor");
        }
        if (ok) {
            CHECK(cells[8].as.f.limb[i] == result_q.limb[i], "same quotient");
            CHECK(cells[9].as.f.limb[i] == result_r.limb[i], "same remainder");
        }
    }
    if (ok) CHECK(cells[8].kind == CVM_FELT && cells[9].kind == CVM_FELT, "two felt outputs");
    COVER(ok && word && a.limb[0] == ULONG_MAX && b.limb[0] == 3);
    COVER(ok && split64);
    COVER(ok && split123);
    COVER(ok && split128);
    COVER(!ok && eligible && fits(&b) && !b.limb[0]);
    COVER(!ok && word && before[9].kind == CVM_PTR);
    COVER(ok && word && before[9].kind == CVM_FELT);
    COVER(!ok && word && produced && before[9].kind == CVM_FELT);
}

void arithmetic(void)
{
    Felt a, b, q, r;
    __CPROVER_havoc_object(&a);
    __CPROVER_havoc_object(&b);
    int ok = hint_divmod(&a,&b,&q,&r);
    int word = fits(&a) && fits(&b) && b.limb[0] != 0;
    int split64 = !b.limb[0] && b.limb[1] == 1 && !b.limb[2] && !b.limb[3];
    int split123 = !b.limb[0] && b.limb[1] == (1UL << 59) && !b.limb[2] && !b.limb[3];
    int split128 = !b.limb[0] && !b.limb[1] && b.limb[2] == 1 && !b.limb[3];
    CHECK(ok == (word || split64 || split123 || split128), "complete numeric guard");
    if (ok && word) {
        CHECK(fits(&q) && fits(&r), "zero-extended word results");
        CHECK(q.limb[0] == a.limb[0] / b.limb[0], "unsigned quotient");
        CHECK(r.limb[0] == a.limb[0] % b.limb[0], "unsigned remainder");
    } else if (ok && split123) {
        typedef unsigned __int128 U;
        U low = ((U)a.limb[1] << 64) | a.limb[0];
        U high = ((U)a.limb[3] << 64) | a.limb[2];
        CHECK((((U)q.limb[1] << 64) | q.limb[0]) == ((high << 5) | (low >> 123)) &&
              q.limb[2] == (high >> 123) && !q.limb[3], "bit 123 quotient");
        CHECK((((U)r.limb[1] << 64) | r.limb[0]) == (low & (((U)1 << 123)-1)) &&
              !r.limb[2] && !r.limb[3], "bit 123 remainder");
    } else if (ok) {
        unsigned k = split64 ? 1 : 2;
        for (unsigned i = 0; i < 4; ++i) {
            CHECK(q.limb[i] == (i+k < 4 ? a.limb[i+k] : 0), "split quotient");
            CHECK(r.limb[i] == (i < k ? a.limb[i] : 0), "split remainder");
        }
    }
    COVER(ok && word && a.limb[0] == ULONG_MAX && b.limb[0] == 3);
    COVER(ok && split64);
    COVER(ok && split123);
    COVER(ok && split128);
    COVER(!ok && fits(&b) && !b.limb[0]);
}

/* An immediate divisor 2^64 or 2^128 gets its own tag and skips hint_divmod.
 * Both ways give the same quotient and remainder for every dividend. */
void tagged(void)
{
    Felt a, b = {{0}}, div, rem, q, r;
    int wide, i;
    __CPROVER_havoc_object(&a);
    __CPROVER_havoc_object(&wide);
    b.limb[wide ? 2 : 1] = 1;
    split_words(&div,&rem,&a,wide ? Q_DIV128 : Q_DIV64);
    CHECK(hint_divmod(&a,&b,&q,&r), "the general path admits the divisor");
    for (i = 0; i < 4; ++i)
        CHECK(div.limb[i] == q.limb[i] && rem.limb[i] == r.limb[i], "same quotient and remainder");
    COVER(wide && a.limb[3]);
    COVER(!wide && a.limb[1]);
}

/* Evaluate the actual field and builtin code for PCs 0, 1, 3, 4 and 5.
 * For a range-checked r and arbitrary u64 b, the modular slack fits
 * exactly when r < b, including r = 2^128 - 1 and b = 0. */
void range_slack(void)
{
    CvmValue x, delta = {0};
    Felt one = {{1,0,0,0}}, b = {{0}}, next, slack;
    __CPROVER_havoc_object(&x);
    CvmWord divisor;
    __CPROVER_havoc_object(&divisor);
    b.limb[0] = divisor;
    int small = x.kind == CVM_FELT && !x.as.f.limb[2] && !x.as.f.limb[3];
    CvmError e = cvm_validate_value(CVM_RANGE128, &x);
    CHECK(e == (small ? CVM_OK : CVM_BUILTIN), "exact range check on arbitrary values");
    COVER(e == CVM_BUILTIN && x.kind == CVM_PTR);
    COVER(e == CVM_BUILTIN && x.kind == CVM_FELT);
    if (e) return;
    delta.kind = CVM_FELT;
    felt_add(&next, &x.as.f, &one);
    felt_sub(&slack, &b, &next);
    delta.as.f = slack;
    int below = !x.as.f.limb[1] && x.as.f.limb[0] < divisor;
    e = cvm_validate_value(CVM_RANGE128, &delta);
    CHECK(e == (below ? CVM_OK : CVM_BUILTIN), "slack fits iff remainder is smaller");
    if (below) CHECK(fits(&delta.as.f) && delta.as.f.limb[0] == divisor-x.as.f.limb[0]-1,
                     "accepted slack is the natural difference");
    COVER(e == CVM_OK && x.as.f.limb[0] == ULONG_MAX-1);
    COVER(e == CVM_BUILTIN && !divisor);
    COVER(e == CVM_BUILTIN && x.as.f.limb[1] == ULONG_MAX && x.as.f.limb[0] == ULONG_MAX);
}

/* PC 7 consumes product m < 2^192 and remainder r < 2^128. Compare
 * against the u64 public input. A wide sum can never alias a low word. */
void final_equation(void)
{
    CvmValue lhs = {0}, sum = {0};
    Felt m, r, total;
    CvmWord a;
    __CPROVER_havoc_object(&m);
    __CPROVER_havoc_object(&r);
    __CPROVER_havoc_object(&a);
    m.limb[3] = 0;
    r.limb[2] = r.limb[3] = 0;
    lhs.kind = sum.kind = CVM_FELT;
    lhs.as.f.limb[0] = a;
    felt_add(&total,&m,&r);
    sum.as.f = total;
    int matches = cvm_equal(&lhs, &sum);
    CHECK(matches == (fits(&m) && fits(&r) && m.limb[0] <= a && a-m.limb[0] == r.limb[0]),
          "reconstruction equality iff natural word equation");
    COVER(matches && m.limb[0] && r.limb[0]);
    COVER(!matches && m.limb[0] == ULONG_MAX && r.limb[0] == 1 && !a);
}

/* An admitted expression is a canonical immediate or a direct dereference.
 * The dereference is checked here on a one-cell stack. */
void input_guard(void)
{
    Cvm v = {0};
    Segment segments[2] = {0};
    CvmValue x;
    CvmExpr e;
    __CPROVER_havoc_object(&e);
    __CPROVER_havoc_object(&x);
    segments[1].data = &x;
    segments[1].cap = 1;
    v.segments = segments;
    __CPROVER_assume(admitted_input(&e));
    const Felt *p = simple_input(&v, &e);
    int direct = e.kind == CVM_DEREF && e.a.offset == 0 && x.kind == CVM_FELT;
    CHECK(p == (e.kind == CVM_IMM ? &e.imm : direct ? &x.as.f : NULL),
          "exact expression value and address");
    COVER(p && e.kind == CVM_IMM && e.imm.limb[3] == (1UL<<59) + 17);
    COVER(p && direct);
    COVER(!p && e.kind == CVM_DEREF && e.a.offset == 0);
    COVER(!p && e.kind == CVM_DEREF && e.a.offset != 0);
}

/* Equal destinations must fall back before either output is published. */
void alias_guard(void)
{
    Cvm v = {0};
    Segment segments[2] = {0};
    CvmHint h = {0};
    CvmValue x, saved;
    __CPROVER_havoc_object(&x);
    x.kind = CVM_EMPTY;
    saved = x;
    segments[1].data = &x;
    segments[1].cap = 1;
    v.segments = segments;
    h.kind = CVM_DIVMOD;
    h.args[0].kind = h.args[1].kind = CVM_IMM;
    h.args[0].imm.limb[0] = 5;
    h.args[1].imm.limb[0] = 3;
    int ok = simple_hint(&v, &h, CVM_DIVMOD);
    CHECK(!ok && !called && !segments[1].used && unchanged(saved,x),
          "overlapping output locations are rejected atomically");
    COVER(!ok && !called);
}

#ifdef HINT_DECODER
#include "hint_image.h"

/* The typed Lean program generates the wire image and expected decoded
 * operations independently. Follow the decoder's own instruction widths. */
void decode_image(void)
{
    size_t pc = 0;
    CvmInsn d;
    for (size_t i = 0; i < sizeof expected / sizeof *expected; ++i) {
        const CvmInsn *e = &expected[i];
        int ok = cvm_decode(&d, image[pc], 0);
        CHECK(ok && cvm_supported(&d), "accepted by the strict wire decoder");
        CHECK(d.dst == e->dst && d.op0 == e->op0 && d.op1 == e->op1 &&
              d.dst_fp == e->dst_fp && d.op0_fp == e->op0_fp &&
              d.source == e->source && d.res == e->res && d.pc == e->pc &&
              d.ap == e->ap && d.opcode == e->opcode && d.ext == e->ext,
              "exact decoded instruction");
        ++pc;
        if (d.source == 1) {
            CHECK((pc == 2 && image[pc] == 1) || (pc == 9 && image[pc] == 3),
                  "immediate and program counter");
            ++pc;
        }
    }
    CHECK(pc == 13 && pc == sizeof image / sizeof *image, "consumed whole image");
    COVER(pc == 13 && d.opcode == 2);
}
#endif

/* PC 6. Discharge the size premise of final_equation for every
 * range-checked quotient in the portable build. */
void product_bound(void)
{
    Felt q, b, m;
    __CPROVER_havoc_object(&q);
    __CPROVER_havoc_object(&b);
    q.limb[2] = q.limb[3] = 0;
    b.limb[1] = b.limb[2] = b.limb[3] = 0;
    felt_mul(&m, &b, &q);
    CHECK(!m.limb[3], "word times RC128 stays below 2^192");
    COVER(m.limb[2] && b.limb[0] == ULONG_MAX && q.limb[1] == ULONG_MAX);
}
