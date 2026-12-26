/* CairoVM.Builtin.Modulo.Validation. A header describes one gate.
 * There is no deduction of missing cells during this check. */
#include <limits.h>
#include "internal.h"
#include "modulo.h"

typedef struct {
    CvmWord p[6];
    CvmAddr values, offsets;
    CvmWord n;
} Header;

/* Two 96-bit Cairo words occupy three 64-bit integer limbs. */
int cvm_pack96(CvmWord out[6], const Felt w[4])
{
    int i;

    for (i = 0; i < 4; ++i)
        if ((w[i].limb[1] >> 32) | w[i].limb[2] | w[i].limb[3])
            return 0;
    for (i = 0; i < 2; ++i) {
        out[3*i] = w[2*i].limb[0];
        out[3*i+1] = w[2*i].limb[1] | (w[2*i+1].limb[0] << 32);
        out[3*i+2] = (w[2*i+1].limb[0] >> 32) | (w[2*i+1].limb[1] << 32);
    }
    return 1;
}

static int equal(const CvmWord a[6], const CvmWord b[6])
{
    int i;

    for (i = 0; i < 6; ++i)
        if (a[i] != b[i]) return 0;
    return 1;
}

int cvm_mod_eval(int mul, CvmWord x[6], const CvmWord p[6],
                 const CvmWord a[6], const CvmWord b[6])
{
    CvmWord f[12], carry, sum;
    int i;

    if (mul == 1) {
        cvm_nat_mul(f, a, b, 6);
    } else if (mul == 0) {
        carry = 0;
        for (i = 0; i < 6; ++i) {
            sum = a[i] + b[i];
            f[i] = sum + carry;
            carry = (sum < a[i]) | (f[i] < sum);
        }
        f[6] = carry;
    } else return 0;
    return cvm_divrem_n(NULL, x, f, mul ? 12 : 7, p, 6);
}

static int congruent(int mul, const CvmWord p[6], const CvmWord a[6],
                     const CvmWord b[6], const CvmWord c[6])
{
    CvmWord x[6], y[6];

    return cvm_mod_eval(mul, x, p, a, b) &&
           cvm_divrem_n(NULL, y, c, 6, p, 6) && equal(x, y);
}

int cvm_mod_check(int mul, const Felt p[4], const Felt a[4],
                  const Felt b[4], const Felt c[4])
{
    CvmWord m[6], x[6], y[6], z[6];

    return cvm_pack96(m, p) && cvm_pack96(x, a) && cvm_pack96(y, b) && cvm_pack96(z, c) &&
           congruent(mul, m, x, y, z);
}

static int read_words(const Cvm *vm, CvmAddr addr, CvmWord out[6])
{
    CvmValue v;
    Felt words[4];
    int i;

    if (addr.off > ULONG_MAX-3) return 0;
    for (i = 0; i < 4; ++i) {
        if (i) ++addr.off;
        v = cvm_read(vm, addr);
        if (v.kind != CVM_FELT) return 0;
        words[i] = v.as.f;
    }
    return cvm_pack96(out, words);
}

static int read_gate(const Cvm *vm, CvmAddr addr, int mul, Header *h)
{
    CvmValue v;
    CvmAddr offset, value;
    CvmWord args[3][6];
    int i;

    if (addr.off > ULONG_MAX-6 || !read_words(vm, addr, h->p)) return 0;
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
        if (!read_words(vm, value, args[i])) return 0;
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
