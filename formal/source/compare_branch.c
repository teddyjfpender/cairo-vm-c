/* A fused compare must have exactly the effects of simple_hint followed
 * by cvm_branch, and mark the two cells that the branch reads. On refusal
 * neither the hint nor the branch has run, and nothing is marked.
 * Keep stack aliases, all four limbs and both register bases symbolic. */
#include "class_loop.h"
#include "admitted.h"

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif

enum { CELLS = 4 };

void fused_jump(void)
{
    Cvm fast = {0}, plain = {0};
    Segment a[2] = {0}, b[2] = {0};
    CvmValue actual[CELLS], expected[CELLS];
    CvmHint h;
    Plan z;
    size_t i;
    const unsigned tag = PREDICATE;
    int ok, same, made, jumped;
    unsigned char marks[CELLS] = {0};
    CvmRegs start;
    size_t read;
    __CPROVER_havoc_object(&h);
    __CPROVER_havoc_object(&z);
    __CPROVER_havoc_object(&actual);
    __CPROVER_havoc_object(&fast.r);
    __CPROVER_havoc_object(&a[1].used);
    __CPROVER_assume(a[1].used <= CELLS);
    a[1].cap = CELLS;
    a[1].data = actual;
    b[1] = a[1];
    b[1].data = expected;
    for (i = 0; i < CELLS; ++i) {
        if (i >= a[1].used) __CPROVER_assume(actual[i].kind == CVM_EMPTY);
        expected[i] = actual[i];
    }
    fast.segments = a;
    plain.segments = b;
    plain.r = fast.r;
    /* prepare_direct proves admission in admit.c. The plan supplies
     * one relative conditional jump with no update or a unit AP step. */
    __CPROVER_assume(admitted_input(h.args) && admitted_input(h.args+1) && admitted_ref(h.out));
    __CPROVER_assume(z.insn.dst_fp <= 1 && (!z.insn.ap || z.insn.ap == 2));
    /* plan_ops fuses only a jump that reads the output of the hint. */
    __CPROVER_assume(z.insn.dst_fp == h.out[0].fp && z.insn.dst == h.out[0].offset);
    __CPROVER_assume(fast.r.pc.seg == 0 && fast.r.pc.off <= ULONG_MAX/sizeof(CvmValue)-2);
    start = fast.r;
    ok = cvm_compare_branch(&fast,&z,&h,tag,marks);
    COVER(ok && fast.r.pc.off == z.argument && z.argument != plain.r.pc.off+2);
    COVER(ok && fast.r.pc.off != z.argument);
    COVER(ok && z.insn.dst_fp && z.insn.ap == 2);
    COVER(ok && a[1].used == b[1].used);
    COVER(!ok && fast.r.fp == 0);
    if (ok) {
        made = simple_hint(&plain,&h,tag);
        jumped = cvm_branch(&plain,&z.insn,z.argument);
        CHECK(made, "fused predicate can be proposed separately");
        CHECK(jumped, "independent branch is admitted");
    }
    CHECK(SAME(fast.r.pc,plain.r.pc) && fast.r.ap == plain.r.ap && fast.r.fp == plain.r.fp,
          "registers agree, including on refusal");
    CHECK(a[1].used == b[1].used, "stack extent agrees");
    same = 1;
    for (i = 0; i < CELLS; ++i)
        same &= actual[i].kind == expected[i].kind &&
                cvm_felt_equal(&actual[i].as.f,&expected[i].as.f);
    CHECK(same, "all cells agree, including on refusal");
    read = (z.insn.dst_fp ? start.fp : start.ap)+(size_t)z.insn.dst;
    same = 1;
    for (i = 0; i < CELLS; ++i) same &= marks[i] == (ok && (i == start.fp-1 || i == read));
    CHECK(same, "exactly the cells of a fused branch are marked");
}
