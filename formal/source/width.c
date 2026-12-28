/* The table that says which hints run before each word. Its entries have four bytes, and a
 * table with more hints than they can count is refused. cvm_plan_hints takes the room for a
 * table and then fills it. `room` proves the first half and `intervals` the second, with the
 * same functions. Between them the memory changes: one allocation there, an array of its own
 * for each part here, because CBMC cannot follow the tags through bytes that are shared.
 * Only the largest number of hints is small here, four, to see both sides of it. `exact` is
 * the step to the real number. tests/store.c and tests/steps.c run tables with more than
 * 65,535 hints, which two bytes could not count. */
#include "internal.h"
#include "../../src/hints.c"

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif
extern size_t nondet_size(void);
extern _Bool nondet_bool(void);
#ifndef HINTS
#define HINTS 1
#endif
enum { WORDS = 3 };

/* An index that fits is stored as it is. For the real limit, compiled without the small one. */
void exact(void)
{
    size_t j = nondet_size();
    if (j <= CVM_HINTS_MOST) CHECK((size_t)(unsigned)j == j, "an index keeps its value");
    CHECK(CVM_HINTS_MOST < ULONG_MAX, "there are tables on both sides");
    COVER(j == CVM_HINTS_MOST);
}

/* The parts of a table for HINTS hints and up to WORDS words lie behind each other in what was
 * allocated, so what is written to one of them changes no other. No hint has a part of its own
 * if there is none. */
void room(void)
{
    static CvmProgram p;
    CvmHints *h;
    size_t n;
    p.count = n = nondet_size();
    __CPROVER_assume(n <= WORDS);
    h = table_room(&p,HINTS);
    CHECK(HINTS <= CVM_HINTS_MOST || !h, "a table that is too long is refused");
    COVER(h && n == WORDS);
    if (!h) return;
    CHECK(h->program == &p && (h->hints != NULL) == (HINTS != 0), "the table is of this program");
    CHECK((char *)h->prepared == (char *)(h->bounds+n+1) && (char *)h->ops == (char *)(h->prepared+n) &&
          h->direct == h->ops+n+1, "the parts lie behind each other");
    CHECK(__CPROVER_POINTER_OFFSET(h->bounds) == 0 &&
          __CPROVER_OBJECT_SIZE(h->bounds) == __CPROVER_POINTER_OFFSET(h->direct)+HINTS,
          "the last part ends with the allocation");
    CHECK(!h->hints || (__CPROVER_POINTER_OFFSET(h->hints) == 0 &&
          __CPROVER_OBJECT_SIZE(h->hints) == HINTS*sizeof(CvmHint)), "every hint has its row");
    cvm_hints_free(h);
}

/* HINTS hints at any places in order, in a program of three words of any forms. */
void intervals(void)
{
    static CvmValue image[WORDS];
    static Plan plan[WORDS];
    static CvmProgram p;
    static CvmHint rows[HINTS+1];
    static unsigned bounds[WORDS+1];
    static CvmPrepared prepared[WORDS];
    static unsigned char ops[WORDS+1], direct[HINTS+1];
    static CvmHint copy[HINTS+1];
    static CvmHints parts;
    CvmHints *h = &parts;
    size_t i, w, k, count = 0;
    int kind;
    p.count = WORDS;
    p.image = image;
    p.plan = plan;
    for (i = 0; i < WORDS; ++i) {
        kind = (int)(nondet_size()%4);
        plan[i].valid = 1;
        plan[i].kind = (unsigned char)(kind == 0 ? CVM_CALL : kind == 1 ? CVM_RET :
                                       kind == 2 ? CVM_BRANCH : CVM_PLAIN);
        plan[i].argument = (unsigned)nondet_size();
    }
    for (i = 0; i < HINTS; ++i) {
        rows[i].kind = nondet_bool() ? CVM_LT : CVM_SYSCALL;
        rows[i].pc = nondet_size();
        __CPROVER_assume(rows[i].pc < WORDS && (!i || rows[i-1].pc <= rows[i].pc));
    }
    h->program = &p;
    h->bounds = bounds;
    h->prepared = prepared;
    h->ops = ops;
    h->direct = direct;
    h->hints = copy;
    fill_table(h,rows,HINTS);
    CHECK(h->bounds[0] == 0 && h->bounds[WORDS] == HINTS, "the intervals cover all hints");
    w = nondet_size();
    k = nondet_size();
    __CPROVER_assume(w < WORDS);
    CHECK(h->bounds[w] <= h->bounds[w+1], "no interval runs backwards");
    if (k < HINTS)
        CHECK((h->bounds[w] <= k && k < h->bounds[w+1]) == (rows[k].pc == w),
              "a hint is in the interval of its word and in no other");
    for (i = 0; i < HINTS; ++i) count += rows[i].pc == w;
    CHECK((h->ops[w] >= OP_HINT) == (count != 0), "a word is marked if and only if it has a hint");
    CHECK(h->ops[w] != OP_FUSED || (count == 1 && plan[w].kind == CVM_BRANCH),
          "a jump is joined with exactly one comparison");
    /* A call runs the first instruction of its target at once only past no hint. */
    if (h->ops[w] == OP_LEAF)
        CHECK(plan[w].kind == CVM_CALL && plan[w].argument < WORDS &&
              plan[plan[w].argument].kind == CVM_RET && h->ops[plan[w].argument] < OP_HINT,
              "a call that returns at once leads to a return without a hint");
    CHECK(h->ops[WORDS] == CVM_PLAIN, "the end is marked as plain");
    COVER(h->ops[w] == OP_LEAF);
    COVER(HINTS && count == HINTS && w == WORDS-1);
}
