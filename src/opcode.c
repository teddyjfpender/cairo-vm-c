/* The BLAKE2s instruction. blake.c holds the hash itself. */
#include "internal.h"
#include "blake.h"

static CvmError word(const CvmValue *x, unsigned *out)
{
    if (!x->kind) return CVM_MISSING;
    if (x->kind != CVM_FELT || !FITS_WORD(x->as.f) ||
        x->as.f.limb[0] > UINT_MAX) return CVM_OPERAND;
    *out = (unsigned)x->as.f.limb[0];
    return CVM_OK;
}

static CvmError load(const Cvm *vm, CvmValue p, unsigned *out, unsigned n)
{
    unsigned i;
    CvmValue x;
    if (p.kind != CVM_PTR) return CVM_OPERAND;
    /* readWords observes the first bad lane before later addresses. */
    for (i = 0; i < n; ++i) {
        x = cvm_read(vm,p.as.p);
        TRY(word(&x,out+i));
        if (i+1 < n) {
            if (p.as.p.off == ULONG_MAX) return CVM_ADDRESS;
            ++p.as.p.off;
        }
    }
    return CVM_OK;
}

/* Read n words from consecutive cells at once. Return 0 if anything is
 * unusual and leave the precise error to load. */
static int gather(const Cvm *v, const CvmValue *p, unsigned *out, size_t n)
{
    const CvmValue *cell;
    const Segment *s;
    CvmWord bad;
    size_t i;

    if (p->kind != CVM_PTR || !p->as.p.seg || (size_t)p->as.p.seg >= v->count) return 0;
    s = v->segments + p->as.p.seg;
    if (p->as.p.off > s->used || s->used - p->as.p.off < n) return 0;
    cell = s->data + p->as.p.off;
    bad = 0;
    for (i = 0; i < n; ++i) {
        if (cell[i].kind != CVM_FELT) return 0;
        bad |= cell[i].as.f.limb[1] |
            cell[i].as.f.limb[2] | cell[i].as.f.limb[3] | (cell[i].as.f.limb[0] >> 32);
        out[i] = (unsigned)cell[i].as.f.limb[0];
    }
    return !bad;
}

/* The words of a digest are all canonical felts. On an ordinary
 * in-bounds segment, cvm_check then reduces to a presence check for
 * assigned replay and an equality check for each occupied slot.
 * Preserve their order, including a conflict before a missing cell. */
static CvmError check_words(const Segment *s, CvmWord off, const unsigned h[8],
                            int assigned)
{
    const CvmValue *x;
    unsigned i;

    for (i = 0; i < 8; ++i, ++off) {
        if (off >= s->used) return assigned ? CVM_MISSING : CVM_OK;
        x = s->data+off;
        if (!x->kind) {
            if (assigned) return CVM_MISSING;
        } else if (x->kind != CVM_FELT || !FITS_WORD(x->as.f) ||
                   x->as.f.limb[0] != h[i]) return CVM_CONFLICT;
    }
    return CVM_OK;
}

static CvmError proposed(const Cvm *vm, CvmAddr a, const unsigned h[8])
{
    CvmValue x;
    const Felt zero = {{0,0,0,0}};
    int i;

    x.kind = CVM_FELT;
    x.as.f = zero;
    for (i = 0; i < 8; ++i, ++a.off) {
        x.as.f.limb[0] = h[i];
        TRY(cvm_check(vm,a,&x));
    }
    return CVM_OK;
}

/* Read the three stack operands by reference. Decoding ensures that a
 * BLAKE instruction uses only AP/FP addresses, advances PC by one, and
 * either preserves AP or increments it. cvm_operands_at has already
 * resolved every offset (including overflow) before any operand read.
 * A missing operand preempts even an invalid counter or pointer. */
CvmError cvm_blake_step(Cvm *v, const CvmInsn *d, const CvmAddr a[3])
{
    const Segment *stack;
    const CvmValue *x, *y, *z, *p;
    Segment *s;
    CvmValue *cell, value;
    CvmAddr dst;
    const Felt zero = {{0,0,0,0}};
    unsigned h[8], m[16], counter;
    int i;

    stack = v->segments+1;
    if (a[0].off >= stack->used || a[1].off >= stack->used ||
        a[2].off >= stack->used) return CVM_MISSING;
    x = stack->data+a[0].off;
    y = stack->data+a[1].off;
    z = stack->data+a[2].off;
    if (!x->kind || !y->kind) return CVM_MISSING;
    TRY(word(z,&counter));
    if (!gather(v,x,h,8)) TRY(load(v,*x,h,8));
    if (!gather(v,y,m,16)) TRY(load(v,*y,m,16));
    if (v->r.ap >= stack->used) return CVM_MISSING;
    p = stack->data+v->r.ap;
    if (!p->kind) return CVM_MISSING;
    if (p->kind != CVM_PTR) return CVM_OPERAND;
    dst = p->as.p;
    if (dst.off > ULONG_MAX - 7) return CVM_ADDRESS;

    cvm_blake_compress(h,h,m,counter,d->ext == 2);
    s = dst.seg > 0 && (size_t)dst.seg < v->count ? v->segments + dst.seg : NULL;
    if (s && !s->builtin && dst.off < s->cap && s->cap-dst.off >= 8) {
        if (dst.off < s->used || v->assigned_only)
            TRY(check_words(s,dst.off,h,v->assigned_only));
    } else {
        s = NULL;
        TRY(proposed(v,dst,h));
    }
    /* Check all writes before finish, and finish before committing any
     * write. The AP read above also proves that AP + 1 fits. */
    if (v->r.pc.off == ULONG_MAX) return CVM_ADDRESS;
    if (s) {
        cell = s->data + dst.off;
        for (i = 0; i < 8; ++i) {
            cell[i].kind = CVM_FELT;
            cell[i].as.f.limb[0] = h[i];
            cell[i].as.f.limb[1] = cell[i].as.f.limb[2] = cell[i].as.f.limb[3] = 0;
        }
        if (s->used < dst.off + 8) s->used = dst.off + 8;
    } else {
        value.kind = CVM_FELT;
        value.as.f = zero;
        for (i = 0; i < 8; ++i, ++dst.off) {
            value.as.f.limb[0] = h[i];
            cvm_put(v,dst,value);
        }
    }
    ++v->blakes;
    ++v->r.pc.off;
    v->r.ap += d->ap == 2;
    return CVM_OK;
}
