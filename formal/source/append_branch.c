/* A conditional jump reads the assigned [ap-1] immediately after a
 * guarded append. Compare the production value helper with ordinary
 * branch admission, and check the jump independently of both paths. */
#include "specialize.h"

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif

enum { CELLS = 5 };

void appended_jump(void)
{
    Cvm fast = {0}, plain = {0};
    Segment segments[2] = {0};
    CvmValue stack[CELLS];
    CvmInsn d = {0};
    CvmWord target;
    size_t i, ap, fp, pc;
    unsigned char direct[CELLS], replay[CELLS];
    int extra, decoded, jumped, zero;
    __CPROVER_havoc_object(&stack);
    __CPROVER_havoc_object(&target);
    __CPROVER_havoc_object(&direct);
    __CPROVER_havoc_object(&ap);
    __CPROVER_havoc_object(&fp);
    __CPROVER_havoc_object(&pc);
    __CPROVER_havoc_object(&extra);
    /* run_class continues from an append only with AP below the limit.
     * The old FP was ready before that append. The fresh predicate is
     * already assigned and marked, and the plan admits a two-word jnz. */
    __CPROVER_assume(ap >= 2 && ap < CELLS && fp >= 1 && fp < ap);
    __CPROVER_assume(stack[fp-1].kind);
    __CPROVER_assume(stack[ap-1].kind == CVM_FELT || stack[ap-1].kind == CVM_PTR);
    __CPROVER_assume(direct[ap-1] == 1);
    __CPROVER_assume(pc <= ULONG_MAX/sizeof(CvmValue)-2);
    __CPROVER_assume(extra == 0 || extra == 1);
    for (i = 0; i < CELLS; ++i) replay[i] = direct[i];
    decoded = cvm_decode(&d,extra ? 0x0a0680017fff7fffUL : 0x020680017fff7fffUL,0);
    CHECK(decoded && cvm_supported(&d) && d.pc == 4 && !d.dst_fp && d.dst == -1,
          "both jump encodings read the last append");
    segments[1].cap = CELLS;
    segments[1].used = ap;
    segments[1].data = stack;
    fast.segments = segments;
    fast.r.pc.off = pc;
    fast.r.ap = ap;
    fast.r.fp = fp;
    plain = fast;

    zero = stack[ap-1].kind == CVM_FELT &&
           !stack[ap-1].as.f.limb[0] && !stack[ap-1].as.f.limb[1] &&
           !stack[ap-1].as.f.limb[2] && !stack[ap-1].as.f.limb[3];
    cvm_branch_value(&fast,&d,target,stack+(ap-1));
    jumped = cvm_branch(&plain,&d,target);
    CHECK(jumped, "ordinary branch accepts the post-append state");
    CHECK(SAME(fast.r.pc,plain.r.pc) && fast.r.fp == plain.r.fp && fast.r.ap == plain.r.ap,
          "branch registers agree");
    CHECK(!fast.r.pc.seg && fast.r.pc.off == (zero ? pc+2 : target), "only the zero felt falls through");
    CHECK(fast.r.ap == ap+extra && fast.r.fp == fp, "AP grows by the encoded amount");

    /* Model the two marking rules independently of the register helpers. */
    direct[fp-1] = 1;
    replay[fp-1] = 1;
    replay[ap-1] = 1;
    for (i = 0; i < CELLS; ++i)
        CHECK(direct[i] == replay[i], "marking the predicate again is redundant");
    COVER(zero && extra && fast.r.pc.off != target);
    COVER(!extra && stack[ap-1].kind == CVM_FELT && !stack[ap-1].as.f.limb[0] &&
          stack[ap-1].as.f.limb[3] && fast.r.pc.off != pc+2);
    COVER(stack[ap-1].kind == CVM_PTR && !stack[ap-1].as.p.off && fast.r.pc.off != pc+2);
}
