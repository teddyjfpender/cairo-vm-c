/* The compression functions of SHA-256 and SHA-512, FIPS 180-4 section 6. */
#include <string.h>
#include "worker.h"

/* Fractions of the cube roots of the first 80 primes. SHA-256 takes the
 * upper halves of the first 64. */
static const CvmWord k[80] = {
    0x428a2f98d728ae22UL, 0x7137449123ef65cdUL, 0xb5c0fbcfec4d3b2fUL,
    0xe9b5dba58189dbbcUL, 0x3956c25bf348b538UL, 0x59f111f1b605d019UL,
    0x923f82a4af194f9bUL, 0xab1c5ed5da6d8118UL, 0xd807aa98a3030242UL,
    0x12835b0145706fbeUL, 0x243185be4ee4b28cUL, 0x550c7dc3d5ffb4e2UL,
    0x72be5d74f27b896fUL, 0x80deb1fe3b1696b1UL, 0x9bdc06a725c71235UL,
    0xc19bf174cf692694UL, 0xe49b69c19ef14ad2UL, 0xefbe4786384f25e3UL,
    0x0fc19dc68b8cd5b5UL, 0x240ca1cc77ac9c65UL, 0x2de92c6f592b0275UL,
    0x4a7484aa6ea6e483UL, 0x5cb0a9dcbd41fbd4UL, 0x76f988da831153b5UL,
    0x983e5152ee66dfabUL, 0xa831c66d2db43210UL, 0xb00327c898fb213fUL,
    0xbf597fc7beef0ee4UL, 0xc6e00bf33da88fc2UL, 0xd5a79147930aa725UL,
    0x06ca6351e003826fUL, 0x142929670a0e6e70UL, 0x27b70a8546d22ffcUL,
    0x2e1b21385c26c926UL, 0x4d2c6dfc5ac42aedUL, 0x53380d139d95b3dfUL,
    0x650a73548baf63deUL, 0x766a0abb3c77b2a8UL, 0x81c2c92e47edaee6UL,
    0x92722c851482353bUL, 0xa2bfe8a14cf10364UL, 0xa81a664bbc423001UL,
    0xc24b8b70d0f89791UL, 0xc76c51a30654be30UL, 0xd192e819d6ef5218UL,
    0xd69906245565a910UL, 0xf40e35855771202aUL, 0x106aa07032bbd1b8UL,
    0x19a4c116b8d2d0c8UL, 0x1e376c085141ab53UL, 0x2748774cdf8eeb99UL,
    0x34b0bcb5e19b48a8UL, 0x391c0cb3c5c95a63UL, 0x4ed8aa4ae3418acbUL,
    0x5b9cca4f7763e373UL, 0x682e6ff3d6b2b8a3UL, 0x748f82ee5defb2fcUL,
    0x78a5636f43172f60UL, 0x84c87814a1f0ab72UL, 0x8cc702081a6439ecUL,
    0x90befffa23631e28UL, 0xa4506cebde82bde9UL, 0xbef9a3f7b2c67915UL,
    0xc67178f2e372532bUL, 0xca273eceea26619cUL, 0xd186b8c721c0c207UL,
    0xeada7dd6cde0eb1eUL, 0xf57d4f7fee6ed178UL, 0x06f067aa72176fbaUL,
    0x0a637dc5a2c898a6UL, 0x113f9804bef90daeUL, 0x1b710b35131c471bUL,
    0x28db77f523047d84UL, 0x32caab7b40c72493UL, 0x3c9ebe0a15c9bebcUL,
    0x431d67c49c100d4cUL, 0x4cc5d4becb3e42b6UL, 0x597f299cfc657e2aUL,
    0x5fcb6fab3ad6faecUL, 0x6c44198c4a475817UL
};


#if UINT_MAX != 0xffffffffU
#error "SHA-256 requires 32-bit unsigned int"
#endif

#if defined(CVM_USE_SIMD) && defined(__SHA__) && defined(__SSSE3__) && defined(__SSE4_1__)
#include <immintrin.h>

/* Four schedule words per register. Keep the SHA-NI ABEF/CDGH layout
 * across all 64 rounds. The syscall has already range-checked its words. */
static const unsigned k32[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

/* Narrow four validated 64-bit values in their original order. */
static __m128i pack(const CvmWord *x)
{
    __m128i lo, hi;
    memcpy(&lo,x,sizeof lo);
    memcpy(&hi,x+2,sizeof hi);
    return _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(lo),_mm_castsi128_ps(hi),0x88));
}

void cvm_sha256_block(CvmWord state[8], const CvmWord block[16])
{
    __m128i abcd, efgh, abef, cdgh, left, right, m0, m1, m2, m3, msg;
    int i;
    abcd = _mm_shuffle_epi32(pack(state),0xb1);
    efgh = _mm_shuffle_epi32(pack(state+4),0x1b);
    abef = _mm_alignr_epi8(abcd,efgh,8);
    cdgh = _mm_blend_epi16(efgh,abcd,0xf0);
    left = abef;
    right = cdgh;
    m0 = pack(block);
    m1 = pack(block+4);
    m2 = pack(block+8);
    m3 = pack(block+12);

#define FOUR(m,j) do { \
    memcpy(&msg,k32+(j),sizeof msg); \
    msg = _mm_add_epi32(msg,m); \
    cdgh = _mm_sha256rnds2_epu32(cdgh,abef,msg); \
    abef = _mm_sha256rnds2_epu32(abef,cdgh,_mm_shuffle_epi32(msg,0x0e)); \
} while (0)
#define NEXT(a,b,c,d,j) do { \
    a = _mm_sha256msg1_epu32(a,b); \
    a = _mm_add_epi32(a,_mm_alignr_epi8(d,c,4)); \
    a = _mm_sha256msg2_epu32(a,d); \
    FOUR(a,j); \
} while (0)
    FOUR(m0,0);
    FOUR(m1,4);
    FOUR(m2,8);
    FOUR(m3,12);
    for (i = 16; i < 64; i += 16) {
        NEXT(m0,m1,m2,m3,i);
        NEXT(m1,m2,m3,m0,i+4);
        NEXT(m2,m3,m0,m1,i+8);
        NEXT(m3,m0,m1,m2,i+12);
    }
#undef NEXT
#undef FOUR
    left = _mm_shuffle_epi32(_mm_add_epi32(left,abef),0x1b);
    right = _mm_shuffle_epi32(_mm_add_epi32(right,cdgh),0xb1);
    abcd = _mm_blend_epi16(left,right,0xf0);
    efgh = _mm_alignr_epi8(right,left,8);
    _mm_storeu_si128((__m128i_u *)state,_mm_cvtepu32_epi64(abcd));
    _mm_storeu_si128((__m128i_u *)(state+2),_mm_cvtepu32_epi64(_mm_srli_si128(abcd,8)));
    _mm_storeu_si128((__m128i_u *)(state+4),_mm_cvtepu32_epi64(efgh));
    _mm_storeu_si128((__m128i_u *)(state+6),_mm_cvtepu32_epi64(_mm_srli_si128(efgh,8)));
}
#define SHA_NI
#endif

#if defined(SHA_NI) && defined(__AVX512VL__) && defined(__AVX512F__)
/* Only the SHA-512 rounds below need a schedule in this build. At
 * i+2*j = t the oldest pair in x is W[t..t+1]. Emit it with its round
 * constants before replacing it with W[t+16..t+17]. The alignments
 * select the pairs starting at t+1 and t+9. W[t+14..t+15] is already
 * available, so both lanes of the recurrence are independent. */
static void schedule(CvmWord w[80], const CvmWord *input)
{
    __m128i a, b, c, d, e, x[8], y;
    int i, j;

    memcpy(x,input,sizeof x);
    for (i = 0; i < 64; i += 16) {
        for (j = 0; j < 8; ++j) {
            a = x[j];
            memcpy(&y,k+i+2*j,sizeof y);
            y = _mm_add_epi64(a,y);
            memcpy(w+i+2*j,&y,sizeof y);
            b = _mm_alignr_epi8(x[(j+1)&7],a,8);
            c = _mm_alignr_epi8(x[(j+5)&7],x[(j+4)&7],8);
            d = x[(j+7)&7];
            e = _mm_add_epi64(a,c);
            b = _mm_xor_si128(_mm_srli_epi64(b,7),
                              _mm_xor_si128(_mm_ror_epi64(b,1),_mm_ror_epi64(b,8)));
            d = _mm_xor_si128(_mm_srli_epi64(d,6),
                              _mm_xor_si128(_mm_ror_epi64(d,19),_mm_ror_epi64(d,61)));
            e = _mm_add_epi64(e,_mm_add_epi64(b,d));
            x[j] = e;
        }
    }
    for (j = 0; j < 8; ++j) {
        memcpy(&y,k+64+2*j,sizeof y);
        y = _mm_add_epi64(x[j],y);
        memcpy(w+64+2*j,&y,sizeof y);
    }
}
#define EXPAND(n,l,m,o,p,q,z) schedule(w,block)
#define TERM(j) w[i+j]
#else
#define EXPAND(n,l,m,o,p,q,z) \
    for (i = 0; i < 16; ++i) w[i] = (Word)block[i]; \
    for (; i < n; ++i) \
        w[i] = w[i-16] + SMALL(w[i-15],l,m,o) + w[i-7] + SMALL(w[i-2],p,q,z)
#define TERM(j) (w[i+j] + (Word)(k[i+j] >> (64-width)))
#endif

/* Specialize FIPS 180-4 at the C word width. Unsigned wrap supplies
 * the reduction modulo 2^width. After eight rounds the variable names
 * again agree with the state, without moving seven words per round. */
#define ROT(x,n) (((x) >> (n)) | ((x) << (width-(n))))
#define BIG(x,a,b,c) (ROT(x,a) ^ ROT(x,b) ^ ROT(x,c))
#define SMALL(x,a,b,c) (ROT(x,a) ^ ROT(x,b) ^ ((x) >> (c)))
#define STEP(a,b,c,d,e,f,g,h,j) do { \
    t = h + BIG(e,E0,E1,E2) + (g ^ (e & (f ^ g))) + TERM(j); \
    d += t; \
    h = t + BIG(a,A0,A1,A2) + ((a & b) ^ ((a ^ b) & c)); \
} while (0)
#define SHA_BODY(type,bits,n,r,s,u,v,x,y,l,m,o,p,q,z) \
    typedef type Word; \
    enum { width = bits, A0 = r, A1 = s, A2 = u, E0 = v, E1 = x, E2 = y }; \
    Word a,b,c,d,e,f,g,h,t,w[n]; \
    int i; \
    EXPAND(n,l,m,o,p,q,z); \
    a = (Word)state[0]; b = (Word)state[1]; c = (Word)state[2]; d = (Word)state[3]; \
    e = (Word)state[4]; f = (Word)state[5]; g = (Word)state[6]; h = (Word)state[7]; \
    for (i = 0; i < n; i += 8) { \
        STEP(a,b,c,d,e,f,g,h,0); STEP(h,a,b,c,d,e,f,g,1); \
        STEP(g,h,a,b,c,d,e,f,2); STEP(f,g,h,a,b,c,d,e,3); \
        STEP(e,f,g,h,a,b,c,d,4); STEP(d,e,f,g,h,a,b,c,5); \
        STEP(c,d,e,f,g,h,a,b,6); STEP(b,c,d,e,f,g,h,a,7); \
    } \
    state[0] = (Word)state[0]+a; state[1] = (Word)state[1]+b; \
    state[2] = (Word)state[2]+c; state[3] = (Word)state[3]+d; \
    state[4] = (Word)state[4]+e; state[5] = (Word)state[5]+f; \
    state[6] = (Word)state[6]+g; state[7] = (Word)state[7]+h

#ifndef SHA_NI
void cvm_sha256_block(CvmWord state[8], const CvmWord block[16])
{
    SHA_BODY(unsigned,32,64, 2,13,22, 6,11,25, 7,18,3, 17,19,10);
}
#endif

void cvm_sha512_block(CvmWord state[8], const CvmWord block[16])
{
    SHA_BODY(CvmWord,64,80, 28,34,39, 14,18,41, 1,8,7, 19,61,6);
}
