#ifndef CVM_SPECIALIZE_H
#define CVM_SPECIALIZE_H
#include "internal.h"
#include "touch.h"

/* A failed guard leaves this instruction untouched for full deduction.
 * All of these paths require a prevalidated plan from the same image. */
#ifndef CVM_BORROW
static int cvm_index(size_t base, int delta, size_t *i)
{
    *i = base + (size_t)delta;
    return delta < 0 ? *i <= base : *i >= base;
}
#endif

static int cvm_felt_zero(const Felt *x)
{
    return !(x->limb[0] | x->limb[1] | x->limb[2] | x->limb[3]);
}

static int cvm_felt_equal(const Felt *a, const Felt *b)
{
    return !((a->limb[0] ^ b->limb[0]) | (a->limb[1] ^ b->limb[1]) |
             (a->limb[2] ^ b->limb[2]) | (a->limb[3] ^ b->limb[3]));
}

/* Only called for arithmetic on two initialized felt operands. Keep
 * the zero shortcut and the caller's kind checks in one dispatch. */
#ifdef __GNUC__
__attribute__((always_inline)) __inline__
#endif
static void cvm_felt_result(Felt *out, const Felt *a, const Felt *b, unsigned op)
{
#ifdef CVM_USE_INT128
    /* Two inputs below 2^192 sum to less than 2^193, below the
     * Cairo prime. Keep the carries in registers for checked sums. */
    if (op == 1 && !(a->limb[3] | b->limb[3])) {
        __uint128_t x, y, z;
        x = (__uint128_t)a->limb[0] + b->limb[0];
        y = (__uint128_t)a->limb[1] + b->limb[1] + (x >> 64);
        z = (__uint128_t)a->limb[2] + b->limb[2] + (y >> 64);
        out->limb[0] = (CvmWord)x;
        out->limb[1] = (CvmWord)y;
        out->limb[2] = (CvmWord)z;
        out->limb[3] = (CvmWord)(z >> 64);
        return;
    }
#endif
    if (cvm_felt_zero(a)) *out = op == 1 ? *b : *a;
    else if (op == 1) felt_add(out,a,b);
    else felt_mul(out,a,b);
}

#ifdef __GNUC__
__attribute__((always_inline)) __inline__
#endif
static int cvm_result(CvmValue *dst, const CvmValue *a, const CvmValue *b,
                      unsigned op)
{
    CvmWord off;
    if (!op) {
        *dst = *b;
        return 1;
    }
    if (a->kind == CVM_FELT && b->kind == CVM_FELT) {
        dst->kind = CVM_FELT;
        cvm_felt_result(&dst->as.f,&a->as.f,&b->as.f,op);
        return 1;
    }
    if (op == 1 && a->kind == CVM_PTR && b->kind == CVM_FELT &&
        FITS_WORD(b->as.f)) {
        off = a->as.p.off + b->as.f.limb[0];
        if (off < a->as.p.off) return 0;
        dst->kind = CVM_PTR;
        dst->as.p.seg = a->as.p.seg;
        dst->as.p.off = off;
        return 1;
    }
    return 0;
}

/* At most two nonzero divisors, scoped to one class loop. A quotient
 * x/y can itself be a divisor in a later equation. Its reciprocal is
 * y*(1/x) when we know 1/x. The first pair is valid at count >= 1,
 * the second only at count == 2. Never cache pointers into VM memory. */
typedef struct {
    int count;
    Felt divisor, inverse, quotient, reciprocal;
} CvmDivisors;

static const Felt *cvm_find_inverse(const CvmDivisors *m, const Felt *x)
{
    if (m->count && cvm_felt_equal(x,&m->divisor)) return &m->inverse;
    if (m->count == 2 && cvm_felt_equal(x,&m->quotient)) return &m->reciprocal;
    return NULL;
}

/* Called only for nonzero x and y. A remembered inverse is a suggestion.
 * The multiplication check that licenses a write is independent of it.
 * Any disagreement transfers the untouched instruction to cvm_execute. */
CVM_APART
static int cvm_quotient(CvmValue *r, const Felt *x, const Felt *y, CvmDivisors *m)
{
    static const Felt one = {{1,0,0,0}};
    const Felt *known;
    Felt inverse, quotient, check;
    if (!m) return 0;
    known = cvm_find_inverse(m,y);
    if (known) inverse = *known;
    else if (!felt_div(&inverse,&one,y)) return 0;
    felt_mul(&quotient,x,&inverse);
    if (!felt_valid(&quotient)) return 0;
    felt_mul(&check,&quotient,y);
    if (!cvm_felt_equal(&check,x)) return 0;
    known = cvm_find_inverse(m,x);
    if (known) {
        felt_mul(&check,y,known);
        m->reciprocal = check;
        m->quotient = quotient;
        m->count = 2;
    } else m->count = 1;
    m->divisor = *y;
    m->inverse = inverse;
    r->as.f = quotient;
    r->kind = CVM_FELT;
    return 1;
}

/* Deduction.subtract_sound covers either missing addend. Use an
 * unsigned magnitude for word-sized values and same-segment offsets.
 * Negate in the field after subtraction to preserve backward deltas. */
static int cvm_inverse(CvmValue *r, const CvmValue *x, const CvmValue *y, unsigned op,
                       CvmDivisors *m)
{
    CvmWord a, b;
    if (x->kind != y->kind) return 0;
    if (x->kind == CVM_FELT) {
        if (op == 2) {
            /* A missing factor is determined only for nonzero y.
             * In particular, 0/0 must fall back. Equality covers the
             * wide carry checks generated for Cairo's integer arithmetic.
             * An exact word quotient also needs no field reduction. */
            if (cvm_felt_zero(&y->as.f)) return 0;
            if (cvm_felt_zero(&x->as.f)) { *r = *x; return 1; }
            if (cvm_felt_equal(&x->as.f,&y->as.f)) a = 1;
            else {
                if (!FITS_WORD(y->as.f)) return cvm_quotient(r,&x->as.f,&y->as.f,m);
                b = y->as.f.limb[0];
                if (b == 1) { *r = *x; return 1; }
                if (!FITS_WORD(x->as.f) || x->as.f.limb[0] % b)
                    return cvm_quotient(r,&x->as.f,&y->as.f,m);
                a = x->as.f.limb[0] / b;
            }
            r->kind = CVM_FELT;
            r->as.f.limb[0] = a;
            r->as.f.limb[1] = r->as.f.limb[2] = r->as.f.limb[3] = 0;
            return 1;
        }
        if (!FITS_WORD(x->as.f) || !FITS_WORD(y->as.f)) {
            felt_sub(&r->as.f,&x->as.f,&y->as.f);
            r->kind = CVM_FELT;
            return 1;
        }
        a = x->as.f.limb[0];
        b = y->as.f.limb[0];
    } else if (op == 1 && x->kind == CVM_PTR && x->as.p.seg == y->as.p.seg) {
        a = x->as.p.off;
        b = y->as.p.off;
    } else return 0;
    r->kind = CVM_FELT;
    r->as.f.limb[1] = r->as.f.limb[2] = r->as.f.limb[3] = 0;
    if (a >= b) r->as.f.limb[0] = a-b;
    else {
        r->as.f.limb[0] = b-a;
        felt_neg(&r->as.f,&r->as.f);
    }
    return 1;
}

/* Each file that includes this has its own copy of all functions. But the two
 * files with the loop of a class share the largest, which do not go into that
 * loop: cpu.c lends them and touch.c borrows them. */
#if defined(CVM_LEND) || defined(CVM_BORROW)
size_t cvm_equation_with(Cvm *v, const CvmInsn *d, CvmDivisors *m);
size_t cvm_append(Cvm *v, const CvmInsn *d, size_t n);
size_t cvm_indirect_step(Cvm *v, const CvmInsn *d, unsigned char *marks, CvmTouch *touch);
#define CVM_LENT
#else
#define CVM_LENT static
#endif

#ifndef CVM_BORROW
/* What cvm_equation_with does not do itself: a, b and dst are the cells of the
 * equation, inside the stack or, for b, the immediate. Apart, because its calls
 * would make the short sums save registers that they do not need. */
CVM_APART
static size_t cvm_equation_rest(Cvm *v, const CvmInsn *d, CvmDivisors *m,
                                CvmValue *a, CvmValue *b, CvmValue *dst)
{
    Segment *s;
    CvmValue t, *fresh = NULL;
    s = v->segments+1;
    /* A known destination may alias either input. Only an empty
     * destination can receive the arithmetic result directly. */
    if (a->kind == CVM_FELT && b->kind == CVM_FELT && d->res) {
        Felt expected;
        if (dst->kind ? dst->kind != CVM_FELT : v->assigned_only) return 0;
        /* One place for both, because this code is large in each build. */
        cvm_felt_result(dst->kind ? &expected : &dst->as.f,&a->as.f,&b->as.f,d->res);
        if (dst->kind) {
            if (!cvm_felt_equal(&expected,&dst->as.f)) return 0;
        } else {
            dst->kind = CVM_FELT;
            fresh = dst;
        }
    } else if (!a->kind) {
        if (!d->res || !dst->kind || !b->kind || v->assigned_only ||
            !cvm_inverse(a,dst,b,d->res,m)) return 0;
        fresh = a;
    } else if (!b->kind) {
        if (v->assigned_only || !dst->kind || d->source == 1) return 0;
        if (!d->res) *b = *dst;
        else if (!cvm_inverse(b,dst,a,d->res,m)) return 0;
        fresh = b;
    } else {
        if (dst->kind) {
            if (!cvm_result(&t,a,b,d->res) || !cvm_equal(&t,dst)) return 0;
        } else {
            if (v->assigned_only || !cvm_result(dst,a,b,d->res)) return 0;
            fresh = dst;
        }
    }
    if (fresh && fresh >= s->data+s->used) s->used = (size_t)(fresh-s->data)+1;
    v->r.pc.off += 1+(d->source == 1);
    if (d->ap == 2) ++v->r.ap;
    return 1;
}

/* Complete or check one direct ASSERT_EQ. There can be at most one
 * unknown for the supported inversions. All three stack addresses are
 * computed before access. An absent alias never receives two writes.
 * Sums of two felts below 2^192, most of all equations, end here. */
CVM_APART
CVM_LENT size_t cvm_equation_with(Cvm *v, const CvmInsn *d, CvmDivisors *m)
{
    Segment *s;
    CvmValue *a, *b, *dst;
    size_t i, j, k, ap, fp, width, base[2];
    CvmWord x[4];
#ifdef CVM_USE_INT128
    __uint128_t sum;
#else
    CvmWord c;
#endif
    s = v->segments+1;
    ap = v->r.ap;
    fp = v->r.fp;
    /* Decoded op0_fp and dst_fp are single bits (CGuards.select). */
    base[0] = ap;
    base[1] = fp;
    /* Capacities are limited by SIZE_MAX / sizeof(CvmValue). With both
     * registers below the midpoint, positive 16-bit offsets cannot wrap,
     * and every wrapped negative offset fails the capacity check. */
    if ((ap | fp) > ULONG_MAX/2) return 0;
    i = base[d->op0_fp] + (size_t)d->op0;
    if (i >= s->cap) return 0;
    k = base[d->dst_fp] + (size_t)d->dst;
    if (k >= s->cap) return 0;
    a = s->data+i;
    dst = s->data+k;
    if (d->source == 1) {
        b = v->program->image+v->r.pc.off+1;
        width = 2;
    } else {
        width = 1;
        j = base[d->source == 2] + (size_t)d->op1;
        if (j >= s->cap) return 0;
        b = s->data+j;
    }
    /* The sum is below 2^193, so it needs no reduction. */
    if (d->res != 1 || a->kind != CVM_FELT || b->kind != CVM_FELT ||
        (a->as.f.limb[3] | b->as.f.limb[3])) return cvm_equation_rest(v,d,m,a,b,dst);
#ifdef CVM_USE_INT128
    sum = (__uint128_t)a->as.f.limb[0] + b->as.f.limb[0];
    x[0] = (CvmWord)sum;
    sum = (__uint128_t)a->as.f.limb[1] + b->as.f.limb[1] + (CvmWord)(sum >> 64);
    x[1] = (CvmWord)sum;
    sum = (__uint128_t)a->as.f.limb[2] + b->as.f.limb[2] + (CvmWord)(sum >> 64);
    x[2] = (CvmWord)sum;
    x[3] = (CvmWord)(sum >> 64);
#else
    x[0] = a->as.f.limb[0] + b->as.f.limb[0];
    c = x[0] < a->as.f.limb[0];
    x[1] = a->as.f.limb[1] + c;
    c = x[1] < c;
    x[1] += b->as.f.limb[1];
    c += x[1] < b->as.f.limb[1];
    x[2] = a->as.f.limb[2] + c;
    c = x[2] < c;
    x[2] += b->as.f.limb[2];
    x[3] = c + (x[2] < b->as.f.limb[2]);
#endif
    if (dst->kind) {
        if (dst->kind != CVM_FELT || ((x[0] ^ dst->as.f.limb[0]) | (x[1] ^ dst->as.f.limb[1]) |
                                      (x[2] ^ dst->as.f.limb[2]) | (x[3] ^ dst->as.f.limb[3]))) return 0;
    } else {
        if (v->assigned_only) return 0;
        dst->kind = CVM_FELT;
        dst->as.f.limb[0] = x[0];
        dst->as.f.limb[1] = x[1];
        dst->as.f.limb[2] = x[2];
        dst->as.f.limb[3] = x[3];
        if (k >= s->used) s->used = k+1;
    }
    v->r.pc.off += width;
    if (d->ap == 2) ++v->r.ap;
    return 1;
}
#endif

static size_t cvm_equation(Cvm *v, const CvmInsn *d)
{
    return cvm_equation_with(v,d,NULL);
}

#ifndef CVM_BORROW
#include "felt_sum.h"

/* A repeated addition of an invariant field word to the preceding
 * result. The caller has already proved all destinations fresh and
 * bounded. Publish the maximal word-sized prefix, never a wrapped sum.
 * The next iteration of the dispatcher handles the first wider result. */
static size_t cvm_progression(CvmValue *dst, size_t n, CvmWord x, CvmWord step)
{
    CvmWord next;
    size_t i;
    for (i = 0; i < n; ++i) {
        next = x + step;
        if (next < x) break;
        dst[i].as.f.limb[0] = next;
        dst[i].as.f.limb[1] = 0;
        dst[i].as.f.limb[2] = 0;
        dst[i].as.f.limb[3] = 0;
        dst[i].kind = CVM_FELT;
        x = next;
    }
    return i;
}

/* Append a complete sequence or a safe prefix. AP can move ahead of used
 * when CASM reserves locals. Unwritten cells in the gap have kind EMPTY. */
CVM_APART
CVM_LENT size_t cvm_append(Cvm *v, const CvmInsn *d, size_t n)
{
    Segment *s;
    CvmValue *a, *b, *dst, tmp;
    size_t ap, fp, i, width, i0, i1;
    s = &v->segments[1];
    ap = v->r.ap;
    fp = v->r.fp;
    if (ap >= s->cap) return 0;
    if (n > s->cap-ap) n = s->cap-ap;
    width = d->source == 1 ? 2 : 1;
    if (!cvm_index(d->op0_fp ? fp : ap,d->op0,&i0) || i0 >= ap) return 0;
    a = s->data + i0;
    if (width == 2) b = v->program->image + v->r.pc.off + 1;
    else {
        if (!cvm_index(d->source == 2 ? fp : ap,d->op1,&i1) || i1 >= ap)
            return 0;
        b = s->data + i1;
    }
    dst = s->data + ap;
    if (ap < s->used || v->assigned_only) {
        if (!dst->kind || !a->kind || !b->kind ||
            !cvm_result(&tmp,a,b,d->res) ||
            !cvm_equal(dst,&tmp)) return 0;
        ++v->r.ap;
        v->r.pc.off += width;
        return 1;
    }
    if (n >= 4 && !d->res && (d->source != 4 || d->op1 == -1) &&
        a->kind && b->kind) {
        cvm_repeat(dst,b,n);
        v->r.ap = s->used = ap+n;
        v->r.pc.off += n*width;
        return n;
    }
    if (n >= 3 && d->res == 1 && !d->op0_fp && d->op0 == -1 &&
        d->source != 4 && a->kind == CVM_FELT && b->kind == CVM_FELT &&
        FITS_WORD(a->as.f) && FITS_WORD(b->as.f)) {
        i = cvm_progression(dst,n,a->as.f.limb[0],b->as.f.limb[0]);
        if (i) {
            v->r.ap = s->used = ap+i;
            v->r.pc.off += i*width;
            return i;
        }
    }
    /* In a two-term recurrence, the next inputs are the fresh felt
     * and the previous one. No further tags or addresses need checking. */
    if (n >= 4 && d->res && !d->op0_fp && d->op0 == -1 &&
        d->source == 4 && d->op1 == -2 && a->kind == CVM_FELT && b->kind == CVM_FELT) {
        for (i = 0; i < n; ++i, ++dst) {
            dst->kind = CVM_FELT;
            if (d->res == 1) cvm_felt_sum(&dst->as.f,&dst[-1].as.f,&dst[-2].as.f);
            else felt_mul(&dst->as.f,&dst[-1].as.f,&dst[-2].as.f);
        }
        v->r.ap = s->used = ap+n;
        v->r.pc.off += n;
        return n;
    }
    for (i = 0; i < n; ++i, ++dst) {
        if (!a->kind || !b->kind || !cvm_result(dst,a,b,d->res)) break;
        a += !d->op0_fp;
        b += d->source == 4;
    }
    if (i) {
        v->r.ap = s->used = ap+i;
        v->r.pc.off += i*width;
    }
    return i;
}

/* [dst] = [[op0]+offset]. The plan excludes arithmetic and control
 * transfers. Never treat the program suffix as image data. */
CVM_APART
CVM_LENT size_t cvm_indirect_step(Cvm *v, const CvmInsn *d, unsigned char *marks,
                                  CvmTouch *touch)
{
    Segment *s, *t;
    CvmValue *x, *y;
    size_t i, j;
    CvmAddr a;
    s = v->segments+1;
    if ((v->r.ap | v->r.fp) > ULONG_MAX/2) return 0;
    i = (d->op0_fp ? v->r.fp : v->r.ap) + (size_t)d->op0;
    if (i >= s->used || s->data[i].kind != CVM_PTR) return 0;
    j = (d->dst_fp ? v->r.fp : v->r.ap) + (size_t)d->dst;
    if (j >= s->cap) return 0;
    a = s->data[i].as.p;
    /* CFast.index_ok applies to this offset as well. Fall back on high
     * coordinates before adding, even for positive displacements. */
    if ((size_t)a.seg >= v->count || a.off > ULONG_MAX/2) return 0;
    a.off += (size_t)d->op1;
    t = v->segments+a.seg;
    if (a.off >= t->cap) return 0;
    x = s->data+j;
    if (a.seg) y = t->data+a.off;
    else if (a.off < v->program->count)
        y = v->program->image+a.off;
    else {
        if (a.off >= t->used) return 0;
        y = t->data+(a.off-v->program->count);
        if (!y->kind) return 0;
    }
    if (y->kind) {
        if (!x->kind) {
            if (v->assigned_only) return 0;
            *x = *y;
            if (j >= s->used) s->used = j+1;
        } else if (!cvm_equal(x,y)) return 0;
    } else if (v->assigned_only) return 0;
    else if (t->builtin == CVM_RANGE128) {
        if (x->kind != CVM_FELT || (x->as.f.limb[3] | x->as.f.limb[2])) return 0;
        *y = *x;
        if (a.off >= t->used) t->used = a.off+1;
    } else if (t->builtin == CVM_NONE) {
        if (!x->kind) return 0;
        *y = *x;
        if (a.off >= t->used) t->used = a.off+1;
    } else {
        CvmValue candidate;
        const CvmValue *value;
        CvmError err;
        /* The rule of cvm_signed is only on the checked path. */
        if (v->sign_at_write && t->builtin == CVM_ECDSA) return 0;
        /* The destination can supply a missing input. An independently
         * deducible output must still agree with that destination. Stage
         * both writes until all checks pass, just as in cvm_execute. */
        value = x;
        /* Do not speculate on stateful outputs that may reject. A
         * Pedersen result can contradict an assigned destination and
         * EC_OP can reject after consulting its base table. Retrying
         * either case in cvm_execute would count the probe twice.
         * Input positions have no candidate (see layouts in builtin.c). */
        if (t->builtin == CVM_PEDERSEN && x->kind) {
            if (a.off % 3 == 2) return 0;
        } else if (t->builtin == CVM_EC_OP) {
            if (a.off % 7 >= 5) return 0;
        } else if (t->builtin != CVM_RANGE96 && t->builtin != CVM_OUTPUT) {
            err = cvm_deduce(v,a,&candidate);
            if (!err) {
                if (x->kind && !cvm_equal(x,&candidate)) return 0;
                value = &candidate;
            } else if (err != CVM_MISSING) return 0;
        }
        if (!value->kind || cvm_validate_value(t->builtin,value)) return 0;
        if (!x->kind) {
            *x = *value;
            if (j >= s->used) s->used = j+1;
        }
        *y = *value;
        if (a.off >= t->used) t->used = a.off+1;
    }
    /* Only a successful instruction reaches this point. Use its checked
     * coordinates while they are still live. The image counts in full,
     * builtins contribute no holes and the stack is counted at return. */
    if (marks) {
        marks[i] = 1;
        marks[j] = 1;
        if (a.seg && !t->builtin) {
            if (a.seg == 1) marks[a.off] = 1;
            else {
                /* Both slices are nonempty. Normal VMs reserve them in
                 * one allocation, with the stack before every segment
                 * numbered two or higher. Fuzz builds split the slices. */
                unsigned char *seen;
#ifdef CVM_OWN_BLOCKS
                seen = touch->seen+cvm_cells_before(v,t)+a.off;
#else
                seen = marks+(t->data-s->data)+a.off;
#endif
                touch->count[a.seg] += !*seen;
                *seen = 1;
            }
        }
    }
    if (d->ap == 2) ++v->r.ap;
    ++v->r.pc.off;
    return 1;
}

#endif

static size_t cvm_indirect(Cvm *v, const CvmInsn *d)
{
    return cvm_indirect_step(v,d,NULL,NULL);
}

/* Control transfers share their guards between the class loop, the
 * traced runner and generated modules. No state change on refusal. */
static int cvm_frame_ready(const Segment *s, size_t fp)
{
    /* At zero the unsigned subtraction wraps to SIZE_MAX.
     * CGuards.frame_index justifies the read after this comparison. */
    return fp-1 < s->used && s->data[fp-1].kind;
}

CVM_HOT
static int cvm_call(Cvm *v, CvmWord target)
{
    CvmValue *p;
    Segment *s;
    size_t ap;
    s = v->segments+1;
    ap = v->r.ap;
    if (v->assigned_only || ap < s->used || ap > s->cap || s->cap-ap < 2)
        return 0;
    p = s->data+ap;
    p[0].kind = p[1].kind = CVM_PTR;
    p[0].as.p.seg = 1;
    p[0].as.p.off = v->r.fp;
    p[1].as.p.seg = 0;
    p[1].as.p.off = v->r.pc.off+2;
    s->used = v->r.ap = v->r.fp = ap+2;
    v->r.pc.off = target;
    return 1;
}

CVM_HOT
static int cvm_ret(Cvm *v)
{
    CvmValue *p;
    Segment *s;
    size_t fp;
    s = v->segments+1;
    fp = v->r.fp;
    if (fp < 2 || fp > s->used) return 0;
    p = s->data+(fp-2);
    if (p[1].kind != CVM_PTR || p[0].kind != CVM_PTR) return 0;
    v->r.fp = p[0].as.p.off;
    v->r.pc = p[1].as.p;
    return 1;
}

CVM_HOT
static void cvm_branch_value(Cvm *v, const CvmInsn *d, CvmWord target, const CvmValue *p)
{
    v->r.pc.off = p->kind == CVM_FELT && cvm_felt_zero(&p->as.f) ?
        v->r.pc.off+2 : target;
    v->r.ap += d->ap == 2;
}

/* The dispatch already has PC, AP and FP in registers. Keep
 * the address checks beside it instead of reloading the frame. */
#ifdef __GNUC__
__attribute__((always_inline)) __inline__
#endif
static int cvm_branch(Cvm *v, const CvmInsn *d, CvmWord target)
{
    const CvmValue *p;
    Segment *s;
    size_t ap, fp, i;
    s = v->segments+1;
    ap = v->r.ap;
    fp = v->r.fp;
    if (!cvm_frame_ready(s,fp) || ap > ULONG_MAX/2) return 0;
    i = (d->dst_fp ? fp : ap) + (size_t)d->dst;
    if (i >= s->used || !s->data[i].kind) return 0;
    p = s->data+i;
    cvm_branch_value(v,d,target,p);
    return 1;
}

CVM_HOT
static int cvm_advance(Cvm *v, CvmWord add)
{
    if (!cvm_frame_ready(v->segments+1,v->r.fp) || v->r.ap > ULONG_MAX-add)
        return 0;
    v->r.ap += add;
    v->r.pc.off += 2;
    return 1;
}

static int cvm_jump(Cvm *v, CvmWord target)
{
    if (!cvm_frame_ready(v->segments+1,v->r.fp)) return 0;
    v->r.pc.off = target;
    return 1;
}

static size_t cvm_control(Cvm *v, int kind, CvmWord target)
{
    switch (kind) {
    case CVM_CALL: return cvm_call(v,target);
    case CVM_RET: return cvm_ret(v);
    case CVM_JUMP: return cvm_jump(v,target);
    case CVM_BRANCH:
        return cvm_branch(v,&v->program->plan[v->r.pc.off].insn,target);
    case CVM_ADVANCE: return cvm_advance(v,target);
    case CVM_EQUATION: return cvm_equation(v,&v->program->plan[v->r.pc.off].insn);
    case CVM_INDIRECT: return cvm_indirect(v,&v->program->plan[v->r.pc.off].insn);
    }
    return 0;
}
#endif
