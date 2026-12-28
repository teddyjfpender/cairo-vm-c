#include "internal.h"
#include <string.h>

#define LOW32 0xffffffffUL

/* Index of the highest bit of a nonzero word. */
static int high_bit(CvmWord x)
{
#ifdef __GNUC__
    return 63-__builtin_clzl(x);
#else
    int i;

    i = 0;
    if (x >> 32) { x >>= 32; i += 32; }
    if (x >> 16) { x >>= 16; i += 16; }
    if (x >> 8) { x >>= 8; i += 8; }
    if (x >> 4) { x >>= 4; i += 4; }
    if (x >> 2) { x >>= 2; i += 2; }
    return i + (int)(x >> 1);
#endif
}

#if defined(CVM_USE_INT128) && defined(__x86_64__) && defined(__GNUC__) && !defined(CVM_NO_ASM)
#define CVM_DIV_WORD
/* All callers have high < divisor, so DIV cannot overflow or divide
 * by zero. Its two outputs are the quotient and remainder. Preserve
 * the guard around this operation even when a result is unused. */
static CvmWord div_word(CvmWord high, CvmWord low, CvmWord divisor, CvmWord *rem)
{
    __asm__ volatile ("divq %2" : "+a"(low), "+d"(high) : "r"(divisor) : "cc");
    *rem = high;
    return low;
}

/* Knuth division in base B = 2^64. Normalize once, so the leading
 * divisor digit is at least B/2. The extra numerator digit is always
 * present, including when a shift is unnecessary. */
CVM_HOT
static void knuth(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                  const CvmWord *b, int n, int width, CvmWord *u, CvmWord *v)
{
    CvmWord top, d, carry, low;
    __uint128_t t;
    int shift, i, j;

    shift = 63-high_bit(b[n-1]);
    if (shift) {
        carry = 0;
        for (i = 0; i < words; ++i) {
            u[i] = (a[i] << shift) | carry;
            carry = a[i] >> (64-shift);
        }
        u[words] = carry;
        carry = 0;
        for (i = 0; i < n; ++i) {
            v[i] = (b[i] << shift) | carry;
            carry = b[i] >> (64-shift);
        }
    } else {
        memcpy(u,a,words*sizeof *u);
        u[words] = 0;
        memcpy(v,b,n*sizeof *v);
    }
    top = v[n-1];
    for (j = words-n; j >= 0; --j) {
        /* The previous remainder is below v, so the true digit
         * fits one word. Saturate the estimate when the top digits
         * tie. The normalized estimate is at most two too large. */
        if (u[j+n] >= top) d = ~0UL;
        else d = div_word(u[j+n],u[j+n-1],top,&carry);
        carry = 0;
        for (i = 0; i < n; ++i) {
            t = (__uint128_t)d*v[i] + carry;
            low = (CvmWord)t;
            /* With carry <= d, t <= d*B. Equality implies a
             * zero low word and no borrow, so carry stays <= d. */
            carry = (CvmWord)(t >> 64) + (u[j+i] < low);
            u[j+i] -= low;
        }
        /* Keep the high word intact. Subtract the carry of each
         * add-back from its deficit instead of overflowing u[j+n]. */
        while (u[j+n] < carry) {
            --d;
            t = 0;
            for (i = 0; i < n; ++i) {
                t = (__uint128_t)u[j+i] + v[i] + (t >> 64);
                u[j+i] = (CvmWord)t;
            }
            carry -= (CvmWord)(t >> 64);
        }
        if (q) q[j] = d;
    }
    u[n] = 0;
    for (i = 0; i < n; ++i) {
        r[i] = u[i] >> shift;
        if (shift) r[i] |= u[i+1] << (64-shift);
    }
    for (; i < width; ++i) r[i] = 0;
}
#else
/* Convert to base 2^32 with a common left shift. The top output
 * digit holds any carry. */
static void unpack(CvmWord *dst, const CvmWord *a, int n, int shift)
{
    CvmWord x, carry;
    int i;

    carry = 0;
    for (i = 0; i < n; ++i) {
        x = (a[i] << shift) | carry;
        dst[2*i] = x & LOW32;
        dst[2*i+1] = x >> 32;
        carry = shift ? a[i] >> (64-shift) : 0;
    }
    dst[2*n] = carry;
}

/* Knuth's normalized long division. Each trial quotient comes from
 * the leading two digits. A normalized divisor bounds the excess by
 * two, so at most two add-backs restore the nonnegative remainder. */
CVM_HOT
static void knuth(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                  const CvmWord *b, int count, int width, CvmWord *u, CvmWord *v)
{
    CvmWord top, d, t, carry;
    int i, j, m, n, shift;

    m = 2*words - (a[words-1] <= LOW32);
    n = 2*count - (b[count-1] <= LOW32);
    top = b[count-1] >> (n%2 ? 0 : 32);
    shift = 31-high_bit(top);
    unpack(u,a,words,shift);
    unpack(v,b,count,shift);
    for (j = m-n; j >= 0; --j) {
        d = ((u[j+n] << 32) | u[j+n-1]) / v[n-1];
        if (d > LOW32) d = LOW32;
        carry = 0;
        for (i = 0; i < n; ++i) {
            t = d*v[i] + carry;
            carry = (t >> 32) + (u[j+i] < (t & LOW32));
            u[j+i] = (u[j+i] - t) & LOW32;
        }
        /* Leave the high digit unsubtracted to detect a borrow.
         * After correction it cancels carry and can be discarded. */
        while (u[j+n] < carry) {
            --d;
            t = 0;
            for (i = 0; i < n; ++i) {
                t = u[j+i] + v[i] + (t >> 32);
                u[j+i] = t & LOW32;
            }
            u[j+n] += t >> 32;
        }
        if (q) q[j/2] |= d << (32*(j%2));
    }
    for (i = 0; i < width; ++i) r[i] = 0;
    u[n] = 0;
    for (i = 0; i < n; ++i) {
        t = (u[i] | (u[i+1] << 32)) >> shift;
        r[i/2] |= (t & LOW32) << (32*(i%2));
    }
}

#endif

/* Two copies of the division, with work space for their longest operands. The hints of
 * Cairo 1 classes divide at most 12 words by four. Known sizes make shorter loops. */
CVM_HOT
static void divide_four(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                        const CvmWord *b, int n)
{
    CvmWord u[25], v[9] = {0};
    knuth(q,r,a,words,b,n,4,u,v);
}

CVM_APART
static void divide(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                   const CvmWord *b, int n, int width)
{
    CvmWord u[29], v[17] = {0};
    knuth(q,r,a,words,b,n,width,u,v);
}

/* r is the low n words of a, with zeros up to width. */
CVM_HOT
static void low_words(CvmWord *r, const CvmWord *a, int n, int width)
{
    int i;
    for (i = 0; i < n; ++i) r[i] = a[i];
    for (; i < width; ++i) r[i] = 0;
}

/* q is a without its low `from` words and `shift` more bits. */
CVM_HOT
static void high_words(CvmWord *q, const CvmWord *a, int words, int from, int shift)
{
    int i;
    for (i = from; i < words; ++i) {
        q[i-from] = a[i] >> shift;
        if (shift && i+1 < words) q[i-from] |= a[i+1] << (64-shift);
    }
}

/* For any width there is one small copy of each: compilers unroll such loops. */
CVM_APART
static void low_words_any(CvmWord *r, const CvmWord *a, int n, int width)
{
    low_words(r,a,n,width);
}

CVM_APART
static void high_words_any(CvmWord *q, const CvmWord *a, int words, int from, int shift)
{
    high_words(q,a,words,from,shift);
}
#define LOW(r,a,n) (four ? low_words(r,a,n,width) : low_words_any(r,a,n,width))
#define HIGH(q,a,n,from,shift) (four ? high_words(q,a,n,from,shift) : high_words_any(q,a,n,from,shift))

/* Cairo 0 helpers combine unreduced felt limbs at 128-bit offsets. Two
 * extra words on each side suffice even before the guest range checks.
 * Keep the stricter CASM and modulo API limits on the wrapper below.
 * All buffers are separate. The quotient may be omitted. Only a
 * caller with at most 12 words and a width of 4 may ask for `four`. */
CVM_HOT
static int divrem(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                  const CvmWord *b, int width, int four)
{
    CvmWord u;
    int i, j, n, shift;

    if (words < 1 || words > 14 || width < 1 || width > 8) return 0;
    n = width;
    while (n && !b[n-1]) --n;
    if (!n) return 0;
    if (q) for (i = 0; i < words; ++i) q[i] = 0;
    /* CASM range reductions usually split at bit 64, 123 or 128.
     * Divide by any power of two with a shift and a low-bit mask. */
    u = b[n-1];
    if (!(u & (u-1))) {
        for (j = 0; j < n-1 && !b[j]; ++j) {}
        if (j == n-1) {
            LOW(r,a,words <= j ? words : j+1);
            r[j] &= u-1;
            if (!q) return 1;
            shift = u == 1 ? 0 : high_bit(u);
            HIGH(q,a,words,j,shift);
            return 1;
        }
    }
    while (words && !a[words-1]) --words;
#ifdef CVM_DIV_WORD
    if (n == 1) {
        /* A remainder is always smaller than b[0]. */
        CvmWord digit;
        u = 0;
        for (i = words-1; i >= 0; --i) {
            digit = div_word(u,a[i],b[0],&u);
            if (q) q[i] = digit;
        }
        LOW(r,&u,1);
        return 1;
    }
#else
    if (n == 1 && b[0] <= LOW32) {
        /* Carry < divisor, so a half-limb shift still fits. */
        u = 0;
        for (i = words-1; i >= 0; --i) {
            u = (u << 32) | (a[i] >> 32);
            if (q) q[i] = (u/b[0]) << 32;
            u = ((u%b[0]) << 32) | (a[i] & LOW32);
            if (q) q[i] |= u/b[0];
            u %= b[0];
        }
        LOW(r,&u,1);
        return 1;
    }
#endif
    if (words < n || (words == n && a[n-1] < b[n-1])) {
        LOW(r,a,words);
    } else if (words == 1) {
        if (q) q[0] = a[0]/b[0];
        u = a[0]%b[0];
        LOW(r,&u,1);
    } else if (four)
        divide_four(q,r,a,words,b,n);
    else
        divide(q,r,a,words,b,n,width);
    return 1;
}
#undef LOW
#undef HIGH

int cvm_divrem_legacy(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                      const CvmWord *b, int width)
{
    return divrem(q,r,a,words,b,width,0);
}

int cvm_divrem_n(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
                 const CvmWord *b, int width)
{
    if (words > 12 || width > 6) return 0;
    return cvm_divrem_legacy(q,r,a,words,b,width);
}

int cvm_divrem(CvmWord *q, CvmWord *r, const CvmWord *a, int words,
               const CvmWord *b)
{
    if (words > 12) return 0;
    return divrem(q,r,a,words,b,4,1);
}

/* Schoolbook product, 1..6 input words. Skip high zero digits, common
 * for quotients in EvalCircuit and U256InvModN. Keep a private zeroed
 * accumulator, including all unused high words, until the inputs have
 * been read. Each digit product + previous digit + carry is at most
 * (B-1)^2 + 2*(B-1) = B^2-1. See tools/lean_natural.lean. */
void cvm_nat_mul(CvmWord *product, const CvmWord *a, const CvmWord *b, int words)
{
#ifdef CVM_USE_INT128
    CvmWord digits[12] = {0};
    __uint128_t s;
#else
    CvmWord digits[24] = {0};
    CvmWord x, y, s;
#endif
    CvmWord carry;
    int i, j, m, n;

    m = n = words;
    while (m && !a[m-1]) --m;
    while (n && !b[n-1]) --n;
#ifdef CVM_USE_INT128
    for (i = 0; i < m; ++i) {
        carry = 0;
        for (j = 0; j < n; ++j) {
            s = (__uint128_t)a[i]*b[j] + digits[i+j] + carry;
            digits[i+j] = (CvmWord)s;
            carry = (CvmWord)(s >> 64);
        }
        digits[i+n] = carry;
    }
    memcpy(product,digits,2*words*sizeof *product);
#else
    m = 2*m - (m && a[m-1] <= LOW32);
    n = 2*n - (n && b[n-1] <= LOW32);
    for (i = 0; i < m; ++i) {
        x = (a[i/2] >> (32*(i%2))) & LOW32;
        carry = 0;
        for (j = 0; j < n; ++j) {
            y = (b[j/2] >> (32*(j%2))) & LOW32;
            s = x*y + digits[i+j] + carry;
            digits[i+j] = s & LOW32;
            carry = s >> 32;
        }
        digits[i+n] = carry;
    }
    for (i = 0; i < 2*words; ++i)
        product[i] = digits[2*i] | (digits[2*i+1] << 32);
#endif
}

void cvm_wide(Felt *lo, Felt *hi, const Felt *a, const Felt *b)
{
    CvmWord product[4];

    cvm_nat_mul(product, a->limb, b->limb, 2);
    lo->limb[0] = product[0]; lo->limb[1] = product[1];
    hi->limb[0] = product[2]; hi->limb[1] = product[3];
    lo->limb[2] = lo->limb[3] = hi->limb[2] = hi->limb[3] = 0;
}
