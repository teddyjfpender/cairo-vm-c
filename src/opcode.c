/* The BLAKE2s instruction. blake.c holds the hash itself. */
#include "internal.h"
#include "blake.h"

static CvmError word(CvmValue x, unsigned *out)
{
    if (!x.kind) return CVM_MISSING;
    if (x.kind != CVM_FELT || !FITS_WORD(x.as.f) ||
        x.as.f.limb[0] > UINT_MAX) return CVM_OPERAND;
    *out = (unsigned)x.as.f.limb[0];
    return CVM_OK;
}

static CvmError load(const Cvm *vm, CvmValue p, unsigned *out, unsigned n)
{
    unsigned i;
    if (p.kind != CVM_PTR) return CVM_OPERAND;
    /* readWords observes the first bad lane before later addresses. */
    for (i = 0; i < n; ++i) {
        TRY(word(cvm_read(vm, p.as.p), out+i));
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
        bad |= (CvmWord)(cell[i].kind ^ CVM_FELT) | cell[i].as.f.limb[1] |
            cell[i].as.f.limb[2] | cell[i].as.f.limb[3] | (cell[i].as.f.limb[0] >> 32);
        out[i] = (unsigned)cell[i].as.f.limb[0];
    }
    return !bad;
}

/* Eight cells past everything written so far in an ordinary segment can
 * take any 32-bit value. This includes the common hash chain. */
static int vacant(const Cvm *v, CvmAddr a)
{
    const Segment *s;

    if (a.seg < 1 || (size_t)a.seg >= v->count || v->assigned_only) return 0;
    s = v->segments + a.seg;
    return !s->builtin && a.off >= s->used && a.off < s->cap && s->cap - a.off >= 8;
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

/* Commit the words that cvm_blake has checked. */
void cvm_blake_store(Cvm *v, CvmAddr a, const unsigned h[8])
{
    CvmValue *cell;
    Segment *s;
    CvmValue x;
    const Felt zero = {{0,0,0,0}};
    int i;

    if (vacant(v,a)) {
        s = v->segments + a.seg;
        cell = s->data + a.off;
        for (i = 0; i < 8; ++i) {
            cell[i].kind = CVM_FELT;
            cell[i].as.f.limb[0] = h[i];
            cell[i].as.f.limb[1] = cell[i].as.f.limb[2] = cell[i].as.f.limb[3] = 0;
        }
        s->used = a.off + 8;
        return;
    }
    x.kind = CVM_FELT;
    x.as.f = zero;
    for (i = 0; i < 8; ++i, ++a.off) {
        x.as.f.limb[0] = h[i];
        cvm_put(v,a,x);
    }
}

/* The Cairo extension performs one BLAKE2s compression with a 32-bit
 * byte count and a caller-provided chaining state. */
CvmError cvm_blake(const Cvm *vm, const CvmValue *x, int last,
                   CvmAddr *dst, unsigned h[8])
{
    unsigned m[16], counter;
    CvmAddr a;
    CvmValue p;

    TRY(word(x[2],&counter));
    if (!gather(vm,x,h,8)) TRY(load(vm,x[0],h,8));
    if (!gather(vm,x+1,m,16)) TRY(load(vm,x[1],m,16));
    a.seg = 1;
    a.off = vm->r.ap;
    p = cvm_read(vm,a);
    if (!p.kind) return CVM_MISSING;
    if (p.kind != CVM_PTR) return CVM_OPERAND;
    if (p.as.p.off > ULONG_MAX - 7) return CVM_ADDRESS;
    cvm_blake_compress(h,h,m,counter,last);
    if (!vacant(vm,p.as.p)) TRY(proposed(vm,p.as.p,h));
    *dst = p.as.p;
    return CVM_OK;
}
