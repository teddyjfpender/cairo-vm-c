/* The inline hint handler no longer checks its operands at run time. Prove
 * for every hint a caller can pass, valid or not, that prepare_direct grants
 * a tag only to operands that satisfy the assumptions of hint.c. */
#include "hints.c"
#include "admitted.h"

#define CHECK(b, s) __CPROVER_assert((b), s)
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif

static int immediate(const CvmExpr *e, CvmWord one, CvmWord two)
{
    return e->kind == CVM_IMM && !e->imm.limb[0] && e->imm.limb[1] == one &&
           e->imm.limb[2] == two && !e->imm.limb[3];
}

void admission(void)
{
    CvmHint h;
    unsigned tag;
    int pair;
    __CPROVER_havoc_object(&h);
    tag = prepare_direct(&h);
    COVER(!tag && h.kind == CVM_DIVMOD);
    COVER(tag == Q_DIV64);
    COVER(tag == CVM_DIVMOD && h.args[1].kind == CVM_DEREF && h.args[1].a.offset == -32768);
    COVER(tag == CVM_SPLIT && h.args[2].kind == CVM_IMM);
    if (!tag) return;
    pair = h.kind == CVM_DIVMOD || h.kind == CVM_SPLIT || h.kind == CVM_WIDE;
    CHECK(tag == (unsigned)h.kind || (tag == CVM_LE && h.kind == CVM_LE_ADDR) ||
          (tag == Q_LT128 && h.kind == CVM_LT && immediate(h.args+1,0,1)) ||
          (tag == Q_DIV64 && h.kind == CVM_DIVMOD && immediate(h.args+1,1,0)) ||
          (tag == Q_DIV128 && h.kind == CVM_DIVMOD && immediate(h.args+1,0,1)),
          "a tag names the hint's own operation, or its case for a known divisor");
    CHECK(pair || tag == CVM_LT || tag == CVM_LE || tag == Q_LT128, "no other hint gets a tag");
    CHECK(admitted_input(h.args) && admitted_input(h.args+1), "both inputs are admitted");
    CHECK(tag != CVM_SPLIT || admitted_input(h.args+2), "the cap of a split is admitted");
    CHECK(admitted_ref(h.out), "the first result is admitted");
    CHECK(!pair || admitted_ref(h.out+1), "the second result is admitted");
}
