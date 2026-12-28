/* The table that says which hints run before each word. Its entries have two bytes in a
 * class with up to 65,535 hints and eight in a larger one. The table is the real one, built by
 * cvm_plan_hints. Only the number where it changes its form is small here: two hints, and
 * an index that wraps after two, as two bytes wrap after 65,535. So a table that keeps
 * the short form for one hint too many gives a wrong interval here as well. `exact` is the
 * step to the real number, and tests/store.c has classes with 65,535 and 65,536 hints. */
#include "internal.h"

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
    if (j <= CVM_COMPACT_MOST) CHECK((size_t)CVM_COMPACT(j) == j, "an index keeps its value");
    CHECK(CVM_COMPACT_MOST < ULONG_MAX, "there are classes on both sides");
    COVER(j == CVM_COMPACT_MOST);
}

/* HINTS hints at any places in order, in a program of three words of any forms. */
void intervals(void)
{
    static CvmValue image[WORDS];
    static Plan plan[WORDS];
    static CvmProgram p;
    static CvmHint rows[HINTS+1];
    CvmHints *h;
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
        plan[i].argument = nondet_size();
    }
    for (i = 0; i < HINTS; ++i) {
        rows[i].kind = nondet_bool() ? CVM_LT : CVM_SYSCALL;
        rows[i].pc = nondet_size();
        __CPROVER_assume(rows[i].pc < WORDS && (!i || rows[i-1].pc <= rows[i].pc));
    }
    h = cvm_plan_hints(&p,rows,HINTS);
    __CPROVER_assume(h != NULL);
    CHECK((h->wide != NULL) == (HINTS > CVM_COMPACT_MOST) && !h->wide == (h->compact != NULL),
          "the table has the form for its number of hints");
    CHECK(CVM_BOUND(h,0) == 0 && CVM_BOUND(h,WORDS) == HINTS, "the intervals cover all hints");
    w = nondet_size();
    k = nondet_size();
    __CPROVER_assume(w < WORDS);
    CHECK(CVM_BOUND(h,w) <= CVM_BOUND(h,w+1), "no interval runs backwards");
    if (k < HINTS)
        CHECK((CVM_BOUND(h,w) <= k && k < CVM_BOUND(h,w+1)) == (rows[k].pc == w),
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
