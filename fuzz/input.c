#include "input.h"

unsigned byte(Input *in)
{
    if (!in->left) return 0;
    --in->left;
    return *in->data++;
}

unsigned below(Input *in, unsigned n) { return byte(in) % n; }

unsigned long bytes(Input *in, int n)
{
    unsigned long x;
    x = 0;
    while (n-- > 0) x = (x << 8) | byte(in);
    return x;
}

/* Pseudo-random filler where the exact values matter less than their number. */
unsigned long mix(unsigned long *seed)
{
    unsigned long z;
    z = *seed += 0x9e3779b97f4a7c15UL;
    z = (z ^ (z >> 30))*0xbf58476d1ce4e5b9UL;
    z = (z ^ (z >> 27))*0x94d049bb133111ebUL;
    return z ^ (z >> 31);
}

Felt small(unsigned long n)
{
    Felt x;
    x.limb[0] = n;
    x.limb[1] = x.limb[2] = x.limb[3] = 0;
    return x;
}

/* Field elements, mostly close to a value where some carry, borrow, width
 * or comparison changes: 0, p, p/2 and the powers of two. */
Felt value(Input *in)
{
    static const Felt half = {{0,0,0,0x0400000000000008UL}};
    Felt x, d;
    unsigned kind, bit;
    int i;
    kind = byte(in);
    if (kind < 64) return small(kind);
    if (kind < 80) return small(bytes(in,2));
    if (kind < 96) {
        x = small(bytes(in,2));
        felt_neg(&x,&x);
        return x;
    }
    if (kind < 176) {
        bit = kind < 160 ? 32*(1 + (kind-96)%8) : byte(in);
        x = small(0);
        if (bit > 251) x = half;
        else x.limb[bit/64] = 1UL << (bit%64);
        d = small(byte(in));
        if (d.limb[0] < 128) felt_add(&x,&x,&d);
        else {
            d.limb[0] -= 127;
            felt_sub(&x,&x,&d);
        }
        return x;
    }
    x = small(0);
    for (i = 0; i <= (int)(kind & 3); ++i) x.limb[i] = bytes(in,8);
    if (kind & 4) for (i = 0; i < 4; ++i) if (x.limb[i] >> 63) x.limb[i] = ~0UL;
    x.limb[3] &= 0x07ffffffffffffffUL;
    return x;
}

/* Keep the low bits, for operands with a width limit. */
Felt narrow(Felt x, unsigned bits)
{
    int i;
    for (i = 0; i < 4; ++i) {
        if (bits <= 64*(unsigned)i) x.limb[i] = 0;
        else if (bits < 64*(unsigned)i+64) x.limb[i] &= (1UL << (bits%64))-1;
    }
    return x;
}
