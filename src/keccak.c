/* CairoVM.Builtin.Keccak. This is the raw permutation. */
#include "internal.h"
#include "keccak.h"
#include "keccak_schedule.h"

typedef unsigned long Lane;

#if defined(CVM_USE_SIMD) && defined(__AVX512F__)
#include <immintrin.h>
/* One vector per row. Only lanes 0..4 are live. Rho uses the
 * rotation at each source. For pi, output lane (x,y) comes from
 * ((x + 3*y) mod 5, x), so row y takes a diagonal beginning at 3*y. */
#define V(a,b,c,d,e) _mm512_set_epi64(0,0,0,e,d,c,b,a)
#define SHUF(x,a,b,c,d,e) _mm512_permutexvar_epi64(V(a,b,c,d,e),x)
/* ROW indexes the concatenation of a pair of 2x2 tiles and the
 * final column. The first tile supplies columns 0 and 1. The second
 * tile supplies 2 and 3. */
#define ROW(a,i,y) _mm512_permutex2var_epi64(a,_mm512_setr_epi64(i,i+1,i+4,i+5,8+y,0,0,0),t)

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
        /* The two neighbors after theta are shared by all five rows.
         * Fuse both XORs into a single ternary instruction per row. */
        delta = SHUF(parity,4,0,1,2,3);
        parity = _mm512_rol_epi64(SHUF(parity,1,2,3,4,0),1);
        p = _mm512_rolv_epi64(_mm512_ternarylogic_epi64(x0,delta,parity,0x96),V(0,1,62,28,27));
        q = _mm512_rolv_epi64(_mm512_ternarylogic_epi64(x1,delta,parity,0x96),V(36,44,6,55,20));
        r = _mm512_rolv_epi64(_mm512_ternarylogic_epi64(x2,delta,parity,0x96),V(3,10,43,25,39));
        s = _mm512_rolv_epi64(_mm512_ternarylogic_epi64(x3,delta,parity,0x96),V(41,45,15,21,8));
        t = _mm512_rolv_epi64(_mm512_ternarylogic_epi64(x4,delta,parity,0x96),V(18,2,61,56,14));
        /* Each source row now maps to one column. Apply pi in five
         * shuffles. Chi can then operate on entire columns. */
        p = SHUF(p,0,3,1,4,2);
        q = SHUF(q,1,4,2,0,3);
        r = SHUF(r,2,0,3,1,4);
        s = SHUF(s,3,1,4,2,0);
        t = SHUF(t,4,2,0,3,1);
        x0 = _mm512_ternarylogic_epi64(p,q,r,0xd2);
        x1 = _mm512_ternarylogic_epi64(q,r,s,0xd2);
        r = _mm512_ternarylogic_epi64(r,s,t,0xd2);
        s = _mm512_ternarylogic_epi64(s,t,p,0xd2);
        t = _mm512_ternarylogic_epi64(t,p,q,0xd2);
        /* Return to rows for the next theta. Pair even rows in u/w
         * and odd rows in v/z. p gets rows 0 and 2, q gets 1 and 3,
         * and r gets row 4. All five take their last lane from t. */
        u = _mm512_unpacklo_epi64(x0,x1);
        v = _mm512_unpackhi_epi64(x0,x1);
        w = _mm512_unpacklo_epi64(r,s);
        z = _mm512_unpackhi_epi64(r,s);
        p = _mm512_shuffle_i64x2(u,w,0x44);
        q = _mm512_shuffle_i64x2(v,z,0x44);
        r = _mm512_shuffle_i64x2(u,w,0xee);
        x0 = ROW(p,0,0);
        x1 = ROW(q,0,1);
        x2 = ROW(p,2,2);
        x3 = ROW(q,2,3);
        x4 = ROW(r,0,4);
        x0 ^= _mm512_maskz_loadu_epi64(1,keccak_constants+i);
    }
    _mm512_mask_storeu_epi64(a,31,x0);
    _mm512_mask_storeu_epi64(a+5,31,x1);
    _mm512_mask_storeu_epi64(a+10,31,x2);
    _mm512_mask_storeu_epi64(a+15,31,x3);
    _mm512_mask_storeu_epi64(a+20,31,x4);
}
#undef ROW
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

        /* The zero rotation at the origin needs no shift. */
#define MOVE(i,j,r) b[j] = (r) ? rot(a[i]^d[(i)%5],r) : a[i]^d[(i)%5]
        KECCAK_LANES(MOVE);
#undef MOVE

        for (y = 0; y < 25; y += 5)
            for (x = 0; x < 5; ++x)
                a[y+x] = b[y+x] ^ (~b[y+(x+1)%5] & b[y+(x+2)%5]);
        a[0] ^= keccak_constants[round];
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
