/* CairoVM.Builtin.Modulo.Validation. A header describes one gate.
 * There is no deduction of missing cells during this check. */
#include <limits.h>
#include <string.h>
#include "borrow.h"
#include "internal.h"
#include "modulo.h"

typedef struct {
    CvmWord p[6];
    CvmAddr values, offsets;
    CvmWord n;
} Header;

/* Two 96-bit Cairo words occupy three 64-bit integer limbs. */
static void pack_pair(CvmWord out[3], const Felt *a, const Felt *b)
{
    out[0] = a->limb[0];
    out[1] = a->limb[1] | (b->limb[0] << 32);
    out[2] = (b->limb[0] >> 32) | (b->limb[1] << 32);
}

static CvmWord excess(const Felt *a)
{
    return (a->limb[1] >> 32) | a->limb[2] | a->limb[3];
}

static int pack_four(CvmWord out[6], const Felt *a, const Felt *b,
                     const Felt *c, const Felt *d)
{
    if (excess(a) | excess(b) | excess(c) | excess(d)) return 0;
    pack_pair(out,a,b);
    pack_pair(out+3,c,d);
    return 1;
}

int cvm_pack96(CvmWord out[6], const Felt w[4])
{
    return pack_four(out,w,w+1,w+2,w+3);
}

static int equal(const CvmWord a[6], const CvmWord b[6])
{
    int i;

    for (i = 0; i < 6; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int less(const CvmWord a[6], const CvmWord b[6])
{
    int i;
    for (i = 5; i >= 0; --i)
        if (a[i] != b[i]) return a[i] < b[i];
    return 0;
}

int cvm_mod_eval(int mul, CvmWord x[6], const CvmWord p[6],
                 const CvmWord a[6], const CvmWord b[6])
{
    CvmWord f[12], diff[6], carry, borrow;
    int i;

    if (mul == 1) {
        cvm_nat_mul(f, a, b, 6);
        return cvm_divrem_n(NULL, x, f, 12, p, 6);
    }
    if (mul != 0) return 0;
    carry = 0;
    for (i = 0; i < 6; ++i)
        f[i] = cvm_add_word(a[i], b[i], carry, &carry);
    f[6] = carry;
    /* Keep the 385th bit until after the trial subtraction.
     * If f < p, f itself is canonical. If p <= f < 2p, the low
     * six words of f-p suffice. Otherwise use full reduction,
     * which also rejects zero moduli and accepts unreduced inputs. */
    if ((f[5] >> 1) > p[5]) return cvm_divrem_n(NULL, x, f, 7, p, 6);
    borrow = 0;
    for (i = 0; i < 6; ++i)
        diff[i] = cvm_sub_word(f[i], p[i], borrow, &borrow);
    if (carry < borrow) {
        memcpy(x,f,sizeof diff);
        return 1;
    }
    if (carry == borrow && less(diff,p)) {
        memcpy(x,diff,sizeof diff);
        return 1;
    }
    return cvm_divrem_n(NULL, x, f, 7, p, 6);
}

static int congruent(int mul, const CvmWord p[6], const CvmWord a[6],
                     const CvmWord b[6], const CvmWord c[6])
{
    CvmWord x[6], y[6];

    /* The computed residue is already canonical. An exact match needs
     * no further division. Supplied noncanonical representatives remain
     * acceptable only when reducing them gives that same residue. */
    if (!cvm_mod_eval(mul, x, p, a, b)) return 0;
    if (equal(x, c)) return 1;
    return cvm_divrem_n(NULL, y, c, 6, p, 6) && equal(x, y);
}

/* One gate given as felts. A run has its gates in memory, see cvm_mod_segment. */
CVM_COLD
int cvm_mod_check(int mul, const Felt p[4], const Felt a[4],
                  const Felt b[4], const Felt c[4])
{
    CvmWord m[6], x[6], y[6], z[6];

    return cvm_pack96(m, p) && cvm_pack96(x, a) && cvm_pack96(y, b) && cvm_pack96(z, c) &&
           congruent(mul, m, x, y, z);
}

/* Validation requires four felts. Witness generation may encounter
 * holes, but still checks every supplied word. The contiguous path
 * excludes the split program image and temporary segments. */
int cvm_read96(const Cvm *vm, CvmAddr addr, CvmWord out[6], int *known)
{
    const Segment *s;
    const CvmValue *p;
    CvmValue v;
    Felt words[4];
    int i;

    if (addr.off > ULONG_MAX-3) return 0;
    if (known) *known = 1;
    if (addr.seg > 0 && (size_t)addr.seg < vm->count) {
        s = vm->segments + addr.seg;
        if (addr.off < s->used && s->used-addr.off >= 4) {
            p = s->data + addr.off;
            if (p[0].kind == CVM_FELT && p[1].kind == CVM_FELT &&
                p[2].kind == CVM_FELT && p[3].kind == CVM_FELT)
                return pack_four(out,&p[0].as.f,&p[1].as.f,&p[2].as.f,&p[3].as.f);
            if (!known) return 0;
        }
    }
    for (i = 0; i < 4; ++i) {
        if (i) ++addr.off;
        v = cvm_read(vm, addr);
        if (v.kind == CVM_FELT) words[i] = v.as.f;
        else if (!v.kind && known) {
            *known = 0;
            words[i].limb[0] = words[i].limb[1] = 0;
            words[i].limb[2] = words[i].limb[3] = 0;
        } else return 0;
    }
    return cvm_pack96(out, words);
}

static int read_gate(const Cvm *vm, CvmAddr addr, int mul, Header *h)
{
    CvmValue v;
    CvmAddr offset, value;
    CvmWord args[3][6];
    int i;

    if (addr.off > ULONG_MAX-6 || !cvm_read96(vm, addr, h->p, NULL)) return 0;
    addr.off += 4;
    v = cvm_read(vm, addr);
    if (v.kind != CVM_PTR) return 0;
    h->values = v.as.p;
    ++addr.off;
    v = cvm_read(vm, addr);
    if (v.kind != CVM_PTR || v.as.p.off > ULONG_MAX-2) return 0;
    h->offsets = v.as.p;
    ++addr.off;
    v = cvm_read(vm, addr);
    if (v.kind != CVM_FELT || !FITS_WORD(v.as.f) || !v.as.f.limb[0]) return 0;
    h->n = v.as.f.limb[0];

    for (i = 0; i < 3; ++i) {
        offset = h->offsets;
        offset.off += i;
        v = cvm_read(vm, offset);
        value = h->values;
        if (v.kind != CVM_FELT || !FITS_WORD(v.as.f) ||
            v.as.f.limb[0] > ULONG_MAX - value.off) return 0;
        value.off += v.as.f.limb[0];
        if (!cvm_read96(vm, value, args[i], NULL)) return 0;
    }
    return congruent(mul, h->p, args[0], args[1], args[2]);
}

int cvm_mod_instance(const Cvm *vm, CvmAddr header, int mul)
{
    Header h;

    return read_gate(vm, header, mul, &h);
}

static int continues(const Header *a, const Header *b)
{
    if (a->n == 1) return 1;
    return b->n == a->n-1 && equal(a->p, b->p) && SAME(a->values, b->values) &&
           a->offsets.seg == b->offsets.seg && a->offsets.off <= ULONG_MAX-3 &&
           b->offsets.off == a->offsets.off+3;
}

int cvm_mod_segment(const Cvm *vm, long segment, int mul)
{
    CvmAddr addr;
    Header h, previous;
    size_t used;

    if ((unsigned long)segment >= vm->count || (mul != 0 && mul != 1)) return 0;
    used = cvm_size(vm, segment);
    if (!used) return 1;
    if (used % 7) return 0;
    addr.seg = segment;
    addr.off = 0;
    if (!read_gate(vm, addr, mul, &previous)) return 0;
    for (addr.off = 7; addr.off < used; addr.off += 7) {
        if (!read_gate(vm, addr, mul, &h) || !continues(&previous, &h))
            return 0;
        previous = h;
    }
    return previous.n == 1;
}
