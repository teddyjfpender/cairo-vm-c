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

#if defined(CVM_USE_SIMD) && defined(__AVX512F__)
#include <immintrin.h>
/* One vector per row. Lanes 5..7 are never selected. Rho uses the
 * rotation at each source. For pi, output lane (x,y) comes from
 * ((x + 3*y) mod 5, x), so row y takes a diagonal beginning at 3*y. */
#define V(a,b,c,d,e) _mm512_set_epi64(0,0,0,e,d,c,b,a)
#define SHUF(x,a,b,c,d,e) _mm512_permutexvar_epi64(V(a,b,c,d,e),x)
/* PICK indexes the concatenation of its two inputs, low lane first.
 * AT(x,y) is the lane to take from input row x for output row y. */
#define PICK(a,b,i,j,k,l,m,n,o,p) \
    _mm512_permutex2var_epi64(a,_mm512_setr_epi64(i,j,k,l,m,n,o,p),b)
#define AT(x,y) (((x)+3*(y))%5)
#define PAIRS(a,b,x) PICK(a,b,AT(x,0),8+AT(x+1,0),AT(x,1),8+AT(x+1,1), \
                              AT(x,2),8+AT(x+1,2),AT(x,3),8+AT(x+1,3))
#define ROW(a,b,i,y) PICK(a,b,i,i+1,i+2,i+3,8+AT(4,y),0,0,0)
#define CHI(x) _mm512_ternarylogic_epi64(x,SHUF(x,1,2,3,4,0),SHUF(x,2,3,4,0,1),0xd2)

void cvm_keccak_f(Lane a[25])
{
    __m512i p, q, r, s, t, u, v, x0, x1, x2, x3, x4, parity, delta, z, w;
    int i;
    x0 = _mm512_maskz_loadu_epi64(31,a);
    x1 = _mm512_maskz_loadu_epi64(31,a+5);
    x2 = _mm512_maskz_loadu_epi64(31,a+10);
    x3 = _mm512_maskz_loadu_epi64(31,a+15);
    x4 = _mm512_maskz_loadu_epi64(31,a+20);
    for (i = 0; i < 24; ++i) {
        parity = _mm512_ternarylogic_epi64(x0,x1,x2,0x96);
        parity = _mm512_ternarylogic_epi64(parity,x3,x4,0x96);
        delta = SHUF(parity,4,0,1,2,3) ^ _mm512_rol_epi64(SHUF(parity,1,2,3,4,0),1);
        p = _mm512_rolv_epi64(x0^delta,V(0,1,62,28,27));
        q = _mm512_rolv_epi64(x1^delta,V(36,44,6,55,20));
        r = _mm512_rolv_epi64(x2^delta,V(3,10,43,25,39));
        s = _mm512_rolv_epi64(x3^delta,V(41,45,15,21,8));
        t = _mm512_rolv_epi64(x4^delta,V(18,2,61,56,14));
        /* Assemble four diagonals in pairs. u and v each carry two
         * consecutive columns for rows 0..3. w collects the last row.
         * Append each diagonal's fifth word directly from t. */
        u = PAIRS(p,q,0);
        v = PAIRS(r,s,2);
        w = PICK(p,q,AT(0,4),8+AT(1,4),0,0,0,0,0,0);
        z = PICK(r,s,AT(2,4),8+AT(3,4),0,0,0,0,0,0);
        w = PICK(w,z,0,1,8,9,0,0,0,0);
        z = PICK(u,v,0,1,8,9,2,3,10,11);
        v = PICK(u,v,4,5,12,13,6,7,14,15);
        x0 = ROW(z,t,0,0);
        x1 = ROW(z,t,4,1);
        x2 = ROW(v,t,0,2);
        x3 = ROW(v,t,4,3);
        x4 = ROW(w,t,0,4);

        x0 = CHI(x0);
        x1 = CHI(x1);
        x2 = CHI(x2);
        x3 = CHI(x3);
        x4 = CHI(x4);
        x0 ^= _mm512_maskz_loadu_epi64(1,constants+i);
    }
    _mm512_mask_storeu_epi64(a,31,x0);
    _mm512_mask_storeu_epi64(a+5,31,x1);
    _mm512_mask_storeu_epi64(a+10,31,x2);
    _mm512_mask_storeu_epi64(a+15,31,x3);
    _mm512_mask_storeu_epi64(a+20,31,x4);
}
#undef CHI
#undef ROW
#undef PAIRS
#undef AT
#undef PICK
#undef V
#undef SHUF
#else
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

#endif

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
