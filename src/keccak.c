/* CairoVM.Builtin.Keccak. This is the raw permutation. */
#include "internal.h"
#include "keccak.h"

typedef unsigned long Lane;

static const Lane constants[24] = {
    0x0000000000000001UL, 0x0000000000008082UL, 0x800000000000808aUL,
    0x8000000080008000UL, 0x000000000000808bUL, 0x0000000080000001UL,
    0x8000000080008081UL, 0x8000000000008009UL, 0x000000000000008aUL,
    0x0000000000000088UL, 0x0000000080008009UL, 0x000000008000000aUL,
    0x000000008000808bUL, 0x800000000000008bUL, 0x8000000000008089UL,
    0x8000000000008003UL, 0x8000000000008002UL, 0x8000000000000080UL,
    0x000000000000800aUL, 0x800000008000000aUL, 0x8000000080008081UL,
    0x8000000000008080UL, 0x0000000080000001UL, 0x8000000080008008UL
};

/* Every call uses a constant count in 1..63. */
static Lane rot(Lane x, int count)
{
    return (x << count) | (x >> (64-count));
}

void cvm_keccak_f(Lane a[25])
{
    Lane c[5], d[5], b[25];
    int x, y, round;

    for (round = 0; round < 24; ++round) {
        for (x = 0; x < 5; ++x)
            c[x] = a[x] ^ a[x+5] ^ a[x+10] ^ a[x+15] ^ a[x+20];
        for (x = 0; x < 5; ++x)
            d[x] = c[(x+4)%5] ^ rot(c[(x+1)%5], 1);

        /* theta, rho and pi together. Source (x,y) goes to
           (y, (2*x+3*y) mod 5) with the fixed lane rotation. */
        b[0] = a[0] ^ d[0];
        b[10] = rot(a[1] ^ d[1], 1);
        b[20] = rot(a[2] ^ d[2], 62);
        b[5] = rot(a[3] ^ d[3], 28);
        b[15] = rot(a[4] ^ d[4], 27);
        b[16] = rot(a[5] ^ d[0], 36);
        b[1] = rot(a[6] ^ d[1], 44);
        b[11] = rot(a[7] ^ d[2], 6);
        b[21] = rot(a[8] ^ d[3], 55);
        b[6] = rot(a[9] ^ d[4], 20);
        b[7] = rot(a[10] ^ d[0], 3);
        b[17] = rot(a[11] ^ d[1], 10);
        b[2] = rot(a[12] ^ d[2], 43);
        b[12] = rot(a[13] ^ d[3], 25);
        b[22] = rot(a[14] ^ d[4], 39);
        b[23] = rot(a[15] ^ d[0], 41);
        b[8] = rot(a[16] ^ d[1], 45);
        b[18] = rot(a[17] ^ d[2], 15);
        b[3] = rot(a[18] ^ d[3], 21);
        b[13] = rot(a[19] ^ d[4], 8);
        b[14] = rot(a[20] ^ d[0], 18);
        b[24] = rot(a[21] ^ d[1], 2);
        b[9] = rot(a[22] ^ d[2], 61);
        b[19] = rot(a[23] ^ d[3], 56);
        b[4] = rot(a[24] ^ d[4], 14);

        for (y = 0; y < 25; y += 5)
            for (x = 0; x < 5; ++x)
                a[y+x] = b[y+x] ^ (~b[y+(x+1)%5] & b[y+(x+2)%5]);
        a[0] ^= constants[round];
    }
}

int cvm_keccak(Felt out[8], const Felt in[8])
{
    Lane a[25];
    int i, j, shift;

    /* Word i starts at lane 3*i, bit 8*i. Its last 8 bits never
       cross the last lane. Avoid shifting by 64 for word zero. */
    a[0] = 0;
    for (i = 0; i < 8; ++i) {
        if (in[i].limb[3] >> 8)
            return 0;
        shift = 8*i;
        for (j = 0; j < 3; ++j) {
            a[3*i+j] |= in[i].limb[j] << shift;
            a[3*i+j+1] = shift ? in[i].limb[j] >> (64-shift) : 0;
        }
        a[3*i+3] |= in[i].limb[3] << shift;
    }
    cvm_keccak_f(a);
    for (i = 0; i < 8; ++i) {
        shift = 8*i;
        for (j = 0; j < 3; ++j) {
            out[i].limb[j] = a[3*i+j] >> shift;
            if (shift)
                out[i].limb[j] |= a[3*i+j+1] << (64-shift);
        }
        out[i].limb[3] = (a[3*i+3] >> shift) & 255;
    }
    return 1;
}
