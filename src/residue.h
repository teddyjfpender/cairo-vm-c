#ifndef CVM_RESIDUE_H
#define CVM_RESIDUE_H
/* Field elements private to the EC, Pedersen and Poseidon helpers.
 *
 * With CVM_USE_INT128 a Fe is x*2^256 mod p, not fully reduced. Write
 * <k for "below k*p". Then 2^256 > 31.9p, and
 *     mul: <a times <b gives <1+ab/31.9    add: <a plus <b gives <a+b
 *     sub: <a minus <b, given an integer k >= b, gives <a+k
 *     tidy: anything below 2^256 gives <2
 * so formulas may delay reduction as long as they stay below 2^256.
 * Otherwise a Fe is the canonical Felt and every operation reduces. */
#include "felt.h"

#if defined(__GNUC__)
#define RESIDUE static __attribute__((unused))
#else
#define RESIDUE static
#endif
#define RESIDUE_DATA RESIDUE

typedef unsigned long Word;
typedef Felt Fe;
#define HIGH 0x0800000000000011UL

#ifdef CVM_USE_INT128
#include "borrow.h"
typedef __uint128_t Wide;

/* Accumulate into v and split off a limb. Each sum fits in 128 bits. */
#define MAC(lo,a,b,x) (v = (Wide)(a)*(b) + (x) + c, (lo) = (Word)v, c = (Word)(v >> 64))
#define ADC(lo,x) (v = (Wide)(x) + c, (lo) = (Word)v, c = (Word)(v >> 64))

/* p = 1 + HIGH*2^192, so -1/p = -1 modulo 2^192. Clear 192 bits and
 * then 64 more. Adding m to its own negative leaves only a carry. */
#define REDUCE(r) do { \
    m0 = -t0; \
    m1 = -t1 - (t0 != 0); \
    m2 = -t2 - ((t0 | t1) != 0); \
    c = (t0 | t1 | t2) != 0; \
    MAC(t3,m0,HIGH,t3); MAC(t4,m1,HIGH,t4); MAC(t5,m2,HIGH,t5); \
    ADC(t6,t6); t7 += c; \
    m0 = -t3; c = t3 != 0; \
    ADC(t4,t4); ADC(t5,t5); MAC(t6,m0,HIGH,t6); t7 += c; \
    (r)->limb[0] = t4; (r)->limb[1] = t5; (r)->limb[2] = t6; (r)->limb[3] = t7; \
} while (0)

RESIDUE void fe_mul_c(Fe *r, const Fe *a, const Fe *b)
{
    Word a0, a1, a2, a3, b0, b1, b2, b3;
    Word t0, t1, t2, t3, t4, t5, t6, t7, m0, m1, m2, c;
    Wide v;

    a0 = a->limb[0]; a1 = a->limb[1]; a2 = a->limb[2]; a3 = a->limb[3];
    b0 = b->limb[0]; b1 = b->limb[1]; b2 = b->limb[2]; b3 = b->limb[3];
    c = 0;
    MAC(t0,a0,b0,0); MAC(t1,a0,b1,0); MAC(t2,a0,b2,0); MAC(t3,a0,b3,0); t4 = c;
    c = 0;
    MAC(t1,a1,b0,t1); MAC(t2,a1,b1,t2); MAC(t3,a1,b2,t3); MAC(t4,a1,b3,t4); t5 = c;
    c = 0;
    MAC(t2,a2,b0,t2); MAC(t3,a2,b1,t3); MAC(t4,a2,b2,t4); MAC(t5,a2,b3,t5); t6 = c;
    c = 0;
    MAC(t3,a3,b0,t3); MAC(t4,a3,b1,t4); MAC(t5,a3,b2,t5); MAC(t6,a3,b3,t6); t7 = c;
    REDUCE(r);
}

/* Keep the four mulx/adc results in integer registers through the
 * stores. Packing to one vector here can serialize the next multiply,
 * which reads the same limbs individually. All inputs are consumed
 * before the first store, including when r aliases an input. */
RESIDUE void fe_store(Fe *r, Word x0, Word x1, Word x2, Word x3)
{
    volatile Word *d;

    d = r->limb;
    d[0] = x0;
    d[1] = x1;
    d[2] = x2;
    d[3] = x3;
}

#if defined(__x86_64__) && defined(__ADX__) && defined(__BMI2__) && \
    defined(__GNUC__) && defined(__OPTIMIZE__) && !defined(CVM_NO_ASM)
/* After the first row, add a word times b to four words at offset i.
 * CF carries the low halves, OF the high halves. Neither carry leaves
 * the five-word sum. The unshifted new row is < R^5 - R^4, and the
 * four old words are < R^4. Each block starts a fresh carry chain and
 * declares every read and clobber. See tools/lean_residue.lean. */
#define ADDROW(i,w,x,y,z,last) \
    __asm__( \
        "movq %[a], %%rdx\n\t" \
        "xorq %[end], %[end]\n\t" \
        "mulxq %[b0], %[l], %[h]\n\t" \
        "adcxq %[l], %[s0]\n\t" \
        "adoxq %[h], %[s1]\n\t" \
        "mulxq %[b1], %[l], %[h]\n\t" \
        "adcxq %[l], %[s1]\n\t" \
        "adoxq %[h], %[s2]\n\t" \
        "mulxq %[b2], %[l], %[h]\n\t" \
        "adcxq %[l], %[s2]\n\t" \
        "adoxq %[h], %[s3]\n\t" \
        "mulxq %[b3], %[l], %[h]\n\t" \
        "adcxq %[l], %[s3]\n\t" \
        "adoxq %[h], %[end]\n\t" \
        "adcq $0, %[end]" \
        : [s0] "+&r"(w), [s1] "+&r"(x), [s2] "+&r"(y), [s3] "+&r"(z), \
          [end] "=&r"(last), [l] "=&r"(l), [h] "=&r"(h) \
        : [a] "m"(a->limb[i]), [b0] "m"(b->limb[0]), [b1] "m"(b->limb[1]), \
          [b2] "m"(b->limb[2]), [b3] "m"(b->limb[3]) : "cc", "rdx")

/* Identical sparse cancellation to REDUCE. %0...%7 are t0...t7,
 * %8 and %9 hold the middle and high digits of -(t2:t1:t0).
 * Add both the carry from t3 and the carry of its negation to the
 * high half of the first product. This half is at most HIGH-1,
 * so the second adc clears both CF and OF. The two chains can now
 * accumulate the remaining halves without a serial carry pass. */
#define REDUCE_ADX() \
    __asm__( \
        "xorq %8, %8\n\t" \
        "xorq %9, %9\n\t" \
        "negq %0\n\t" \
        "sbbq %1, %8\n\t" \
        "sbbq %2, %9\n\t" \
        "mulxq %0, %1, %2\n\t" \
        "adcq %1, %3\n\t" \
        "adcq $0, %2\n\t" \
        "negq %3\n\t" \
        "adcq $0, %2\n\t" \
        "mulxq %8, %0, %8\n\t" \
        "mulxq %9, %1, %9\n\t" \
        "adcxq %2, %4\n\t" \
        "adoxq %0, %4\n\t" \
        "adcxq %1, %5\n\t" \
        "adoxq %8, %5\n\t" \
        "mulxq %3, %2, %1\n\t" \
        "adcxq %9, %6\n\t" \
        "adoxq %2, %6\n\t" \
        "adoxq %1, %7\n\t" \
        "adcq $0, %7" \
        : "+&r"(t0), "+&r"(t1), "+&r"(t2), "+&r"(t3), \
          "+&r"(t4), "+&r"(t5), "+&r"(t6), "+&r"(t7), \
          "=&r"(l), "=&r"(h) : "d"(HIGH) : "cc")

RESIDUE __attribute__((noinline)) void fe_mul(Fe *r, const Fe *a, const Fe *b)
{
    Word t0, t1, t2, t3, t4, t5, t6, t7, l, h;
    __asm__(
        "movq %[a], %%rdx\n\t"
        "mulxq %[b0], %[t0], %[t1]\n\t"
        "mulxq %[b1], %[l], %[t2]\n\t"
        "addq %[l], %[t1]\n\t"
        "mulxq %[b2], %[l], %[t3]\n\t"
        "adcq %[l], %[t2]\n\t"
        "mulxq %[b3], %[l], %[t4]\n\t"
        "adcq %[l], %[t3]\n\t"
        "adcq $0, %[t4]"
        : [t0] "=&r"(t0), [t1] "=&r"(t1), [t2] "=&r"(t2),
          [t3] "=&r"(t3), [t4] "=&r"(t4), [l] "=&r"(l)
        : [a] "m"(a->limb[0]), [b0] "m"(b->limb[0]), [b1] "m"(b->limb[1]),
          [b2] "m"(b->limb[2]), [b3] "m"(b->limb[3]) : "cc", "rdx");
    ADDROW(1,t1,t2,t3,t4,t5);
    ADDROW(2,t2,t3,t4,t5,t6);
    ADDROW(3,t3,t4,t5,t6,t7);
    REDUCE_ADX();
    fe_store(r, t4, t5, t6, t7);
}

RESIDUE __attribute__((noinline)) void fe_sqr(Fe *r, const Fe *a)
{
    Word t0, t1, t2, t3, t4, t5, t6, t7, l, h;

    /* Six cross products occupying columns 1 through 6. */
    __asm__(
        "movq %[a0], %%rdx\n\t"
        "mulxq %[a1], %0, %1\n\t"
        "mulxq %[a2], %6, %2\n\t"
        "addq %6, %1\n\t"
        "mulxq %[a3], %6, %3\n\t"
        "adcq %6, %2\n\t"
        "adcq $0, %3\n\t"
        "movq %[a1], %%rdx\n\t"
        "xorq %4, %4\n\t"
        "mulxq %[a2], %6, %7\n\t"
        "adcxq %6, %2\n\t"
        "adoxq %7, %3\n\t"
        "mulxq %[a3], %6, %7\n\t"
        "adcxq %6, %3\n\t"
        "adoxq %7, %4\n\t"
        "adcq $0, %4\n\t"
        "movq %[a2], %%rdx\n\t"
        "mulxq %[a3], %6, %5\n\t"
        "addq %6, %4\n\t"
        "adcq $0, %5"
        : "=&r"(t1), "=&r"(t2), "=&r"(t3), "=&r"(t4), "=&r"(t5),
          "=&r"(t6), "=&r"(l), "=&r"(h)
        : [a0] "m"(a->limb[0]), [a1] "m"(a->limb[1]),
          [a2] "m"(a->limb[2]), [a3] "m"(a->limb[3])
        : "cc", "rdx");
    /* Double off-diagonals with CF while adding squares with OF. */
    __asm__(
        "xorq %7, %7\n\t"
        "movq %[a0], %%rdx\n\t"
        "mulxq %%rdx, %0, %9\n\t"
        "adcxq %1, %1\n\t"
        "adoxq %9, %1\n\t"
        "movq %[a1], %%rdx\n\t"
        "mulxq %%rdx, %8, %9\n\t"
        "adcxq %2, %2\n\t"
        "adoxq %8, %2\n\t"
        "adcxq %3, %3\n\t"
        "adoxq %9, %3\n\t"
        "movq %[a2], %%rdx\n\t"
        "mulxq %%rdx, %8, %9\n\t"
        "adcxq %4, %4\n\t"
        "adoxq %8, %4\n\t"
        "adcxq %5, %5\n\t"
        "adoxq %9, %5\n\t"
        "movq %[a3], %%rdx\n\t"
        "mulxq %%rdx, %8, %9\n\t"
        "adcxq %6, %6\n\t"
        "adoxq %8, %6\n\t"
        "adcxq %7, %7\n\t"
        "adoxq %9, %7"
        : "=&r"(t0), "+&r"(t1), "+&r"(t2), "+&r"(t3),
          "+&r"(t4), "+&r"(t5), "+&r"(t6), "=&r"(t7),
          "=&r"(l), "=&r"(h)
        : [a0] "m"(a->limb[0]), [a1] "m"(a->limb[1]),
          [a2] "m"(a->limb[2]), [a3] "m"(a->limb[3])
        : "cc", "rdx");
    REDUCE_ADX();
    fe_store(r, t4, t5, t6, t7);
}
#undef REDUCE_ADX
#undef ADDROW
#else
#define fe_mul fe_mul_c
RESIDUE void fe_sqr(Fe *r, const Fe *a)
{
    Word a0, a1, a2, a3;
    Word t0, t1, t2, t3, t4, t5, t6, t7, m0, m1, m2, c;
    Wide v;

    a0 = a->limb[0]; a1 = a->limb[1]; a2 = a->limb[2]; a3 = a->limb[3];
    /* Six cross products, doubled, then the four squares. */
    c = 0;
    MAC(t1,a0,a1,0); MAC(t2,a0,a2,0); MAC(t3,a0,a3,0); t4 = c;
    c = 0;
    MAC(t3,a1,a2,t3); MAC(t4,a1,a3,t4); t5 = c;
    c = 0;
    MAC(t5,a2,a3,t5); t6 = c;
    t7 = t6 >> 63;
    t6 = (t6 << 1) | (t5 >> 63);
    t5 = (t5 << 1) | (t4 >> 63);
    t4 = (t4 << 1) | (t3 >> 63);
    t3 = (t3 << 1) | (t2 >> 63);
    t2 = (t2 << 1) | (t1 >> 63);
    t1 <<= 1;
    c = 0;
    MAC(t0,a0,a0,0); ADC(t1,t1);
    MAC(t2,a1,a1,t2); ADC(t3,t3);
    MAC(t4,a2,a2,t4); ADC(t5,t5);
    MAC(t6,a3,a3,t6); t7 += c;
    REDUCE(r);
}

#endif

RESIDUE void fe_add(Fe *r, const Fe *a, const Fe *b)
{
    Word x, y, z, c;

    /* As in felt_add, the low three limbs carry one bit each. Delay
     * stores to keep a single carry chain even when a source aliases r. */
    x = cvm_add_word(a->limb[0], b->limb[0], 0, &c);
    y = cvm_add_word(a->limb[1], b->limb[1], c, &c);
    z = cvm_add_word(a->limb[2], b->limb[2], c, &c);
    r->limb[3] = a->limb[3] + b->limb[3] + c;
    r->limb[0] = x;
    r->limb[1] = y;
    r->limb[2] = z;
}

/* Only for multiplication by 4 or 8 with a product below 2^256.
 * The input and output may coincide. Each pair of shifted pieces is
 * disjoint, so no carry chain or intermediate reduction is needed. */
RESIDUE void fe_scale(Fe *r, const Fe *a, unsigned n)
{
    Word x0, x1, x2, x3;

    x0 = a->limb[0]; x1 = a->limb[1];
    x2 = a->limb[2]; x3 = a->limb[3];
    r->limb[0] = x0 << n;
    r->limb[1] = (x1 << n) | (x0 >> (64-n));
    r->limb[2] = (x2 << n) | (x1 >> (64-n));
    r->limb[3] = (x3 << n) | (x2 >> (64-n));
}

/* Keep the borrow and carry in separate chains. The intermediate
 * difference wraps at 2^256, and adding k*p restores the same value
 * within the range required by each caller. */
RESIDUE void fe_sub(Fe *r, const Fe *a, const Fe *b, Word k)
{
    Word t0, t1, t2, t3;
    Word c;

    t0 = cvm_sub_word(a->limb[0], b->limb[0], 0, &c);
    t1 = cvm_sub_word(a->limb[1], b->limb[1], c, &c);
    t2 = cvm_sub_word(a->limb[2], b->limb[2], c, &c);
    t3 = a->limb[3] - b->limb[3] - c;
    /* k*p has just two nonzero limbs. Middle limbs change only
     * when the addition of k wraps at the bottom. Inputs are already
     * in temporaries, so either source may alias the destination. */
    t0 += k;
    if (t0 < k && ++t1 == 0 && ++t2 == 0) ++t3;
    r->limb[0] = t0;
    r->limb[1] = t1;
    r->limb[2] = t2;
    r->limb[3] = t3 + k*HIGH;
}

/* With q = floor(a/2^251), a - (q-1)*p lies in (0,2p) if q > 0.
 * For q = 0 the input is already below p. */
RESIDUE void fe_tidy(Fe *a)
{
    Word k, c;

    k = a->limb[3] >> 59;
    k -= k != 0;
    c = a->limb[0];
    a->limb[0] -= k;
    if (c < k && a->limb[1]-- == 0 && a->limb[2]-- == 0) --a->limb[3];
    a->limb[3] -= k*HIGH;
}

/* Is a value below 2^256 a multiple of p? k*p is (k,0,0,k*HIGH). */
RESIDUE int fe_zero(const Fe *a)
{
    return !(a->limb[1] | a->limb[2] | (a->limb[0] >> 5) |
             (a->limb[3] ^ (a->limb[0]*HIGH)));
}

/* Make a value below 2p unique. */
RESIDUE void fe_unique(Fe *a)
{
    static const Fe p = {{1, 0, 0, HIGH}};

    if (!felt_valid(a))
        fe_sub(a, a, &p, 0);
}

/* 2^512 mod p and 2^256 mod p. Checked by tests/ec.c. */
RESIDUE_DATA const Fe fe_square_radix = {{
    0xfffffd737e000401UL, 0x00000001330fffffUL,
    0xffffffffff6f8000UL, 0x07ffd4ab5e008810UL
}};
RESIDUE_DATA const Fe fe_one = {{
    0xffffffffffffffe1UL, 0xffffffffffffffffUL,
    0xffffffffffffffffUL, 0x07fffffffffffdf0UL
}};

RESIDUE void fe_in(Fe *r, const Felt *a)
{
    fe_mul(r, a, &fe_square_radix);
}

RESIDUE void fe_out(Felt *r, const Fe *a)
{
    Word a0, a1, a2, m0, m1, m2, m3;
    Wide t;

    /* REDUCE for the product a*1. The upper four input limbs are zero.
       As soon as the fourth cancellation digit is known, include its
       carry in the next column. Each column fits in Wide, since a high
       half is at most HIGH and each multiplier fits one word. Read all
       the inputs before writing, including when r aliases a. */
    a0 = a->limb[0]; a1 = a->limb[1]; a2 = a->limb[2];
    m0 = -a0;
    m1 = -a1 - (a0 != 0);
    m2 = -a2 - ((a0 | a1) != 0);
    t = (Wide)m0*HIGH + a->limb[3] + ((a0 | a1 | a2) != 0);
    m3 = -(Word)t;
    t = (Wide)m1*HIGH + (t >> 64) + (m3 != 0);
    r->limb[0] = (Word)t;
    t = (Wide)m2*HIGH + (t >> 64);
    r->limb[1] = (Word)t;
    t = (Wide)m3*HIGH + (t >> 64);
    r->limb[2] = (Word)t;
    r->limb[3] = (Word)(t >> 64);
    /* For W = 2^256, (a + m*p)/W < p+1 since a,m < W.
       The only possible noncanonical answer is p itself. */
    if (r->limb[3] == HIGH && r->limb[0] == 1)
        r->limb[3] = r->limb[0] = 0;
}
#else
RESIDUE_DATA const Fe fe_one = {{1, 0, 0, 0}};
#define fe_mul(r,a,b) felt_mul(r,a,b)
#define fe_sqr(r,a) felt_mul(r,a,a)
#define fe_add(r,a,b) felt_add(r,a,b)
#define fe_sub(r,a,b,k) felt_sub(r,a,b)
#define fe_tidy(a) ((void)(a))
#define fe_unique(a) ((void)(a))
RESIDUE void fe_scale(Fe *r, const Fe *a, unsigned n)
{
    felt_add(r,a,a);
    felt_add(r,r,r);
    if (n == 3) felt_add(r,r,r);
}
#define fe_zero(a) (!((a)->limb[0] | (a)->limb[1] | (a)->limb[2] | (a)->limb[3]))
#define fe_in(r,a) (*(r) = *(a))
#define fe_out(r,a) (*(r) = *(a))
#endif
#endif
