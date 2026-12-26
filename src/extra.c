/* Standalone witness producers for cairo-lang-runner 2.19 core hints. */
#include "extra.h"
#include "internal.h"

static const Felt zero = {{0, 0, 0, 0}};

static int less_equal(const Felt *a, const Felt *b)
{
    int i;

    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i];
    return 1;
}

int cvm_le_addr(Felt *out, const CvmValue *lhs, const CvmValue *rhs)
{
    int result;

    if ((lhs->kind != CVM_PTR && (lhs->kind != CVM_FELT || !felt_valid(&lhs->as.f))) ||
        (rhs->kind != CVM_PTR && (rhs->kind != CVM_FELT || !felt_valid(&rhs->as.f))))
        return 0;
    if (lhs->kind != rhs->kind)
        result = lhs->kind == CVM_PTR;
    else if (lhs->kind == CVM_FELT)
        result = less_equal(&lhs->as.f, &rhs->as.f);
    else
        result = lhs->as.p.seg < rhs->as.p.seg ||
            (lhs->as.p.seg == rhs->as.p.seg && lhs->as.p.off <= rhs->as.p.off);
    *out = zero;
    out->limb[0] = result;
    return 1;
}

/* Append one base-four digit. Trial and remainder are below 2^130. */
static void append_pair(Felt *out, const Felt *x, CvmWord digit)
{
    out->limb[3] = 0;
    out->limb[2] = (x->limb[2] << 2) | (x->limb[1] >> 62);
    out->limb[1] = (x->limb[1] << 2) | (x->limb[0] >> 62);
    out->limb[0] = (x->limb[0] << 2) | digit;
}

/* Read two bits at a time. If the previous prefix was q^2 + r,
 * the extended one is (2q)^2 + 4r + digit. Increasing 2q by one
 * costs 4q+1 from that remainder. At exit 0 <= r <= 2q. */
static void integer_root(Felt *q, Felt *r, const CvmWord x[4])
{
    Felt trial;
    int i, next;

    *q = *r = zero;
    for (i = 127; i >= 0; --i) {
        append_pair(r, r, (x[i/32] >> (2*(i%32))) & 3);
        append_pair(&trial, q, 1);
        next = less_equal(&trial, r);
        if (next) felt_sub(r, r, &trial);
        q->limb[1] = (q->limb[1] << 1) | (q->limb[0] >> 63);
        q->limb[0] = (q->limb[0] << 1) | (CvmWord)next;
    }
}

int cvm_isqrt(Felt *out, const Felt *value)
{
    Felt q, r;

    if (!felt_valid(value)) return 0;
    integer_root(&q, &r, value->limb);
    *out = q;
    return 1;
}

int cvm_isqrt256(Felt out[5], const Felt in[2])
{
    CvmWord x[4];
    Felt q, r, t;
    int i;

    for (i = 0; i < 2; ++i) {
        if (in[i].limb[2] | in[i].limb[3]) return 0;
        x[2*i] = in[i].limb[0];
        x[2*i+1] = in[i].limb[1];
    }
    integer_root(&q, &r, x);
    felt_add(&t, &q, &q);
    felt_sub(&t, &t, &r);
    for (i = 0; i < 5; ++i) out[i] = zero;
    out[0].limb[0] = q.limb[0];
    out[1].limb[0] = q.limb[1];
    out[2].limb[0] = r.limb[0];
    out[2].limb[1] = r.limb[1];
    out[3].limb[0] = r.limb[2];
    out[4].limb[0] = t.limb[2] != 0;
    return 1;
}

int cvm_field_sqrt(Felt *out, const Felt *value)
{
    Felt t;

    if (!felt_valid(value)) return 0;
    if (felt_sqrt(out, value)) return 1;
    felt_add(&t, value, value);
    felt_add(&t, &t, value);
    return felt_sqrt(out, &t);
}

/* AssertLeFindSmallArcs sorts (length,index) pairs. Stable insertion
 * preserves the original index order when two lengths coincide. */
int cvm_small_arcs(Felt out[4], const Felt *a, const Felt *b)
{
    static const Felt last = {{0, 0, 0, 0x0800000000000011UL}};
    /* ceil(p / (3*2^128)) and ceil(p / (2*2^128)). */
    static const CvmWord divisors[2][4] = {
        {0x5555555555555556UL, 0x02aaaaaaaaaaaab0UL, 0, 0},
        {0x8000000000000001UL, 0x0400000000000008UL, 0, 0}
    };
    int order[3] = {0, 1, 2};
    Felt length[3];
    int i, j, k;

    if (!felt_valid(a) || !felt_valid(b)) return 0;
    length[0] = *a;
    felt_sub(&length[1], b, a);
    felt_sub(&length[2], &last, b);
    for (i = 1; i < 3; ++i) {
        k = order[i];
        j = i;
        while (j && !less_equal(&length[order[j-1]], &length[k])) {
            order[j] = order[j-1];
            --j;
        }
        order[j] = k;
    }
    for (i = 0; i < 2; ++i)
        cvm_divrem(out[2*i+1].limb, out[2*i].limb,
                   length[order[i]].limb, 4, divisors[i]);
    return order[2] + 1;
}
