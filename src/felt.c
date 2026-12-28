/* Cairo field arithmetic in ANSI C. All public results are canonical. */
#include "felt.h"
#include "borrow.h"

typedef unsigned long Word;
#define HIGH 0x0800000000000011UL
#define MASK 0xffffffffUL

static const Felt modulus = {{1, 0, 0, HIGH}};
static const Felt zero = {{0, 0, 0, 0}};

static int valid(const Felt *a)
{
    return a->limb[3] < HIGH ||
        (a->limb[3] == HIGH && !(a->limb[2] | a->limb[1] | a->limb[0]));
}

int felt_valid(const Felt *a)
{
    return valid(a);
}

/* Add or subtract an unsigned 64-bit integer at the low end. The high
   limb wraps on a borrow, as do all other limbs. */
static void inc(Felt *a, Word k)
{
    a->limb[0] += k;
    if (a->limb[0] < k && ++a->limb[1] == 0 && ++a->limb[2] == 0)
        ++a->limb[3];
}

static void dec(Felt *a, Word k)
{
    Word low;

    low = a->limb[0];
    a->limb[0] -= k;
    if (low < k && a->limb[1]-- == 0 && a->limb[2]-- == 0)
        --a->limb[3];
}

static void add_p(Felt *a)
{
    inc(a, 1);
    a->limb[3] += HIGH;
}

static void sub_p(Felt *a)
{
    dec(a, 1);
    a->limb[3] -= HIGH;
}

void felt_add(Felt *r, const Felt *a, const Felt *b)
{
    Word x, y, z, h, c, borrow;

    cvm_add4(&x, &y, &z, &h, a->limb, b->limb);
    /* p is (HIGH,0,0,1). A nonzero low limb settles a high
       tie and can absorb the entire low correction without a
       borrow. Preserve the full chain when that limb is zero. */
    if (x) {
        c = h >= HIGH;
        r->limb[0] = x - c;
        r->limb[1] = y;
        r->limb[2] = z;
        r->limb[3] = h - c*HIGH;
        return;
    }
    c = h >= HIGH + !(y | z);
    r->limb[0] = 0UL - c;
    r->limb[1] = cvm_sub_word(y, 0, c, &borrow);
    r->limb[2] = cvm_sub_word(z, 0, borrow, &borrow);
    r->limb[3] = h - c*HIGH - borrow;
}

void felt_sub(Felt *r, const Felt *a, const Felt *b)
{
    Word x, y, z, h, c, borrow;

    cvm_sub4(&x, &y, &z, &h, a->limb, b->limb);
    /* Bit 255 records a borrow for inputs in [0,p]. */
    borrow = h >> 63;
    r->limb[0] = cvm_add_word(x, borrow, 0, &c);
    r->limb[1] = cvm_add_word(y, 0, c, &c);
    r->limb[2] = cvm_add_word(z, 0, c, &c);
    r->limb[3] = h + borrow*HIGH + c;
}

void felt_neg(Felt *r, const Felt *a)
{
    felt_sub(r, &zero, a);
}

static void mul_word(Felt *r, Word a, Word b)
{
    Word lo, mid, hi;

    if ((a | b) <= MASK) {
        r->limb[0] = a*b;
        r->limb[1] = r->limb[2] = r->limb[3] = 0;
        return;
    }
    lo = (a & MASK) * (b & MASK);
    mid = (a >> 32) * (b & MASK) + (lo >> 32);
    hi = (a >> 32) * (b >> 32) + (mid >> 32);
    mid = (mid & MASK) + (a & MASK) * (b >> 32);
    r->limb[0] = (lo & MASK) | (mid << 32);
    r->limb[1] = hi + (mid >> 32);
    r->limb[2] = r->limb[3] = 0;
}

#ifdef CVM_USE_INT128
#ifndef __SIZEOF_INT128__
#error "CVM_USE_INT128 requires compiler support for 128-bit arithmetic"
#endif

#include "product_adx.h"

/* Optional GCC/Clang backend. Unsigned products fill up to 128 bits.
   Signed reduction coefficients start below 2^64 in magnitude. Each
   fold increases that bound by less than 2^10, leaving ample room. */
typedef __uint128_t Wide;

static long product(Felt *r, const Felt *a, const Felt *b)
{
    Word x[8];
    __int128_t t[8];
    int i;
#ifdef CVM_HAVE_ADX_PRODUCT
    if (a == b)
        cvm_square_words(x, a);
    else
        cvm_mul_words(x, a, b);
#else
    Word carry;
    Wide v;
    int j;

    x[0] = x[1] = x[2] = x[3] = 0;
    for (i = 0; i < 4; ++i) {
        carry = 0;
        for (j = 0; j < 4; ++j) {
            v = (Wide)a->limb[i] * b->limb[j] + x[i+j] + carry;
            x[i+j] = (Word)v;
            carry = (Word)(v >> 64);
        }
        x[i+4] = carry;
    }
#endif
    /* B = 2^64. Fold B^4 = -544 B^3 - 32 modulo p. */
    for (i = 0; i < 8; ++i)
        t[i] = x[i];
    for (i = 7; i >= 4; --i) {
        t[i-4] -= 32 * t[i];
        t[i-1] -= 544 * t[i];
    }
    /* GCC and Clang use arithmetic right shifts for signed coefficients.
       Propagate floor(t[i]/B) even when a folded coefficient is negative. */
    for (i = 0; i < 3; ++i) {
        r->limb[i] = (Word)t[i];
        t[i+1] += t[i] >> 64;
    }
    r->limb[3] = (Word)t[3] & 0x07ffffffffffffffUL;
    return (long)(t[3] >> 59);
}
#else
/* Floor division by 2^bits. On implementations without arithmetic
   right shifts, unsigned addition of 2^63 maps every long to n+2^63. */
static long floor_shift(long n, int bits)
{
#if (-1L >> 1) == -1L
    return n >> bits;
#else
    Word biased;

    biased = (Word)n + (1UL << 63);
    return (long)(biased >> bits) - (long)(1UL << (63 - bits));
#endif
}

#define DIGIT 0x3fffffffUL
#define LOW_FACTOR 524288L

static void split(const Felt *a, Word x[9])
{
    x[0] = a->limb[0] & DIGIT;
    x[1] = (a->limb[0] >> 30) & DIGIT;
    x[2] = ((a->limb[0] >> 60) | (a->limb[1] << 4)) & DIGIT;
    x[3] = (a->limb[1] >> 26) & DIGIT;
    x[4] = ((a->limb[1] >> 56) | (a->limb[2] << 8)) & DIGIT;
    x[5] = (a->limb[2] >> 22) & DIGIT;
    x[6] = ((a->limb[2] >> 52) | (a->limb[3] << 12)) & DIGIT;
    x[7] = (a->limb[3] >> 18) & DIGIT;
    x[8] = a->limb[3] >> 48;
}

/* For B = 2^30, B^9 = -34 B^7 - 2^19 modulo p. This lets the
   kernel collect all products before propagating any carries. */
static long product(Felt *r, const Felt *a, const Felt *b)
{
    Word x[9], y[9];
    long t[17];
    int i, j;

    /* Each column has at most eight full products of 30-bit digits.
       The middle column has seven plus two whose top operand is at
       most 2048. Thus every partial sum fits in long. */
    split(a, x);
    if (a == b) {
        /* The 36 off-diagonal terms each occur twice. */
        t[0] = (long)(x[0]*x[0]);
        t[1] = (long)(2*(x[0]*x[1]));
        t[2] = (long)(2*(x[0]*x[2]) + x[1]*x[1]);
        t[3] = (long)(2*(x[0]*x[3] + x[1]*x[2]));
        t[4] = (long)(2*(x[0]*x[4] + x[1]*x[3]) + x[2]*x[2]);
        t[5] = (long)(2*(x[0]*x[5] + x[1]*x[4] + x[2]*x[3]));
        t[6] = (long)(2*(x[0]*x[6] + x[1]*x[5] + x[2]*x[4]) + x[3]*x[3]);
        t[7] = (long)(2*(x[0]*x[7] + x[1]*x[6] + x[2]*x[5] + x[3]*x[4]));
        t[8] = (long)(2*(x[0]*x[8] + x[1]*x[7] + x[2]*x[6] + x[3]*x[5])
                      + x[4]*x[4]);
        t[9] = (long)(2*(x[1]*x[8] + x[2]*x[7] + x[3]*x[6] + x[4]*x[5]));
        t[10] = (long)(2*(x[2]*x[8] + x[3]*x[7] + x[4]*x[6]) + x[5]*x[5]);
        t[11] = (long)(2*(x[3]*x[8] + x[4]*x[7] + x[5]*x[6]));
        t[12] = (long)(2*(x[4]*x[8] + x[5]*x[7]) + x[6]*x[6]);
        t[13] = (long)(2*(x[5]*x[8] + x[6]*x[7]));
        t[14] = (long)(2*(x[6]*x[8]) + x[7]*x[7]);
        t[15] = (long)(2*(x[7]*x[8]));
        t[16] = (long)(x[8]*x[8]);
    } else {
        split(b, y);
        for (i = 0; i < 17; ++i)
            t[i] = 0;
        for (i = 0; i < 9; ++i)
            for (j = 0; j < 9; ++j)
                t[i+j] += (long)(x[i] * y[j]);
    }
    /* Split each high column independently. Traversing downward keeps
       the incoming carry out of the next shift. Each carry is < 2^33
       and its destination has already been masked, except for t[16].
       Only the last pass needs to produce normalized digits. */
    for (i = 15; i >= 7; --i) {
        t[i+1] += t[i] >> 30;
        t[i] &= DIGIT;
    }
    /* t[16] < 2^23. The bounds in tests/field.py give |t[i]| < 2^42
       before each fold for i >= 10. Thus the low corrections are below
       2^61. Columns 3..6 start below 7*2^60 and receive < 2^55. */
    for (i = 16; i >= 10; --i) {
        t[i-9] -= LOW_FACTOR * t[i];
        t[i-2] -= 34 * t[i];
    }
    /* t[9] may need 47 magnitude bits. Split its low correction
       across two columns. With q=floor(t[9]/2^11), the correction
       equals (t[9] mod 2^11)*2^19 + q*B even for negative t[9]. */
    t[1] -= floor_shift(t[9], 11);
    t[7] -= 34 * t[9];
    t[0] -= LOW_FACTOR * (long)((Word)t[9] & 2047UL);

    for (i = 0; i < 8; ++i) {
        t[i+1] += floor_shift(t[i], 30);
        x[i] = (Word)t[i] & DIGIT;
    }
    x[8] = (Word)t[8] & 2047;
    r->limb[0] = x[0] | (x[1] << 30) | (x[2] << 60);
    r->limb[1] = (x[2] >> 4) | (x[3] << 26) | (x[4] << 56);
    r->limb[2] = (x[4] >> 8) | (x[5] << 22) | (x[6] << 52);
    r->limb[3] = (x[6] >> 12) | (x[7] << 18) | (x[8] << 48);
    /* The interval check also bounds this quotient by 2^36. */
    return floor_shift(t[8], 11);
}

#endif

#ifdef CVM_USE_INT128
/* Two RC128 operands need only four word products. For B = 2^64,
   the two carries added to the last column are at most B-2 and
   B-1. Even with (B-1)^2 that column fits in Wide. Only five bits
   of the answer can lie above bit 250. Read both inputs first. */
static long mul_pair(Felt *r, const Felt *a, const Felt *b)
{
    Wide lo, u, v, top;

    lo = (Wide)a->limb[0]*b->limb[0];
    u = (Wide)a->limb[1]*b->limb[0] + (lo >> 64);
    v = (Wide)a->limb[0]*b->limb[1] + (Word)u;
    top = (Wide)a->limb[1]*b->limb[1] + (u >> 64) + (v >> 64);
    r->limb[0] = (Word)lo;
    r->limb[1] = (Word)v;
    r->limb[2] = (Word)top;
    r->limb[3] = (Word)(top >> 64) & 0x07ffffffffffffffUL;
    return (long)(top >> 123);
}

/* One full field operand and one word. If b < 2^54 then
   b*p/2^251 <= (2^54-1)*(1+17/2^59+1/2^251) < 2^54.
   For wider factors fold the single excess word first, as in product.
   A carry below HIGH gives |544*carry| < 2^69. */
static long mul_factor(Felt *r, const Felt *a, Word b)
{
    Wide v;
    __int128_t t;
    Word carry;
    int i;

    carry = 0;
    for (i = 0; i < 4; ++i) {
        v = (Wide)a->limb[i]*b + carry;
        r->limb[i] = (Word)v;
        carry = (Word)(v >> 64);
    }
    if (b < (1UL << 54) || !carry) {
        carry = (carry << 5) | (r->limb[3] >> 59);
        r->limb[3] &= 0x07ffffffffffffffUL;
        return (long)carry;
    }
    t = (__int128_t)r->limb[0] - 32*(__int128_t)carry;
    r->limb[0] = (Word)t;
    t = (t >> 64) + r->limb[1];
    r->limb[1] = (Word)t;
    t = (t >> 64) + r->limb[2];
    r->limb[2] = (Word)t;
    t = (t >> 64) + r->limb[3] - 544*(__int128_t)carry;
    r->limb[3] = (Word)t & 0x07ffffffffffffffUL;
    return (long)(t >> 59);
}
#else
/* b fits 32 bits. Propagate one carry through eight small products.
   The top overflow and the five high bits of limb 3 are the quotient
   by 2^251, handled by the same final correction as a full product. */
static long mul_small(Felt *r, const Felt *a, Word b)
{
    Word carry, lo, hi;
    int i;

    carry = 0;
    for (i = 0; i < 4; ++i) {
        lo = (a->limb[i] & MASK)*b + carry;
        hi = (a->limb[i] >> 32)*b + (lo >> 32);
        r->limb[i] = (lo & MASK) | (hi << 32);
        carry = hi >> 32;
    }
    carry = (carry << 5) | (r->limb[3] >> 59);
    r->limb[3] &= 0x07ffffffffffffffUL;
    return (long)carry;
}

/* A 192-bit value times a word fits in 256 bits. Carry three exact
   word products into the next limb, then fold only the top five bits. */
static long mul_short(Felt *r, const Felt *a, Word b)
{
    Word carry;
    int i;
    Felt t;

    carry = 0;
    for (i = 0; i < 3; ++i) {
        mul_word(&t, a->limb[i], b);
        r->limb[i] = t.limb[0] + carry;
        carry = t.limb[1] + (r->limb[i] < carry);
    }
    r->limb[3] = carry & 0x07ffffffffffffffUL;
    return (long)(carry >> 59);
}

#endif

void felt_mul(Felt *r, const Felt *a, const Felt *b)
{
    long q;
    Word high_a, high_b, factor;
    const Felt *x;

    high_a = a->limb[1] | a->limb[2] | a->limb[3];
    high_b = b->limb[1] | b->limb[2] | b->limb[3];
#ifdef CVM_USE_INT128
    /* Also handles two words. The upper column is at most
     * (2^64-1)^2 + 2^64-2, so the product fits three words and
     * cannot require a reduction. Load both operands before writing. */
    if ((!high_a && !(b->limb[2] | b->limb[3])) ||
        (!high_b && !(a->limb[2] | a->limb[3]))) {
        Wide lo, hi;
        lo = (Wide)a->limb[0] * b->limb[0];
        hi = high_a ? (Wide)a->limb[1] * b->limb[0] :
                      (Wide)a->limb[0] * b->limb[1];
        hi += lo >> 64;
        r->limb[0] = (Word)lo;
        r->limb[1] = (Word)hi;
        r->limb[2] = (Word)(hi >> 64);
        r->limb[3] = 0;
        return;
    }
#endif
    if (high_a && high_b) {
#ifdef CVM_USE_INT128
        if (!(a->limb[2] | a->limb[3] | b->limb[2] | b->limb[3])) {
            q = mul_pair(r, a, b);
            if (!q) return;
        } else
#endif
            q = product(r, a, b);
    } else if (!high_a && !high_b) {
        mul_word(r, a->limb[0], b->limb[0]);
        return;
    } else {
        x = high_a ? a : b;
        factor = high_a ? b->limb[0] : a->limb[0];
        if (factor < 2) {
            *r = factor ? *x : zero;
            return;
        }
#ifdef CVM_USE_INT128
        q = mul_factor(r, x, factor);
#else
        if (factor <= MASK)
            q = mul_small(r, x, factor);
        else if (!x->limb[3])
            q = mul_short(r, x, factor);
        else
            q = product(r, a, b);
#endif
        if (!q)
            return;
    }
    /* The folded value is r + q*2^251. With |q| < 2^54 the correction
       |q|*(17*2^192+1) is below p, so one final adjustment suffices. */
    r->limb[3] -= (Word)(17 * q);
    if (q < 0)
        inc(r, (Word)-q);
    else
        dec(r, (Word)q);
    if (r->limb[3] >> 63)
        add_p(r);
    else if (!valid(r))
        sub_p(r);
}

static int is_one(const Felt *a)
{
    return a->limb[0] == 1 && !(a->limb[1] | a->limb[2] | a->limb[3]);
}

static int compare(const Felt *a, const Felt *b)
{
    int i;

    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i])
            return a->limb[i] > b->limb[i] ? 1 : -1;
    return 0;
}

/* Field division on public data (variable time). Batch Bernstein-Yang
   divsteps: the low w bits of f and g determine the next w choices. A
   2x2 integer matrix divided by 2^w then updates the full GCD operands
   and both field coefficients. The signed accumulator holds two radix
   digits plus headroom. The top digit is signed, without a mask. */
#ifdef CVM_USE_INT128
typedef __int128_t DivAcc;
#define DIV_BITS 62
#define DIV_TOP 4
#define DIV_CARRY(x) ((x) >> DIV_BITS)
#else
typedef long DivAcc;
#define DIV_BITS 30
#define DIV_TOP 8
#define DIV_CARRY(x) floor_shift(x, DIV_BITS)
#endif
#define DIV_MASK ((1UL << DIV_BITS)-1)
#define P_MID (17L << (192 % DIV_BITS))
#define P_TOP (1L << (251 % DIV_BITS))
typedef struct { long v[DIV_TOP+1]; } DivDigits;

static void div_expand(DivDigits *d, const Felt *u)
{
#ifdef CVM_USE_INT128
    d->v[0] = u->limb[0] & DIV_MASK;
    d->v[1] = ((u->limb[0] >> 62) | (u->limb[1] << 2)) & DIV_MASK;
    d->v[2] = ((u->limb[1] >> 60) | (u->limb[2] << 4)) & DIV_MASK;
    d->v[3] = ((u->limb[2] >> 58) | (u->limb[3] << 6)) & DIV_MASK;
    d->v[4] = u->limb[3] >> 56;
#else
    Word w[9];
    int i;

    split(u, w);
    for (i = 0; i <= DIV_TOP; ++i)
        d->v[i] = (long)w[i];
#endif
}

/* Normalize the two possibly negative digits left by div_row. The value
   is in (-p,p), so a single addition suffices after packing mod 2^256. */
static void div_finish(Felt *r, const DivDigits *d)
{
    Word x[DIV_TOP+1];
    long v;
    int i;

    v = 0;
    for (i = 0; i < DIV_TOP; ++i) {
        v += d->v[i];
        x[i] = (Word)v & DIV_MASK;
        v = -(long)(v < 0);
    }
    x[DIV_TOP] = (Word)(v + d->v[DIV_TOP]);
#ifdef CVM_USE_INT128
    r->limb[0] = x[0] | (x[1] << 62);
    r->limb[1] = (x[1] >> 2) | (x[2] << 60);
    r->limb[2] = (x[2] >> 4) | (x[3] << 58);
    r->limb[3] = (x[3] >> 6) | (x[4] << 56);
#else
    r->limb[0] = x[0] | (x[1] << 30) | (x[2] << 60);
    r->limb[1] = (x[2] >> 4) | (x[3] << 26) | (x[4] << 56);
    r->limb[2] = (x[4] >> 8) | (x[5] << 22) | (x[6] << 52);
    r->limb[3] = (x[6] >> 12) | (x[7] << 18) | (x[8] << 48);
#endif
    if (r->limb[3] >> 63)
        add_p(r);
}

/* B = 2^w. Compute (a*x + b*y + k*p)/B. GCD rows divide exactly.
   For field rows p = 1 mod B, hence k = -(a*x+b*y) mod B. Since
   |a|+|b| <= B, field inputs in (-p,p) give a result in (-p,2p).
   Subtract p if the top digit reaches P_TOP. Even a value just below p
   then stays in (-p,p). Defer the two low borrows to the next row.
   All input digits have magnitude < B and P_MID,P_TOP < B/2. Thus
   every accumulator is bounded by B^2 + B^2/2 + 2B < 2B^2, within
   63 (or 127) value bits. Writing z one digit behind allows z == y. */
static void div_row(DivDigits *z, const DivDigits *x, const DivDigits *y,
                    long a, long b, int field)
{
    DivAcc t;
    long k;
    int i;

    t = (DivAcc)x->v[0]*a + (DivAcc)y->v[0]*b;
    k = field ? (long)(-(Word)t & DIV_MASK) : 0;
    t += k;
    for (i = 1; i <= DIV_TOP; ++i) {
        t = DIV_CARRY(t) + (DivAcc)x->v[i]*a + (DivAcc)y->v[i]*b;
        if (i == 192/DIV_BITS)
            t += (DivAcc)k*P_MID;
        if (i == DIV_TOP)
            t += (DivAcc)k*P_TOP;
        z->v[i-1] = (long)((Word)t & DIV_MASK);
    }
    z->v[DIV_TOP] = (long)DIV_CARRY(t);
    if (field && z->v[DIV_TOP] >= P_TOP) {
        --z->v[0];
        z->v[192/DIV_BITS] -= P_MID;
        z->v[DIV_TOP] -= P_TOP;
    }
}

/* Nonzero argument. The fallback requires only ANSI C. */
static int trailing(Word z)
{
#if defined(__GNUC__)
    return __builtin_ctzl(z);
#else
    int s;

    s = 0;
    while (!(z & 1)) {
        ++s;
        z >>= 1;
    }
    return s;
#endif
}

#if defined(CVM_USE_INT128) && !defined(CVM_SCALAR_DIVSTEPS)
#include "div_rows.h"
#endif

/* One divstep on odd f: if g is odd and delta > 0, replace
   (delta,f,g) by (-delta,g,-f). Next, in all cases, increment delta
   and replace g by (g + (g mod 2)*f)/2. After j steps each matrix
   row has absolute sum <= 2^j, by doubling or adding the two rows.
   Only residues mod 2^n matter in f,g. Matrix entries are exact. */
static int divsteps(int delta, DivDigits *u, DivDigits *v,
                    DivDigits *x, DivDigits *y)
{
    int n, s;
    Word f, g, z;
    long a, b, c, d, t, k;
    DivDigits out;
#if defined(CVM_USE_INT128) && !defined(CVM_SCALAR_DIVSTEPS)
    const DivRow *p;
    int row;
#endif

    n = DIV_BITS;
    f = (Word)u->v[0];
    g = (Word)v->v[0];
    a = d = 1;
    b = c = 0;
#if defined(CVM_USE_INT128) && !defined(CVM_SCALAR_DIVSTEPS)
    /* Precompute the existing divstep schedule, six bits at a time.
       These lookups depend on public VM inputs. Multiplying both low
       operands by an odd unit preserves each parity decision. For odd
       f, (f*f-1)^2 is zero mod 64, so that unit can be f*(2-f*f).
       Thus (1,g/f) selects the same matrix. Delta at or below 1-s
       cannot trigger a swap in s steps. At or above s, it stays
       positive until the first swap and then stays nonpositive for
       every remaining decision. Only its table index is clamped.

       Each row's absolute sum is at most 2^s. Composition after j
       steps therefore costs at most 2^(j+s) <= 2^62 in signed long,
       including each partial product. The Word operands merely track
       the low bits, losing exactly s bits of precision per batch. */
    for (; n > 0; n -= s) {
        if (n >= 6) {
            s = 6;
            row = delta < -5 ? 0 : delta > 6 ? 11 : delta + 5;
            p = &div_rows6[row][g*f*(2-f*f) & 63];
        } else {
            s = 2;              /* 62 = 10*6 + 2 */
            row = delta < -1 ? 0 : delta > 2 ? 3 : delta + 1;
            p = &div_rows2[row][g*f & 3];
        }
        z = f;
        f = (p->a*z + p->b*g) >> s;
        g = (p->c*z + p->d*g) >> s;
        t = a;
        k = b;
        a = p->a*t + p->b*c;
        b = p->a*k + p->b*d;
        c = p->c*t + p->d*c;
        d = p->c*k + p->d*d;
        delta = p->sign*delta + p->bias;
    }
#else
    for (;;) {
        /* Apply all pending halvings, including a zero low digit. */
        s = trailing(g | (1UL << n));
        g >>= s;
        a *= 1L << s;
        b *= 1L << s;
        delta += s;
        n -= s;
        if (!n)
            break;
        if (delta > 0) {
            delta = -delta;
            z = f; f = g; g = -z;
            t = a; a = c; c = -t;
            t = b; b = d; d = -t;
        }
        /* No further swap for at least 1-delta steps. Their additions
           equal k*f, with 0 <= k < 2^s and g+k*f divisible by 2^s.
           Since f is odd, (f*f-1)^2 = 0 mod 64, so f*(f*f-2)
           is -1/f mod 64. This gives up to six steps at once. */
        s = n < 6 ? n : 6;
        if (s > 1-delta)
            s = 1-delta;
        k = (long)(g*f*(f*f-2) & ((1UL << s)-1));
        g += (Word)k*f;
        c += k*a;
        d += k*b;
    }
#endif

    div_row(&out, u, v, a, b, 0);
    div_row(v, u, v, c, d, 0);
    *u = out;
    div_row(&out, x, y, a, b, 1);
    div_row(y, x, y, c, d, 1);
    *x = out;
    return delta;
}

/* Exact power-of-two divisors need no GCD. For B = 2^s <= 2^64,
   p = 1 mod B and 0 <= k = -a mod B < B. Thus a + k*p is a
   multiple of B below B*p. Its two high words fit in Wide. */
static void div_pow2(Felt *r, const Felt *a, int bits)
{
#ifdef CVM_USE_INT128
    Wide top;
    Word k, x, y, z;
    int s;

    *r = *a;
    while (bits) {
        s = bits < 64 ? bits : 64;
        k = -r->limb[0] & (~0UL >> (64-s));
        top = (Wide)r->limb[0] + k; x = (Word)top;
        top = (Wide)r->limb[1] + (top >> 64); y = (Word)top;
        top = (Wide)r->limb[2] + (top >> 64); z = (Word)top;
        top = (Wide)r->limb[3] + (Wide)k*HIGH + (top >> 64);
        if (s == 64) {
            r->limb[0] = y;
            r->limb[1] = z;
            r->limb[2] = (Word)top;
        } else {
            r->limb[0] = (x >> s) | (y << (64-s));
            r->limb[1] = (y >> s) | (z << (64-s));
            r->limb[2] = (z >> s) | ((Word)top << (64-s));
        }
        r->limb[3] = (Word)(top >> s);
        bits -= s;
    }
#else
    /* Without Wide, work with s <= 4 so a + k*p fits in 256 bits. */
    int i, s;
    Word k;

    *r = *a;
    while (bits) {
        s = bits < 4 ? bits : 4;
        k = -r->limb[0] & ((1UL << s)-1);
        inc(r, k);
        r->limb[3] += k*HIGH;
        for (i = 0; i < 3; ++i)
            r->limb[i] = (r->limb[i] >> s) | (r->limb[i+1] << (64-s));
        r->limb[3] >>= s;
        bits -= s;
    }
#endif
}

/* Maintain b*x = a*u and b*y = a*v modulo p, starting at (u,v) =
   (p,b). Divsteps preserve gcd(u,v) = 1, so at v = 0, u = +/-1. */
int felt_div(Felt *r, const Felt *a, const Felt *b)
{
    DivDigits u, v, x, y;
    Word nonzero;
    int i, j, delta;

    if (!(b->limb[0] | b->limb[1] | b->limb[2] | b->limb[3]))
        return 0;
    /* Preserve rejection of 0/0. Exact small integer quotients also
       satisfy the field equation, avoiding a binary division. */
    if (!(a->limb[0] | a->limb[1] | a->limb[2] | a->limb[3])) {
        *r = zero;
        return 1;
    }
    if (!(a->limb[1] | a->limb[2] | a->limb[3] |
          b->limb[1] | b->limb[2] | b->limb[3]) &&
        a->limb[0] % b->limb[0] == 0) {
        r->limb[0] = a->limb[0] / b->limb[0];
        r->limb[1] = r->limb[2] = r->limb[3] = 0;
        return 1;
    }
    for (i = 0; i < 3 && !b->limb[i]; ++i)
        ;
    if (!(b->limb[i] & (b->limb[i]-1))) {
        for (j = i+1; j < 4 && !b->limb[j]; ++j)
            ;
        if (j == 4) {
            div_pow2(r, a, 64*i + trailing(b->limb[i]));
            return 1;
        }
    }
    div_expand(&u, &modulus);
    div_expand(&v, b);
    div_expand(&x, &zero);
    div_expand(&y, a);
    delta = 1;
    do {
        delta = divsteps(delta, &u, &v, &x, &y);
        nonzero = 0;
        for (i = 0; i <= DIV_TOP; ++i)
            nonzero |= (Word)v.v[i];
    } while (nonzero);
    div_finish(r, &x);
    if (u.v[DIV_TOP] < 0)
        felt_neg(r, r);
    return 1;
}

static void power(Felt *r, const Felt *a, unsigned long n)
{
    static const Felt one = {{1, 0, 0, 0}};
    Felt x;

    x = *a;
    *r = one;
    while (n) {
        if (n & 1)
            felt_mul(r, r, &x);
        n >>= 1;
        if (n)
            felt_mul(&x, &x, &x);
    }
}

/* Tonelli-Shanks with cached squarings. CairoVM.Builtin.Ecdsa.indexOfOne
   checks t, t^2, t^4, ... in order. Retain every sixteenth value to
   reduce the final scan to one interval. All scratch space is local. */
static int tonelli(Felt *y, const Felt *a)
{
    enum { STRIDE = 16 };
    static const Felt three = {{3, 0, 0, 0}};
    const unsigned long odd = (1UL << 59) + 17;
    Felt saved[192/STRIDE], z[192], b;
    int m, i, j;

    power(&b, a, (odd-1)/2);
    felt_mul(y, &b, a);
    felt_mul(saved, y, &b);
    if (is_one(saved))
        return 1;
    b = *saved;
    for (i = 1; i < 192/STRIDE; ++i) {
        for (j = 0; j < STRIDE; ++j)
            felt_mul(&b, &b, &b);
        saved[i] = b;
    }
    m = 192;
    while (!is_one(saved)) {
        /* saved[j] = t^(2^(j*STRIDE)) while j*STRIDE < m. Once a
           power equals one, all following powers equal one as well. */
        j = (m-1)/STRIDE;
        while (j && is_one(saved+j))
            --j;
        b = saved[j];
        for (i = j*STRIDE+1; i < m; ++i) {
            felt_mul(&b, &b, &b);
            if (is_one(&b))
                break;
        }
        if (i >= m)
            return 0;
        /* Compute z[j] = (3^odd)^(2^j) only on the first successful
           search. The decreasing bound m never returns to 192. */
        if (m == 192) {
            power(z, &three, odd);
            for (j = 1; j < 192; ++j)
                felt_mul(z+j, z+j-1, z+j-1);
        }
        /* For c = z[192-m], Lean takes b = c^(2^(m-i-1)) and
           c' = b^2. Apply t' = t*c' at every remaining checkpoint. */
        felt_mul(y, y, z+(191-i));
        for (j = 0; j*STRIDE < i; ++j)
            felt_mul(saved+j, saved+j, z+(192-i+j*STRIDE));
        m = i;
    }
    return 1;
}

/* Follow Ecdsa.root? by checking the result and taking the lower root. */
int felt_sqrt(Felt *out, const Felt *value)
{
    Felt y, t;

    y = zero;
    if (compare(value, &zero)) {
        if (!tonelli(&y, value))
            return 0;
        felt_mul(&t, &y, &y);
        if (compare(&t, value))
            return 0;
        felt_neg(&t, &y);
        if (compare(&t, &y) < 0)
            y = t;
    }
    *out = y;
    return 1;
}

static int parse_decimal(Felt *v, const char *s, int n)
{
    int i, width;
    Word d, c, lo, hi;

    /* The first chunk has at most 19 digits, which fit in one word.
       Thereafter 10^9 is small enough for each half-word product. */
    width = n <= 19 ? n : 10 + (n-1)%9;
    c = 0;
    for (i = 0; i < width; ++i) {
        d = (Word)(*s++ - '0');
        if (d > 9) return 0;
        c = c*10 + d;
    }
    v->limb[0] = c;
    for (n -= width; n > 0; n -= 9) {
        c = 0;
        for (i = 0; i < 9; ++i) {
            d = (Word)(*s++ - '0');
            if (d > 9) return 0;
            c = c*10 + d;
        }
        for (i = 0; i < 4; ++i) {
            lo = (v->limb[i] & MASK)*1000000000UL + c;
            hi = (v->limb[i] >> 32)*1000000000UL + (lo >> 32);
            v->limb[i] = (hi << 32) | (lo & MASK);
            c = hi >> 32;
        }
    }
    return 1;
}

static int hex_digit(unsigned char c)
{
#if UCHAR_MAX == 255 && '0' == 48 && '9' == 57 && \
    'a' == 97 && 'f' == 102 && 'A' == 65 && 'F' == 70
    /* Hex value plus one. All invalid bytes are zero. */
    static const unsigned char digits[256] = {
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        1,2,3,4,5,6,7,8,9,10,0,0,0,0,0,0,
        0,11,12,13,14,15,16,0,0,0,0,0,0,0,0,0,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,11,12,13,14,15,16
    };

    return digits[c] - 1;
#else
    if (c >= '0' && c <= '9') return c-'0';
    if (c >= 'a' && c <= 'f') return c-'a'+10;
    if (c >= 'A' && c <= 'F') return c-'A'+10;
    return -1;
#endif
}

static int parse_hex(Felt *v, const char *s, int n)
{
    int i, j, width, c;
    Word chunk;

    /* The first chunk ends at the highest occupied limb boundary. */
    width = (n-1)%16 + 1;
    for (i = (n-1)/16; i >= 0; --i) {
        chunk = 0;
        for (j = 0; j < width; ++j) {
            c = hex_digit((unsigned char)*s++);
            if (c < 0)
                return 0;
            chunk = (chunk << 4) | (Word)c;
        }
        v->limb[i] = chunk;
        width = 16;
    }
    return 1;
}

int felt_parse(Felt *r, const char *s)
{
    int n, hex, limit;
    Felt v;

    if (!s)
        return 0;
    hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    if (hex)
        s += 2;
    if (!*s)
        return 0;
    while (*s == '0')
        ++s;
    /* A canonical felt has at most 63 significant hexadecimal digits
       or 76 decimal digits. Either bound also ensures a 256-bit fit. */
    limit = hex ? 63 : 76;
    for (n = 0; s[n]; ++n)
        if (n == limit) return 0;
    v = zero;
    if (n && !(hex ? parse_hex(&v, s, n) : parse_decimal(&v, s, n)))
        return 0;
    if (!valid(&v))
        return 0;
    *r = v;
    return 1;
}

void felt_hex(char dest[FELT_HEX_SIZE], const Felt *a)
{
    static const char digits[] = "0123456789abcdef";
    int i, j, start;
    Word x;
    Felt v;

    v = *a;
    *dest++ = '0';
    *dest++ = 'x';
    i = 3;
    while (i && !v.limb[i])
        --i;
    start = i == 3 ? 14 : 15;
    while (start && !(v.limb[i] >> (4*start)))
        --start;
    x = v.limb[i];
    for (j = start; j >= 0; --j)
        *dest++ = digits[(x >> (4*j)) & 15];
    while (i) {
        x = v.limb[--i];
        for (j = 15; j >= 0; --j)
            *dest++ = digits[(x >> (4*j)) & 15];
    }
    *dest = '\0';
}
