/* What hint.c may assume about a hint that takes the direct path. admit.c
 * proves the same predicates about prepare_direct, which grants that path. */
static int admitted_ref(const CvmRef *r)
{
    return (r->fp == 0 || r->fp == 1) && r->offset >= -32768 && r->offset <= 32767;
}

/* A canonical immediate, or a direct dereference. */
static int admitted_input(const CvmExpr *e)
{
    CvmWord high = (1UL<<59) + 17;
    int canonical = e->imm.limb[3] < high ||
        (e->imm.limb[3] == high &&
         !e->imm.limb[2] && !e->imm.limb[1] && !e->imm.limb[0]);
    return (e->kind == CVM_IMM && canonical) ||
           (e->kind == CVM_DEREF && admitted_ref(&e->a));
}
