#ifndef CVM_QUICK_H
#define CVM_QUICK_H
#include "specialize.h"
#ifndef CVM_BORROW
#include "hint_word.h"
#endif

static int quick_registers(const Cvm *v)
{
    return (v->r.ap | v->r.fp) <= ULONG_MAX/2;
}

/* prepare_direct checked the private copy's immediate values, register
 * selectors and signed 16-bit offsets. Check every dynamic address against
 * capacity after the low-half register guard (CFast.index_ok). */
static int stack_slot(const Cvm *v, const CvmRef *r, size_t *i)
{
    *i = (r->fp ? v->r.fp : v->r.ap) + (size_t)r->offset;
    return *i < v->segments[1].cap;
}

CVM_HOT
static const Felt *simple_input(const Cvm *v, const CvmExpr *e)
{
    size_t i;
    const CvmValue *x;
    if (e->kind == CVM_IMM) return &e->imm;
    if (!stack_slot(v,&e->a,&i)) return NULL;
    x = v->segments[1].data+i;
    return x->kind == CVM_FELT ? &x->as.f : NULL;
}

CVM_HOT
static int quick_order(const Felt *a, const Felt *b, int allow_equal)
{
    int k;
    for (k = 3; k >= 0; --k)
        if (a->limb[k] != b->limb[k]) return a->limb[k] < b->limb[k];
    return allow_equal;
}

/* CQuick.split_words applies to immediate and dereferenced divisors. */
static void split_words(Felt *div, Felt *rem, const Felt *a, unsigned tag)
{
    rem->limb[0] = a->limb[0];
    rem->limb[2] = rem->limb[3] = div->limb[3] = 0;
    if (tag == Q_DIV64) {
        rem->limb[1] = 0;
        div->limb[0] = a->limb[1];
        div->limb[1] = a->limb[2];
        div->limb[2] = a->limb[3];
    } else {
        rem->limb[1] = a->limb[1];
        div->limb[0] = a->limb[2];
        div->limb[1] = a->limb[3];
        div->limb[2] = 0;
    }
}

/* q is fresh and distinct from r. Check any assigned remainder before
 * exposing either result, including when r supplied an input. */
static int propose_pair(CvmValue *q, CvmValue *r, const Felt *div, const Felt *rem)
{
    if (r->kind) {
        if (r->kind != CVM_FELT || !cvm_felt_equal(rem,&r->as.f)) return 0;
    } else r->as.f = *rem;
    q->as.f = *div;
    return 1;
}

/* Lent by cpu.c to touch.c, as in specialize.h. */
#if defined(CVM_LEND) || defined(CVM_BORROW)
#define quick_divide cvm_quick_divide
int quick_divide(const Cvm *v, const CvmHint *h, CvmValue *q, CvmValue *r,
                 const Felt *a, const Felt *b);
#endif

#ifndef CVM_BORROW
/* A capped LinearSplit needs the generic handler. Leave both outputs
 * untouched until its quotient is known to fit. */
CVM_LENT int quick_divide(const Cvm *v, const CvmHint *h, CvmValue *q, CvmValue *r,
                        const Felt *a, const Felt *b)
{
    Felt div, rem;
    const Felt *cap;
    if (!hint_divmod(a,b,&div,&rem)) {
        if (!(b->limb[0] | b->limb[1] | b->limb[2] | b->limb[3])) return 0;
        if (!cvm_divrem(div.limb,rem.limb,a->limb,4,b->limb)) return 0;
    }
    if (h->kind == CVM_SPLIT) {
        cap = simple_input(v,h->args+2);
        if (!cap || quick_order(cap,&div,0)) return 0;
    }
    return propose_pair(q,r,&div,&rem);
}
#endif

/* If a hint needs richer addressing, alias checks or a diagnostic, fall
 * back to the generic handler with the entire original state intact. */
static int simple_hint(Cvm *v, const CvmHint *h, unsigned tag)
{
    size_t i, j;
    const Felt *a, *b;
    CvmValue *q, *r;
    Segment *s;
    if (!tag || !quick_registers(v)) return 0;
    a = simple_input(v,h->args);
    if (!a || !stack_slot(v,&h->out[0],&i)) return 0;
    s = v->segments+1;
    q = s->data+i;
    if (q->kind) return 0;
    if (tag == Q_LT128) {
        q->as.f.limb[0] = !(a->limb[2] | a->limb[3]);
        q->as.f.limb[1] = q->as.f.limb[2] = q->as.f.limb[3] = 0;
    } else if (tag == CVM_LT || tag == CVM_LE) {
        b = simple_input(v,h->args+1);
        if (!b) return 0;
        q->as.f.limb[0] = quick_order(a,b,tag == CVM_LE);
        q->as.f.limb[1] = q->as.f.limb[2] = q->as.f.limb[3] = 0;
    } else {
        if (!stack_slot(v,&h->out[1],&j) || j == i) return 0;
        r = s->data+j;
        if (tag == Q_DIV64 || tag == Q_DIV128) {
            Felt div, rem;
            split_words(&div,&rem,a,tag);
            if (!propose_pair(q,r,&div,&rem)) return 0;
        } else {
            b = simple_input(v,h->args+1);
            if (!b) return 0;
            if (tag == CVM_WIDE) {
                if (r->kind || (a->limb[2] | a->limb[3] | b->limb[2] | b->limb[3])) return 0;
                cvm_wide(&q->as.f,&r->as.f,a,b);
            } else if (!quick_divide(v,h,q,r,a,b)) return 0;
        }
        r->kind = CVM_FELT;
        if (j >= s->used) s->used = j+1;
    }
    q->kind = CVM_FELT;
    if (i >= s->used) s->used = i+1;
    return 1;
}
#endif
