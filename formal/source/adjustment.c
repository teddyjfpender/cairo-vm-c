/* Check both the actual tag guard and the assignment in the class
 * interpreter. Use a 257-bit sum, so reference addition never wraps.
 * The full-field fallback is linked from src/felt.c, not assumed. */
#include <assert.h>
#include "class_loop.h"
#include "hints.c"

typedef unsigned __CPROVER_bitvector[257] Exact;
extern unsigned long nondet_word(void);
extern long nondet_long(void);
extern _Bool nondet_bool(void);

static Exact number(const Felt *x)
{
    return (Exact)x->limb[0] | ((Exact)x->limb[1] << 64) |
           ((Exact)x->limb[2] << 128) | ((Exact)x->limb[3] << 192);
}

int main(void)
{
    const Exact prime = ((Exact)1 << 251) + ((Exact)17 << 192) + 1;
    const Exact limit = (Exact)1 << 64;
    CvmValue x = {0}, dst = {0};
    Felt n = {{nondet_word(),nondet_word(),nondet_word(),nondet_word()}};
    Exact k = number(&n), sum;
    int hit;
    __CPROVER_assume(k < prime);
    assert(word_adjustment(&n) == (k < limit || prime-k < limit));
    if (!word_adjustment(&n)) return 0;
    if (nondet_bool()) {
        x.kind = CVM_PTR;
        x.as.p.seg = nondet_long();
        x.as.p.off = nondet_word();
        sum = (Exact)x.as.p.off + k;
    } else {
        x.kind = CVM_FELT;
        x.as.f.limb[0] = nondet_word();
        x.as.f.limb[1] = nondet_word();
        x.as.f.limb[2] = nondet_word();
        x.as.f.limb[3] = nondet_word();
        __CPROVER_assume(number(&x.as.f) < prime);
        sum = number(&x.as.f) + k;
    }
    if (sum >= prime) sum -= prime;
    hit = append_adjustment(&dst,&x,&n);
    assert(hit == (x.kind == CVM_FELT || sum < limit));
    if (!hit) {
        assert(!dst.kind);
    } else if (x.kind == CVM_PTR) {
        assert(dst.kind == CVM_PTR && dst.as.p.seg == x.as.p.seg && dst.as.p.off == sum);
    } else {
        assert(dst.kind == CVM_FELT && number(&dst.as.f) == sum);
    }
    return 0;
}
