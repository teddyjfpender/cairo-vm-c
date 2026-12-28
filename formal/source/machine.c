/* A worker keeps one machine for each depth and gives it to one class after another. The
 * three proofs here are the three moments of such a change. Each starts from any state
 * that the one before can leave, so they hold for any number of calls, whatever the
 * classes were and however a call ended.
 *
 *   laid      Any class is bound. The machine has the segments that a new one for this
 *             class would have, and the class of the call before is not looked at.
 *   wiped     A call has ended somehow. Every cell, count, name of a builtin, narrowed
 *             segment, register and remembered row is as in a new machine.
 *   unmarked  The marks of the touched cells are gone, and the holes were counted right.
 *
 * `wiped` starts from one rule of the memory: a cell at or behind the used length was
 * never written. tests/steps.c compares all cells of the segments, also those, after
 * every run. That is a test and no proof. */
#include <string.h>
#include "internal.h"
extern CvmValue nondet_value(void);

/* CBMC puts zeros byte by byte, which is slow for a length that it does not know. Cells
 * are cleared one after another here. */
static void *cleared(void *to, size_t n)
{
    static const CvmValue zero;
    CvmValue *x = to;
    size_t at;
    for (at = 0; at < n; at += sizeof *x) *x++ = zero;
    __CPROVER_assert(at == n, "whole cells are cleared");
    return to;
}
#undef memset
#define memset(to,c,n) (sizeof *(to) == sizeof(CvmValue) ? cleared((to),(n)) : (memset)((to),(c),(n)))
#include "../../src/store.c"
#include "../../src/engine.c"
#include "../../src/call.c"

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif
extern size_t nondet_size(void);
extern _Bool nondet_bool(void);

/* The bits above the limit are zero from the start, which saves the solver most of its work. */
static size_t upto(size_t least, size_t most)
{
    size_t n = nondet_size(), mask = most;
    mask |= mask >> 1;
    mask |= mask >> 2;
    mask |= mask >> 4;
    mask |= mask >> 8;
    mask |= mask >> 16;
    n &= mask;
    __CPROVER_assume(n >= least && n <= most);
    return n;
}

/* ---- laid ---------------------------------------------------------------- */

/* Segments from 256 cells on have two cells behind them, so allow more than that. */
enum { MOST = 260, ALL = CVM_CONTRACT_BUILTINS+4 };
#ifndef NOW                     /* the builtins of the class that is bound */
#define NOW 0
#endif
/* The words of the class before and of this one. As powers of two above the lengths of the
 * segments they cancel out before the solver sees them. */
#ifndef BEFORE_WORDS
#define BEFORE_WORDS 1024
#define NOW_WORDS 4096
#endif
static CvmValue pool[1+ALL*(MOST+2)];
static Segment segments[ALL];
static Storage space;
static CvmWorker worker;
static CvmCall calls[1];
static size_t caps[ALL];

/* How many cells are reserved for segment i of a class with this many builtins. Behind the
 * code there are the return and room for what a class writes there, see grow in call.c.
 * Written from docs/host.md and not from slice() and bind(). */
static size_t length(size_t i, size_t ports)
{
    return !i ? 1+worker.limits.cells : i == 1 ? worker.limits.stack :
        i < ports+2 ? worker.limits.builtin_cells : worker.limits.cells;
}

static CvmProgram first, program;
static CvmClass image;
static CvmLegacyKind kinds[1];

/* One class after another one with `before` builtins, or in a new machine. */
static void follow(size_t before, int fresh)
{
    static CvmEntry now;
    static const Frame none;
    Frame f = none;
    size_t i, at;
    now.count = NOW;
    f.w = &worker;
    f.vm = &space.vm;
    space.cells = pool;
    space.vm.segments = segments;
    space.vm.count = ALL;
    /* What cvm_machine reserves for the first class, whatever comes later. */
    (void)reserve_caps(&worker,first.count);
    space.vm.program = &first;
    __CPROVER_assume(reservation(&first,caps,ALL,&space.total));
    CHECK(space.total <= sizeof pool/sizeof *pool, "the pool of this proof is large enough");
    if (!fresh) for (i = 2; i < ALL; ++i) caps[i] = length(i,before);
    slice(&space.vm,caps);
    space.vm.program = NULL;            /* the class of the call before may be gone */

    CHECK(bind(&f,&image,&now) == CVM_OK, "every class fits into what was reserved once");
    CHECK(space.vm.program == &program, "the machine has the new class");
    for (at = i = 0; i < ALL; ++i) {
        CHECK(segments[i].data == pool+at, "each segment begins where the one before ends");
        CHECK(segments[i].cap == (i ? length(i,NOW) : program.count+!image.legacy),
              "each segment has the length of its use, and the code is closed");
        CHECK(segments[i].used == (i ? 0 : program.count), "only the code is there");
        at += length(i,NOW)+(length(i,NOW) >= 256 ? 2 : 0);
    }
    CHECK(at <= space.total, "the segments lie inside what was reserved");
    COVER(worker.limits.cells != worker.limits.builtin_cells);
    COVER(worker.limits.cells >= 256 && image.legacy);
}

void laid(void)
{
    CvmLimits *l = &worker.limits;
    size_t before;
    l->segments = ALL;
    l->stack = 255+upto(0,3);
    l->cells = 255+upto(0,3);
    l->builtin_cells = 255+upto(0,3);
    worker.caps = caps;
    worker.calls = calls;
    worker.status = CVM_RETURNED;
    calls[0].count = upto(0,MOST);
    __CPROVER_assume(calls[0].count <= l->cells);
    first.count = BEFORE_WORDS;
    program.count = NOW_WORDS;
    image.program = &program;
    if (nondet_bool()) image.legacy = kinds;
#ifdef BEFORE
    before = BEFORE;
    follow(before,before > CVM_CONTRACT_BUILTINS);
#else
    for (before = 0; before <= CVM_CONTRACT_BUILTINS+1; ++before)
        follow(before,before > CVM_CONTRACT_BUILTINS);
#endif
}

/* ---- wiped --------------------------------------------------------------- */

enum { FEW = 5, CELLS = 2, CODE = 4 };

extern Cvm nondet_vm(void);
extern Segment nondet_segment(void);
extern PairMemo nondet_pairs(void);
extern ResultMemo nondet_results(void);

void wiped(void)
{
    static CvmProgram program;
    static CvmValue data[FEW][CELLS+1];
    static PairMemo pairs;
    static ResultMemo results;
    Cvm v;
    size_t i, j, first = upto(2,FEW), use[FEW];
    v = nondet_vm();
    pairs = nondet_pairs();
    results = nondet_results();
    for (i = 0; i < FEW; ++i) {
        segments[i] = nondet_segment();
        for (j = 0; j <= CELLS; ++j) data[i][j] = nondet_value();
    }
    program.count = CODE;
    v.program = &program;
    v.segments = segments;
    v.count = FEW;
    v.temps = NULL;
    v.dict = NULL;              /* check_remembered_reset in dict_cbmc.c */
    v.pairs = &pairs;
    v.results = &results;
    /* Behind the code are the return and what the class wrote there. A builtin keeps its
     * length in a call. Any other segment may have been narrowed, down to nothing, and
     * may have grown again. */
    for (i = 0; i < FEW; ++i) {
        use[i] = upto(0,CELLS+!i);
        segments[i].data = data[i];
        segments[i].used = use[i]+(i ? 0 : CODE);
        if (!i) segments[i].cap = CODE+1+CELLS;
        else if (i < first) segments[i].cap = CELLS;
        else __CPROVER_assume(segments[i].cap >= use[i] && segments[i].cap <= CELLS);
        if (i < 2) {
            segments[i].builtin = CVM_NONE;
            segments[i].arena_info = 0;
            segments[i].signatures = NULL;
            segments[i].signature_count = 0;
        }
        for (j = use[i]; j <= CELLS; ++j) __CPROVER_assume(!data[i][j].kind);
    }
    cvm_clear(&v,first,CELLS);
    i = upto(0,FEW-1);
    j = upto(0,CELLS);
    CHECK(!data[i][j].kind, "no cell has a value");
    CHECK(segments[i].data == data[i] && segments[i].cap == (i ? CELLS : CODE+1+CELLS) &&
          segments[i].used == (i ? 0 : CODE), "all lengths are those of the start");
    CHECK(!segments[i].builtin && !segments[i].arena_info && !segments[i].signatures &&
          !segments[i].signature_count, "no segment has a builtin");
    j = upto(0,CVM_RESULTS-1);
    CHECK(!results.kind[j] && !pairs.valid && !pairs.prefix.valid, "no row is remembered");
    CHECK(!v.r.pc.seg && !v.r.pc.off && !v.r.ap && !v.r.fp, "the registers are zero");
    CHECK(!v.blakes && !v.sign_at_write && !v.hint_failed && !v.pairs_signed && !v.signed_count &&
          !v.point_index && !v.excluded_arc && !v.constant_next.seg && !v.constant_next.off,
          "nothing else is left of the call");
    COVER(use[0] == CELLS+1 && use[1] && first == 3 && use[2] && use[3] && use[4]);
    COVER(!use[4] && first == FEW);
}

/* ---- unmarked ------------------------------------------------------------- */

void unmarked(void)
{
    static CvmProgram program;
    static CvmValue data[1+FEW*CELLS];
    static unsigned char seen[1+FEW*CELLS], whole[FEW];
    static size_t count[FEW];
    static CvmTouch t;
    Cvm v = {0};
    size_t i, j, args = upto(0,CELLS), touched, want = 0;
    CvmWord holes;
    program.count = CODE;
    __CPROVER_havoc_object(seen);
    __CPROVER_havoc_object(whole);
    v.program = &program;
    v.segments = segments;
    v.count = FEW;
    t.seen = seen;
    t.count = count;
    t.whole = whole;
    for (i = 0; i < FEW; ++i) {
        segments[i].data = i ? data+1+i*CELLS : data;
        segments[i].cap = CODE+1+CELLS;
        if (i) segments[i].cap = CELLS;
        segments[i].used = i ? upto(0,CELLS) : upto(CODE,CODE+1+CELLS);
        segments[i].builtin = i > 1 && nondet_bool() ? CVM_RANGE128 : CVM_NONE;
        touched = 0;
        for (j = 0; j < CELLS+(size_t)!i; ++j) {
            unsigned char *mark = seen+(segments[i].data-data)+j;
            /* Only used cells outside of builtins are marked, see cvm_touch_cell. */
            __CPROVER_assume(*mark <= 1);
            if (!i || j >= segments[i].used || segments[i].builtin) __CPROVER_assume(!*mark);
            if (i > 1) count[i] += *mark;
            touched += *mark || (i == 1 && j < args && j < segments[1].used);
        }
        if (i && touched && !whole[i]) want += segments[i].used-touched;
    }
    holes = cvm_touch_holes(&v,&t,args);
    CHECK(holes == want, "holes are the untouched cells of touched segments");
    j = upto(0,sizeof seen-1);
    i = upto(0,FEW-1);
    CHECK(!seen[j], "no mark is left");
    CHECK(!count[i], "no count is left");
    COVER(holes >= 3);
}
