/* Eight independent permutations. The scalar path handles an individual
 * deduction, a short tail or a segment that needs ordered diagnostics.
 * Included from poseidon.c to reuse the single checked round-key table. */
#include <immintrin.h>

typedef __m512i V8;
typedef struct { V8 d[5]; } Fe8;

/* B = 2^52, R = B^5 = 2^260, p = 1 + H3 B^3 + H4 B^4. */
#define P8_MASK ((1UL << 52) - 1)
#define P8_H3 (17UL << 36)
#define P8_H4 (1UL << 43)
#define SPLAT(x) _mm512_set1_epi64((long)(x))
#define ADD8 _mm512_add_epi64
#define SUB8 _mm512_sub_epi64
#define LO8 _mm512_madd52lo_epu64
#define HI8 _mm512_madd52hi_epu64

/* Normalize the low digits. Mixed rows may temporarily have negative
 * digits. Arithmetic shift gives floor division even in those lanes. */
static CVM_IFMA_TARGET void carry8(Fe8 *a)
{
    int i;

    for (i = 0; i < 4; ++i) {
        a->d[i+1] = ADD8(a->d[i+1], _mm512_srai_epi64(a->d[i], 52));
        a->d[i] = _mm512_and_si512(a->d[i], SPLAT(P8_MASK));
    }
}

/* Both inputs have five normalized digits. Each IFMA adds one half of
 * a 52x52 product to the corresponding column. A column receives at
 * most nine product halves and four reduction halves, each < B, and a
 * small carry. Leave the resulting columns below 14B. A caller that
 * needs normalized digits for another product must call carry8. */
static CVM_IFMA_TARGET __inline__ __attribute__((always_inline))
void product8(Fe8 *r, const Fe8 *a, const Fe8 *b)
{
    V8 t[10], h[10], m, carry, zero;
    int i;

    zero = _mm512_setzero_si512();
    /* Separate accumulators shorten the two IFMA dependency chains. */
    for (i = 0; i < 10; ++i) t[i] = h[i] = zero;
#define MAC8(i,j) \
    t[i+j] = LO8(t[i+j], a->d[i], b->d[j]); \
    h[i+j+1] = HI8(h[i+j+1], a->d[i], b->d[j])
#define ROW8(i) MAC8(i,0); MAC8(i,1); MAC8(i,2); MAC8(i,3); MAC8(i,4)
    if (a == b) {
        /* The ten distinct cross products appear twice in the square.
         * Combine high and low halves before doubling, so each column
         * is doubled only once. Then add the five diagonal products. */
        MAC8(0,1); MAC8(0,2); MAC8(0,3); MAC8(0,4);
        MAC8(1,2); MAC8(1,3); MAC8(1,4);
        MAC8(2,3); MAC8(2,4); MAC8(3,4);
        for (i = 1; i < 9; ++i) {
            t[i] = ADD8(t[i], h[i]);
            t[i] = ADD8(t[i], t[i]);
            h[i] = zero;
        }
        MAC8(0,0); MAC8(1,1); MAC8(2,2); MAC8(3,3); MAC8(4,4);
    } else {
        ROW8(0); ROW8(1); ROW8(2); ROW8(3); ROW8(4);
    }
#undef ROW8
#undef MAC8
    for (i = 1; i < 10; ++i) t[i] = ADD8(t[i], h[i]);

    /* For T = t[i] plus the incoming carry, m = -T. Since p mod B
     * is 1, m mod B cancels this column. IFMA reads just those low
     * bits. Keep the next carry negated, floor(m/B) = -ceil(T/B),
     * until the last cancellation. All signed shifts are exact. */
    carry = zero;
#define CANCEL8(i) \
    m = SUB8(carry, t[i]); \
    carry = _mm512_srai_epi64(m, 52); \
    t[i+3] = LO8(t[i+3], m, SPLAT(P8_H3)); \
    t[i+4] = LO8(t[i+4], m, SPLAT(P8_H4)); \
    t[i+4] = HI8(t[i+4], m, SPLAT(P8_H3)); \
    t[i+5] = HI8(t[i+5], m, SPLAT(P8_H4))
    CANCEL8(0); CANCEL8(1); CANCEL8(2); CANCEL8(3); CANCEL8(4);
#undef CANCEL8
    t[5] = SUB8(t[5], carry);
    for (i = 0; i < 5; ++i) r->d[i] = t[i+5];
}

/* Replace a by a - (floor(a / 2^251) - 1)*p. For 0 <= a < 28p
 * this lies in (0,2p). Even if the quotient is zero, adding one p
 * is safe. The low and middle adjustments can wait for carry8.
 * The quotient times H3 fits one 52-bit digit. */
static CVM_IFMA_TARGET void tidy8(Fe8 *a)
{
    V8 q, middle;

    carry8(a);
    q = _mm512_srli_epi64(a->d[4], 43);
    middle = LO8(_mm512_setzero_si512(), q, SPLAT(P8_H3));
    a->d[0] = ADD8(a->d[0], SUB8(SPLAT(1), q));
    a->d[3] = ADD8(a->d[3], SUB8(SPLAT(P8_H3), middle));
    a->d[4] = ADD8(_mm512_and_si512(a->d[4], SPLAT(P8_H4-1)), SPLAT(P8_H4));
}

/* The existing scaled key is k*2^256 mod p. Shift it by four to
 * represent k*R, unpacking to five digits at the same time. The
 * unreduced key is <16p, the mixed input <8p, so the keyed input
 * is <24p. Since R > 511p, the square is <2.13p and cube <2p. */
static CVM_IFMA_TARGET __inline__ __attribute__((always_inline))
void cube8(Fe8 *a, const Fe *key)
{
    Fe8 square;
    const Word *k;

    k = key->limb;
    a->d[0] = ADD8(a->d[0], SPLAT((k[0] << 4) & P8_MASK));
    a->d[1] = ADD8(a->d[1], SPLAT(((k[0] >> 48) | (k[1] << 16)) & P8_MASK));
    a->d[2] = ADD8(a->d[2], SPLAT(((k[1] >> 36) | (k[2] << 28)) & P8_MASK));
    a->d[3] = ADD8(a->d[3], SPLAT(((k[2] >> 24) | (k[3] << 40)) & P8_MASK));
    a->d[4] = ADD8(a->d[4], SPLAT(k[3] >> 12));
    carry8(a);
    product8(&square, a, a);
    carry8(&square);
    /* Mixing is linear, so postpone the second carry pass until the
     * following tidy, keyed cube or final conversion. */
    product8(a, &square, a);
}

static CVM_IFMA_TARGET void bias8(Fe8 *a, Word k)
{
    a->d[0] = ADD8(a->d[0], SPLAT(k));
    a->d[3] = ADD8(a->d[3], SPLAT(k*P8_H3));
    a->d[4] = ADD8(a->d[4], SPLAT(k*P8_H4));
}

static CVM_IFMA_TARGET void full8(Fe8 s[3], const Fe *key)
{
    V8 x, y, z, xy, xz;
    int i, j;

    for (i = 0; i < 4; ++i) {
        for (j = 0; j < 3; ++j) cube8(s+j, key++);
        for (j = 0; j < 5; ++j) {
            x = s[0].d[j]; y = s[1].d[j]; z = s[2].d[j];
            xy = ADD8(x, y);
            xz = ADD8(x, z);
            s[0].d[j] = ADD8(xy, ADD8(x, xz));
            s[1].d[j] = SUB8(xz, y);
            s[2].d[j] = SUB8(xy, ADD8(z, z));
        }
        bias8(s+1, 2);
        bias8(s+2, 4);
        tidy8(s);
        tidy8(s+1);
    }
}

/* Same coordinates and bounds as partial(). Each loose cube digit
 * is below 14B and each tidied digit below 2B in magnitude. Even
 * the full round's 3*x+y+z stays below 70B, and the partial rounds
 * have |u| < 4B and |v| < 8B per digit before mixing. */
static CVM_IFMA_TARGET void partial8(Fe8 s[3], const Fe *key)
{
    Fe8 u, v;
    V8 t, w;
    int i, j;

    for (j = 0; j < 5; ++j) {
        u.d[j] = ADD8(s[0].d[j], s[1].d[j]);
        v.d[j] = SUB8(s[0].d[j], s[1].d[j]);
    }
    bias8(&v, 2);
    for (i = 0; i < 82; ++i) {
        cube8(s+2, key++);
        for (j = 0; j < 5; ++j) {
            w = s[2].d[j];
            t = ADD8(ADD8(u.d[j], v.d[j]), w);
            s[2].d[j] = SUB8(u.d[j], ADD8(w, w));
            v.d[j] = ADD8(u.d[j], u.d[j]);
            u.d[j] = ADD8(t, t);
        }
        bias8(s+2, 4);
        tidy8(&u);
    }
    cube8(s+2, key);
    for (j = 0; j < 5; ++j) {
        w = s[2].d[j];
        t = ADD8(v.d[j], w);
        s[0].d[j] = ADD8(ADD8(u.d[j], u.d[j]), t);
        s[1].d[j] = t;
        s[2].d[j] = SUB8(u.d[j], ADD8(w, w));
    }
    bias8(s+2, 4);
    tidy8(s);
    tidy8(s+1);
}

CVM_IFMA_TARGET void cvm_poseidon_batch(Felt state[24])
{
    /* 2^520 mod p in base B for conversion to Montgomery form. */
    static const Word square[5] = {
        0xd737e00040001UL, 0x330ffffffffffUL, 0xf800000000001UL,
        0x10ffffffff6UL, 0x7d4ab5e0088UL
    };
    Fe8 s[3], factor;
    Word digit[5][8], *x;
    int i, j, lane;

    for (i = 0; i < 5; ++i) factor.d[i] = SPLAT(square[i]);
    for (j = 0; j < 3; ++j) {
        for (lane = 0; lane < 8; ++lane) {
            x = state[3*lane+j].limb;
            digit[0][lane] = x[0] & P8_MASK;
            digit[1][lane] = ((x[0] >> 52) | (x[1] << 12)) & P8_MASK;
            digit[2][lane] = ((x[1] >> 40) | (x[2] << 24)) & P8_MASK;
            digit[3][lane] = ((x[2] >> 28) | (x[3] << 36)) & P8_MASK;
            digit[4][lane] = x[3] >> 16;
        }
        for (i = 0; i < 5; ++i) s[j].d[i] = _mm512_loadu_si512(digit[i]);
        product8(s+j, s+j, &factor);
        carry8(s+j);
    }
    full8(s, scaled_keys);
    partial8(s, scaled_keys + 12);
    full8(s, scaled_keys + 12 + 83);
    factor.d[0] = SPLAT(1);
    for (i = 1; i < 5; ++i) factor.d[i] = _mm512_setzero_si512();
    for (j = 0; j < 3; ++j) {
        carry8(s+j);
        product8(s+j, s+j, &factor);
        carry8(s+j);
        for (i = 0; i < 5; ++i) _mm512_storeu_si512(digit[i], s[j].d[i]);
        for (lane = 0; lane < 8; ++lane) {
            x = state[3*lane+j].limb;
            x[0] = digit[0][lane] | (digit[1][lane] << 52);
            x[1] = (digit[1][lane] >> 12) | (digit[2][lane] << 40);
            x[2] = (digit[2][lane] >> 24) | (digit[3][lane] << 28);
            x[3] = (digit[3][lane] >> 36) | (digit[4][lane] << 16);
            fe_unique(state+3*lane+j);
        }
    }
}
#undef P8_MASK
#undef P8_H3
#undef P8_H4
#undef SPLAT
#undef ADD8
#undef SUB8
#undef LO8
#undef HI8
