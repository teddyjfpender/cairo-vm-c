/* Public VM operations on the curve of CairoVM.Builtin.Pedersen.
   (X,Y,Z) represents (X/Z^2,Y/Z^3). Z=0 denotes infinity. */
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "curve.h"
#include "pedersen.h"
#include "curve_constants.h"
/* The mixed additions consume register results from the preceding digit. */
#define CVM_ADX_REG_INPUTS
#include "xyzz.h"
#include "signature.h"
#include "stark_scalar.h"

typedef CvmPoint Point;

static const Felt zero = {{0, 0, 0, 0}};
static const Felt one = {{1, 0, 0, 0}};

static int is_zero(const Felt *a)
{
    return !(a->limb[0] | a->limb[1] | a->limb[2] | a->limb[3]);
}

static int is_one(const Felt *a)
{
    return a->limb[0] == 1 && !(a->limb[1] | a->limb[2] | a->limb[3]);
}

void cvm_curve_square(Felt *out, const Felt *x)
{
    Felt a;

    felt_mul(&a, x, x);
    felt_add(&a, &a, &one);
    felt_mul(&a, &a, x);
    felt_add(out, &a, &beta);
}

static int on_curve(const Felt in[2])
{
    Felt a, b;

    cvm_curve_square(&a, in);
    felt_mul(&b, in+1, in+1);
    felt_sub(&a, &a, &b);
    return is_zero(&a);
}

int cvm_on_curve(const Felt xy[2])
{
    return felt_valid(xy) && felt_valid(xy+1) && on_curve(xy);
}

static void load(Point *p, const Felt in[2])
{
    p->x = in[0];
    p->y = in[1];
    p->z = one;
}

static int affine(const Point *p, Felt *x, Felt *y)
{
    Felt iz, iz2;

    if (!y) {
        felt_mul(&iz2, &p->z, &p->z);
        return felt_div(x, &p->x, &iz2);
    }
    if (!felt_div(&iz, &one, &p->z))
        return 0;
    felt_mul(&iz2, &iz, &iz);
    felt_mul(x, &p->x, &iz2);
    felt_mul(&iz2, &iz2, &iz);
    felt_mul(y, &p->y, &iz2);
    return 1;
}

static void twice_z(Point *p, const Felt *z2)
{
    Felt s, m, t, y2;

    if (is_zero(&p->z))
        return;
    /* s = 4*x*y^2, m = 3*x^2 + z^4. */
    felt_mul(&y2, &p->y, &p->y);
    felt_mul(&s, &p->x, &y2);
    felt_add(&s, &s, &s);
    felt_add(&s, &s, &s);
    felt_mul(&t, &p->x, &p->x);
    felt_add(&m, &t, &t);
    felt_add(&m, &m, &t);
    if (z2)
        felt_mul(&t, z2, z2);
    else {
        felt_mul(&t, &p->z, &p->z);
        felt_mul(&t, &t, &t);
    }
    felt_add(&m, &m, &t);
    /* (m^2 - 2*s, m*(s - x') - 8*y^4, 2*y*z). */
    felt_mul(&p->z, &p->y, &p->z);
    felt_add(&p->z, &p->z, &p->z);
    felt_mul(&p->x, &m, &m);
    felt_add(&t, &s, &s);
    felt_sub(&p->x, &p->x, &t);
    felt_sub(&s, &s, &p->x);
    felt_mul(&p->y, &m, &s);
    felt_mul(&t, &y2, &y2);
    felt_add(&t, &t, &t);
    felt_add(&t, &t, &t);
    felt_add(&t, &t, &t);
    felt_sub(&p->y, &p->y, &t);
}

static void twice(Point *p)
{
    twice_z(p, NULL);
}

/* EC_OP supplies checked[0] = p.z^2 and receives checked[1] = q.z^2.
   It compares affine x even on zero bits. Other callers pass NULL and
   use the total group law. */
static int accumulate(Point *p, const Point *q, Felt checked[2], int bit)
{
    Felt zz1, zz2, u1, u2, h, s1, s2, d, hh, hhh, v, t;
    int mixed;

    if (is_zero(&p->z) || is_zero(&q->z)) {
        if (checked)
            return 0;
        if (is_zero(&p->z))
            *p = *q;
        return 1;
    }
    mixed = is_one(&q->z);
    if (checked)
        zz1 = checked[0];
    else
        felt_mul(&zz1, &p->z, &p->z);
    felt_mul(&u2, &q->x, &zz1);
    if (mixed) {
        u1 = p->x;
        if (checked)
            checked[1] = one;
    } else {
        felt_mul(&zz2, &q->z, &q->z);
        if (checked)
            checked[1] = zz2;
        felt_mul(&u1, &p->x, &zz2);
    }
    felt_sub(&h, &u2, &u1);
    if (checked && is_zero(&h))
        return 0;
    if (!bit)
        return 1;
    felt_mul(&s2, &q->y, &zz1);
    felt_mul(&s2, &s2, &p->z);
    if (mixed)
        s1 = p->y;
    else {
        felt_mul(&s1, &p->y, &zz2);
        felt_mul(&s1, &s1, &q->z);
    }
    felt_sub(&d, &s2, &s1);
    if (is_zero(&h)) {
        if (is_zero(&d))
            twice(p);
        else
            p->z = zero;
        return 1;
    }
    /* Common denominator z' = z1*z2*h. */
    felt_mul(&hh, &h, &h);
    felt_mul(&hhh, &hh, &h);
    felt_mul(&v, &u1, &hh);
    felt_mul(&p->x, &d, &d);
    felt_sub(&p->x, &p->x, &hhh);
    felt_add(&t, &v, &v);
    felt_sub(&p->x, &p->x, &t);
    felt_sub(&t, &v, &p->x);
    felt_mul(&p->y, &d, &t);
    felt_mul(&t, &s1, &hhh);
    felt_sub(&p->y, &p->y, &t);
    felt_mul(&p->z, &p->z, &h);
    if (!mixed)
        felt_mul(&p->z, &p->z, &q->z);
    return 1;
}

static int bit(const Felt *a, int i)
{
    return (int)((a->limb[i / 64] >> (i % 64)) & 1);
}

int cvm_ec_op(Felt out[2], const Felt in[5])
{
    Point p, q;
    Felt z2[2];
    int i, n, add;

    for (i = 0; i < 5; ++i)
        if (!felt_valid(in + i))
            return 0;
    if (!on_curve(in) || !on_curve(in + 2))
        return 0;
    load(&p, in);
    load(&q, in + 2);
    n = 252;
    while (n && !bit(&in[4], n - 1))
        --n;
    /* p starts in affine form. Its denominator changes only on set
       bits. The square used to check q is also needed by doubling. */
    z2[0] = one;
    for (i = 0; i < n; ++i) {
        add = bit(&in[4], i);
        if (!accumulate(&p, &q, z2, add))
            return 0;
        if (i + 1 < n) {
            if (add)
                felt_mul(z2, &p.z, &p.z);
            twice_z(&q, z2+1);
        }
    }
    return affine(&p, out, out + 1);
}

static void add_base(Point *sum, int index)
{
    Point q;

    load(&q, bases[index]);
    accumulate(sum, &q, NULL, 1);
}

int cvm_pedersen(Felt *out, const Felt in[2])
{
    Point sum;
    int i;

    if (!felt_valid(in) || !felt_valid(in + 1))
        return 0;
    /* Joint Horner evaluation of four scalars. Their respective bits
       come from the low 248 and high 4 bits of each input. */
    sum.z = zero;
    for (i = 247; i >= 0; --i) {
        twice(&sum);
        if (bit(in, i))
            add_base(&sum, 1);
        if (bit(in + 1, i))
            add_base(&sum, 3);
        if (i < 4) {
            if (bit(in, i + 248))
                add_base(&sum, 2);
            if (bit(in + 1, i + 248))
                add_base(&sum, 4);
        }
    }
    add_base(&sum, 0);
    if (!affine(&sum, out, 0))
        *out = zero;
    return 1;
}

/* Table size versus throughput. Split only the low 248 bits into
   windows. The remaining four bits select a different base. */
#ifndef CVM_PEDERSEN_BITS
#define CVM_PEDERSEN_BITS 11
#endif
#if CVM_PEDERSEN_BITS < 8 || CVM_PEDERSEN_BITS > 14
#error "CVM_PEDERSEN_BITS must be between 8 and 14"
#endif
#define FULL_ROWS (248 / CVM_PEDERSEN_BITS)
#define RADIX (1 << CVM_PEDERSEN_BITS)
#define ROW_LEN (RADIX / 2)
#define TAIL_LEN (1 << (248 % CVM_PEDERSEN_BITS))

typedef struct { Felt xy[2]; } Entry;

/* Window entries are residues of residue.h in builds with 128-bit products. */
static void entry(Point *q, const Felt xy[2])
{
#ifdef CVM_USE_INT128
    fe_out(&q->x, xy);
    fe_out(&q->y, xy+1);
    q->z = one;
#else
    load(q, xy);
#endif
}

struct CvmPedersenTable {
    Entry low[2][FULL_ROWS*ROW_LEN + TAIL_LEN];
    Point high[9][9], right[9], left[9];
    Felt key;
    Point selected[9];
    int prepared;
};

/* Start with D = P and the first multiple P. In each stage add
   D = m*P to the first m entries, producing exactly the next m.
   The last pair is a doubling. For all other pairs the two x
   coordinates differ. Use the unfilled half of the row as scratch
   to share a single field inversion across the m denominators.
   count is a power of two. After a full row the next base is
   2*count*P = RADIX*P. The tail needs no next base. */
static int prepare_row(Entry *row, int count, Point *base, int advance)
{
    const Fe *d, *a;
    Fe *dst;
    Fe product, inv, slope, tmp;
    int m, i;

    /* Build the row in the representation used by the lookup.
       Every stored coordinate is below 2p. In portable builds all
       the same operations use canonical field elements. */
    fe_in(row[0].xy, &base->x);
    fe_in(row[0].xy+1, &base->y);
    for (m = 1; m < count; m *= 2) {
        d = row[m-1].xy;
        product = fe_one;
        for (i = 0; i < m; ++i) {
            dst = row[m+i].xy;
            if (i == m-1)
                fe_add(dst, d+1, d+1);
            else
                fe_sub(dst, d, row[i].xy, 2);
            dst[1] = product;
            /* Denominators are below 4p, so prefix products remain
               below 1.2p by induction on i (see residue.h). */
            fe_mul(&product, &product, dst);
        }
        /* Fail closed on a zero denominator. In Montgomery form the
           product is R*x, so R^2 / (R*x) directly yields R / x. */
#ifdef CVM_USE_INT128
        fe_unique(&product);
        if (!felt_div(&product, &fe_square_radix, &product))
            return 0;
#else
        if (!felt_div(&product, &one, &product))
            return 0;
#endif
        while (i > 0) {
            --i;
            a = row[i].xy;
            dst = row[m+i].xy;
            fe_mul(&inv, &product, dst+1);       /* <1.1p */
            fe_mul(&product, &product, dst);    /* <1.2p */
            if (i == m-1) {
                fe_sqr(&tmp, d);
                fe_add(&slope, &tmp, &tmp);
                fe_add(&slope, &slope, &tmp);
                fe_add(&slope, &slope, &fe_one);
            } else
                fe_sub(&slope, d+1, a+1, 2);
            /* The numerator is below 4.4p and the inverse below
               1.1p, so the slope is below 1.2p. */
            fe_mul(&slope, &slope, &inv);
            fe_sqr(dst, &slope);
            fe_sub(dst, dst, d, 2);
            fe_sub(dst, dst, a, 2);             /* <5.1p */
            fe_tidy(dst);
            fe_sub(&tmp, a, dst, 2);
            fe_mul(dst+1, &slope, &tmp);
            fe_sub(dst+1, dst+1, a+1, 2);       /* <3.2p */
            fe_tidy(dst+1);
        }
    }
    if (advance) {
        entry(base, row[count-1].xy);
        twice(base);
        if (!affine(base, &base->x, &base->y))
            return 0;
        base->z = one;
    }
    return 1;
}

/* For canonical inputs the upper four-bit scalars are in 0..8.
   Fold both into the shift point, once. */
CVM_COLD
static void shift_points(CvmPedersenTable *table)
{
    Point base, p, q, r;
    int j, i;

    load(&base, bases[0]);
    load(&q, bases[2]);
    load(&r, bases[4]);
    p.x = p.y = p.z = zero;
    for (i = 0; i <= 8; ++i) {
        table->left[i] = p;
        accumulate(&p, &q, NULL, 1);
    }
    p.x = p.y = p.z = zero;
    for (i = 0; i <= 8; ++i) {
        table->right[i] = p;
        accumulate(&p, &r, NULL, 1);
    }
    for (i = 0; i <= 8; ++i) {
        p = base;
        for (j = 0; j <= 8; ++j) {
            table->high[i][j] = p;
            accumulate(&p, &r, NULL, 1);
        }
        accumulate(&base, &q, NULL, 1);
    }
}

CvmPedersenTable *cvm_pedersen_table_new(void)
{
    CvmPedersenTable *table;
    Point base;
    int j, i;

    table = malloc(sizeof *table);
    if (!table)
        return NULL;
    table->prepared = 0;
    for (j = 0; j < 2; ++j) {
        load(&base, bases[2*j + 1]);
        for (i = 0; i < FULL_ROWS; ++i)
            if (!prepare_row(table->low[j] + i*ROW_LEN, ROW_LEN, &base, 1))
                goto failed;
        if (!prepare_row(table->low[j] + FULL_ROWS*ROW_LEN,
                         TAIL_LEN, &base, 0))
            goto failed;
    }
    shift_points(table);
    return table;
failed:
    free(table);
    return NULL;
}

void cvm_pedersen_table_free(CvmPedersenTable *table)
{
    free(table);
}

static int digit(const Felt *x, int start)
{
    int index, shift;
    unsigned long d;

    index = start / 64;
    shift = start % 64;
    d = x->limb[index] >> shift;
    if (shift + CVM_PEDERSEN_BITS > 64 && index < 3)
        d |= x->limb[index+1] << (64-shift);
    return (int)(d & (RADIX-1));
}

/* Signed radix digits cut the fixed-base table roughly in half.
   Each original digit plus the incoming carry equals its signed
   digit plus RADIX times its outgoing carry. Thus the final carry
   belongs to the base for bit FULL_ROWS*BITS, even when that bit
   is 248. It must never spill into the independent high base. */
static void add_windows(Point *p, const Felt *x, int side,
                        const CvmPedersenTable *table)
{
    Point q;
    int i, d, carry;

    carry = 0;
    for (i = 0; i < FULL_ROWS; ++i) {
        d = digit(x, i*CVM_PEDERSEN_BITS) + carry;
        carry = d > ROW_LEN;
        if (carry)
            d = RADIX - d;
        if (d) {
            entry(&q, table->low[side][i*ROW_LEN + d-1].xy);
            if (carry)
                felt_neg(&q.y, &q.y);
            accumulate(p, &q, NULL, 1);
        }
    }
    d = (digit(x,FULL_ROWS*CVM_PEDERSEN_BITS) & (TAIL_LEN-1)) + carry;
    if (d) {
        entry(&q, table->low[side][FULL_ROWS*ROW_LEN + d-1].xy);
        accumulate(p, &q, NULL, 1);
    }
}

#ifdef CVM_USE_INT128
/* The same sums as add_windows with residue arithmetic. Return 0 on a
   shared x, where the caller starts again with the complete formulas. */
static int windows(Xyzz *p, const Felt *x, int side,
                   const CvmPedersenTable *table, int finite)
{
    static const Fe none = {{0, 0, 0, 0}};
    const Entry *e;
    Affine q;
    Fe neg;
    Word mask;
    int offsets[FULL_ROWS+1], i, d, carry, count, j;

    /* Decode first so independent table reads can overlap the point
       additions. Each nonzero digit contributes one signed, one-based
       entry index. The tail includes any carry from the last full row.
       Only public inputs index this immutable table. */
    count = 0;
    carry = 0;
    for (i = 0; i <= FULL_ROWS; ++i) {
        d = digit(x, i*CVM_PEDERSEN_BITS);
        if (i == FULL_ROWS)
            d &= TAIL_LEN-1;
        d += carry;
        carry = i < FULL_ROWS && d > ROW_LEN;
        /* A carry selects RADIX-d. With 8..14 bits and d <= RADIX
           both alternatives and the difference fit in int. */
        d += carry*(RADIX-2*d);
        if (!d)
            continue;
        d += i*ROW_LEN;
        offsets[count++] = carry ? -d : d;
#if defined(__GNUC__)
        __builtin_prefetch(table->low[side]+(d-1));
#endif
    }
    for (i = 0; i < count; ++i) {
        d = offsets[i];
        carry = d < 0;
        if (carry)
            d = -d;
        e = table->low[side]+(d-1);
        q.x = e->xy[0];
        q.y = e->xy[1];
        /* The sign of an independent public digit is unpredictable.
           Select y or 2p-y limbwise. Both operands are below 2p
           because a finite table entry has nonzero y. */
        mask = 0UL - (Word)carry;
        fe_sub(&neg, &none, &q.y, 2);
        for (j = 0; j < 4; ++j)
            q.y.limb[j] ^= mask & (q.y.limb[j] ^ neg.limb[j]);
        /* A right component with high digit zero starts at infinity.
           Its first nonzero signed digit supplies the entire point. */
        if (!finite) {
            xyzz_start(p, &q);
            finite = 1;
            continue;
        }
        if (!xyzz_add_local(p, &q, NULL)) return 0;
    }
    return finite;
}

static int to_residues(Xyzz *r, const Point *p)
{
    Fe z;

    if (is_zero(&p->z))
        return 0;
    fe_in(&r->x, &p->x);
    fe_in(&r->y, &p->y);
    fe_in(&z, &p->z);
    fe_sqr(&r->zz, &z);
    fe_mul(&r->zzz, &r->zz, &z);
    return 1;
}

static void from_residues(Point *r, Jacobian *p)
{
    fe_tidy(&p->y);
    fe_out(&r->x, &p->x);
    fe_out(&r->y, &p->y);
    fe_out(&r->z, &p->z);
}
#endif

/* Export a Jacobian representative with Z' = Z^2. Its numerators
 * need one more factor of Z^2 and Z^3 respectively. */
static void xyzz_point(Point *r, const Xyzz *p)
{
    Fe x, y;

    fe_mul(&x, &p->x, &p->zz);
    fe_mul(&y, &p->y, &p->zzz);
    fe_out(&r->x, &x);
    fe_out(&r->y, &y);
    fe_out(&r->z, &p->zz);
}

void cvm_pedersen_part(CvmPoint *p, const Felt *x, int side,
                       const CvmPedersenTable *table)
{
    int high;
#ifdef CVM_USE_INT128
    Xyzz fast;
#endif

    if (!side && table->prepared && !memcmp(x, &table->key, sizeof *x)) {
        *p = table->selected[0];
        return;
    }
    high = (int)(x->limb[3] >> 56);
    *p = side ? table->right[high] : table->high[high][0];
#ifdef CVM_USE_INT128
    /* The component cache stores ordinary coordinates. Convert once
       per miss, with the complete formulas below for shared x or a
       zero component. No partially updated point reaches the cache. */
    if (windows(&fast, x, side, table, to_residues(&fast, p))) {
        xyzz_point(p, &fast);
        return;
    }
#endif
    add_windows(p, x, side, table);
}

/* Cache points use ordinary coordinates. Compute only X/Z^2. Each
 * Montgomery multiply or square introduces R^-1, so the columns below
 * track powers of R without converting six coordinates up front. The
 * common R^-9 cancels in the quotient. In portable builds R means one.
 * Infinity, doubling and cancellation use the complete group law. */
static int combine_x(Felt *out, const Point *a, const Point *b)
{
    Fe aa, bb, u, v, h, d, hh, x, z;

    if (is_zero(&a->z) || is_zero(&b->z)) return 0;
    fe_sqr(&aa,&a->z);                  /* R^-1, <1.04 */
    fe_sqr(&bb,&b->z);
    fe_mul(&u,&a->x,&bb);               /* R^-2, <1.04 */
    fe_mul(&v,&b->x,&aa);
    fe_sub(&h,&v,&u,2);                 /* R^-2, <3.04 */
    if (fe_zero(&h)) return 0;
    fe_add(&v,&v,&u);                   /* U1+U2, <2.08 */
    fe_mul(&u,&a->y,&bb);
    fe_mul(&u,&u,&b->z);                /* R^-3, <1.04 */
    fe_mul(&d,&b->y,&aa);
    fe_mul(&d,&d,&a->z);
    fe_sub(&d,&d,&u,2);                 /* R^-3, <3.04 */
    fe_sqr(&hh,&h);                     /* R^-5, <1.3 */
    fe_mul(&v,&v,&hh);                  /* R^-8, <1.09 */
    fe_sqr(&x,&d);                      /* R^-7, <1.3 */
    fe_mul(&z,&aa,&bb);
    fe_mul(&z,&z,&hh);                  /* R^-9, <1.05 */
#ifdef CVM_USE_INT128
    fe_out(&x,&x);                      /* R^-8 */
#endif
    fe_sub(&x,&x,&v,2);                 /* R^-8, <3 */
#ifdef CVM_USE_INT128
    fe_out(&x,&x);                      /* R^-9 */
#endif
    fe_unique(&z);
    return felt_div(out,&x,&z);
}

void cvm_pedersen_combine(Felt *out, const CvmPoint *a, const CvmPoint *b)
{
    Point p;

    if (combine_x(out,a,b)) return;
    p = *a;
    accumulate(&p, b, NULL, 1);
    if (!affine(&p, out, NULL))
        *out = zero;
}

/* A class may have a public, fixed storage selector. Precompute its
   contribution with each possible high digit of the right operand.
   A different selector always takes the general path. */
CVM_COLD
CvmPedersenTable *cvm_pedersen_table_for_prefix(const Felt *left)
{
    CvmPedersenTable *table;
    int i;

    if (!left || !felt_valid(left))
        return NULL;
    table = cvm_pedersen_table_new();
    if (!table)
        return NULL;
    table->key = *left;
    cvm_pedersen_part(table->selected, left, 0, table);
    for (i = 1; i <= 8; ++i) {
        table->selected[i] = table->selected[0];
        accumulate(table->selected+i, table->right+i, NULL, 1);
    }
    table->prepared = 1;
    return table;
}

/* Return 2 only when both projective coordinates are available to
 * the batch normalizer. Otherwise return the usual scalar verdict. */
static int pair_x(Felt *out, const Felt in[2], const CvmPedersenTable *table,
                  PedersenPrefix *prefix, Fe *denominator)
{
    Point p, q;
    int high, delta, side, hit;
#ifdef CVM_USE_INT128
    Xyzz fast;
#else
    (void)denominator;
#endif

    if (!table)
        return cvm_pedersen(out, in);
    if (!felt_valid(in) || !felt_valid(in+1))
        return 0;
    side = hit = 0;
    if (table->prepared && !memcmp(in, &table->key, sizeof *in)) {
        p = table->selected[in[1].limb[3] >> 56];
    } else {
        /* A storage lookup often repeats its left operand. A hash chain
         * can instead keep the right operand fixed. A repeated uncached
         * operand changes only which side we compute FIRST. Reuse needs
         * the entire saved key on the very same side. */
        if (prefix && prefix->valid) {
            side = prefix->side;
            hit = !memcmp(in+side, &prefix->key, sizeof *in);
            if (!hit)
                side = !side && !memcmp(in+1, &prefix->previous, sizeof *in);
        }
        high = (int)(in[1-side].limb[3] >> 56);
        if (hit) {
            p = prefix->partial;
            delta = high - prefix->high;
            if (delta) {
                q = (side ? table->left : table->right)[delta > 0 ? delta : -delta];
                if (delta < 0)
                    felt_neg(&q.y, &q.y);
                accumulate(&p, &q, NULL, 1);
            }
            prefix->previous = in[1-side];
        } else {
            p = table->high[in[0].limb[3] >> 56][in[1].limb[3] >> 56];
#ifdef CVM_USE_INT128
            if (!to_residues(&fast, &p) || !windows(&fast, in+side, side, table, 1))
                return cvm_pedersen(out, in);
            if (prefix)
                xyzz_point(&p, &fast);
#else
            add_windows(&p, in+side, side, table);
#endif
            if (prefix) {
                prefix->partial = p;
                prefix->key = in[side];
                prefix->previous = in[1-side];
                prefix->side = side;
                prefix->high = high;
                prefix->valid = 1;
            }
#ifdef CVM_USE_INT128
            goto finish;
#endif
        }
    }
#ifdef CVM_USE_INT128
    if (!to_residues(&fast, &p))
        return cvm_pedersen(out, in);
finish:
    if (!windows(&fast, in+(1-side), 1-side, table, 1))
        return cvm_pedersen(out, in);
    if (denominator) {
        *out = fast.x;
        *denominator = fast.zz;
        return 2;
    }
    /* Both residues are below 2p. The common Montgomery factor
       cancels in the quotient, so only canonicalization is needed. */
    fe_unique(&fast.x);
    fe_unique(&fast.zz);
    if (!felt_div(out, &fast.x, &fast.zz))
        *out = zero;
#else
    add_windows(&p, in+(1-side), 1-side, table);
    if (!affine(&p, out, NULL))
        *out = zero;
#endif
    return 1;
}

int cvm_pedersen_memo(Felt *out, const Felt in[2],
                      const CvmPedersenTable *table, PedersenPrefix *prefix)
{
    return pair_x(out, in, table, prefix, NULL);
}

#ifdef CVM_USE_INT128
/* Keep up to sixteen X and Z^2 pairs in Montgomery form. The prefix
 * starts below 1.2p and stays below 1.05p. Each reverse product and
 * scaled x is below 1.13p. The caller keeps the prefix private until
 * all outputs are checked, and retries scalar on an exceptional point. */
int cvm_pedersen_group(Felt *out, const Felt *in, size_t n,
                       const CvmPedersenTable *table, PedersenPrefix *prefix)
{
    Fe x[CVM_PED_GROUP], zz[CVM_PED_GROUP], product[CVM_PED_GROUP], inv, t;
    size_t i;
    if (!n || n > CVM_PED_GROUP || !table) return 0;
    for (i = 0; i < n; ++i) {
        if (pair_x(x+i, in+2*i, table, prefix, zz+i) != 2) return 0;
        if (!i) product[i] = zz[i];
        else fe_mul(product+i, product+i-1, zz+i);
    }
    if (!fe_inverse(&inv, product+n-1)) return 0;
    for (i = n-1; i; --i) {
        fe_mul(&t, product+i-1, &inv);
        fe_mul(&inv, &inv, zz+i);
        fe_mul(&t, &t, x+i);
        fe_out(out+i, &t);
    }
    fe_mul(&t, &inv, x);
    fe_out(out, &t);
    return 1;
}
#endif

int cvm_pedersen_many(Felt *out, const Felt *pairs, size_t count,
                      const CvmPedersenTable *table)
{
    size_t i;
#ifdef CVM_USE_INT128
    size_t n;
#endif
    if (!count) return 1;
    if (!out || !pairs || count > (size_t)-1 / sizeof(Felt) / 2) return 0;
    for (i = 0; i < 2*count; ++i)
        if (!felt_valid(pairs+i)) return 0;
    i = 0;
    while (i < count) {
#ifdef CVM_USE_INT128
        n = count-i < CVM_PED_GROUP ? count-i : CVM_PED_GROUP;
        if (table && n > 1 && cvm_pedersen_group(out+i,pairs+2*i,n,table,NULL)) {
            i += n;
            continue;
        }
#endif
        /* The complete scalar law is total on canonical inputs. An in-place
         * compacted result never overwrites any subsequent pair. */
        if (!cvm_pedersen_fast(out+i,pairs+2*i,table)) return 0;
        ++i;
    }
    return 1;
}

int cvm_pedersen_fast(Felt *out, const Felt in[2], const CvmPedersenTable *table)
{
    return cvm_pedersen_memo(out, in, table, NULL);
}

/* Public signature checks. Parameters from CairoVM.Builtin.Ecdsa. */
static const Felt generator[2] = {
    {{0x3d723d8bc943cfcaUL, 0xdeacfd9b0d1819e0UL,
      0x7beced415a40f0c7UL, 0x01ef15c18599971bUL}},
    {{0x2873000c36e8dc1fUL, 0xde53ecd11abe43a3UL,
      0xb7be4801df46ec62UL, 0x005668060aa49730UL}}
};

#ifndef CVM_USE_INT128
static void halve(Felt *x)
{
    int i;

    for (i = 0; i < 3; ++i)
        x->limb[i] = (x->limb[i] >> 1) | (x->limb[i+1] << 63);
    x->limb[3] >>= 1;
}

/* Preserve a*s = u (mod order) while dividing the even integer u. */
static void halve_pair(Felt *u, Felt *a, const Felt *half_order)
{
    while (!(u->limb[0] & 1)) {
        int odd;

        odd = (int)(a->limb[0] & 1);
        halve(u);
        halve(a);
        if (odd)
            felt_add(a, a, half_order);
    }
}

static void scalar_sub(Felt *a, const Felt *b)
{
    if (cmp(a, b) >= 0)
        felt_sub(a, a, b);
    else {
        felt_sub(a, b, a);
        felt_sub(a, &order, a);
    }
}
#endif

static int inverse(Felt *w, const Felt *s)
{
    Felt check;
#ifdef CVM_USE_INT128
    if (is_one(s)) *w = one;
    else scalar_inverse(w, s);
#else
    Felt u, v, x, y, half_order;
    int d;

    u = *s;
    v = order;
    x = one;
    y = zero;
    half_order = order;
    halve(&half_order);
    felt_add(&half_order, &half_order, &one);
    while (!is_one(&u) && !is_one(&v)) {
        halve_pair(&u, &x, &half_order);
        halve_pair(&v, &y, &half_order);
        d = cmp(&u, &v);
        if (d == 0)
            break;
        if (d > 0) {
            felt_sub(&u, &u, &v);
            scalar_sub(&x, &y);
        } else {
            felt_sub(&v, &v, &u);
            scalar_sub(&y, &x);
        }
    }
    *w = is_one(&u) ? x : y;
#endif
    scalar_mul(&check, w, s);
    return is_one(&check);
}

/* Signed binary digits of the public verification scalar. Three times
   k fits in 254 bits as k < order < 2^252. 3k and k have the same
   parity, so the difference of their bits at i+1, weighted by 2^i,
   gives k exactly. Runs of ones then need only two additions. */
static void triple(Felt *r, const Felt *k)
{
    Word x, y, t, c;
    int i;

    c = 0;
    for (i = 0; i < 4; ++i) {
        x = k->limb[i];
        y = x + x;
        t = y + x;
        r->limb[i] = t + c;
        c = (x >> 63) + (t < y) + (r->limb[i] < t);
    }
}

/* rows[i][d-1] is d*2^(8i)G. Sum only nonzero digits, without
   changing the verifier's final sum, difference or infinity checks.
   A shared x declines to the complete scalar walk. */
static int generator_term(Point *out, const Felt *k,
                          const Affine (*rows)[CVM_SIGN_MULTIPLES])
{
    Xyzz p;
    const Affine *q;
    int i, d, finite;

    finite = 0;
    for (i = 0; i < 252; i += CVM_SIGN_WIDTH) {
        d = (int)((k->limb[i/64] >> (i%64)) & CVM_SIGN_MULTIPLES);
        if (!d) continue;
        q = rows[i/CVM_SIGN_WIDTH]+d-1;
        if (!finite) {
            xyzz_start(&p, q);
            finite = 1;
        } else if (!xyzz_add(&p, q, NULL)) return 0;
    }
    if (!finite) return 0;
    xyzz_point(out, &p);
    return 1;
}

#ifdef CVM_USE_INT128
/* Odd entries 3Q, 5Q and 7Q cost one shared inversion. Table i
 * comes from twice table floor(i/2), then +Q for odd i or -Q
 * for even i. A shared x declines to the complete signed walk. */
static int window_term(Point *out, const Point *base, const Felt *k)
{
    signed char digits[253] = {0};
    Affine odd[4], add;
    Jacobian row[4], p;
    Fe h, prefix[3];
    int top, i, d;

    top = scalar_digits(digits, k);
    if (top < 0) return 0;
    fe_in(&odd[0].x, &base->x);
    fe_in(&odd[0].y, &base->y);
    jacobian(row, odd);
    for (i = 1; i < 4; ++i) {
        if (i < 3) {
            row[i] = row[i/2];
            jacobian_twice(row+i);
            if (i == 2) row[3] = row[2]; /* Share 6Q for 5Q and 7Q. */
        }
        add = odd[0];
        if (!(i & 1)) fe_sub(&add.y, &zero, &add.y, 2);
        gap(&h, row+i, &add);
        if (fe_zero(&h)) return 0;
        join(row+i, &add, &h);
    }
    if (!jacobian_normalize(odd+1, row+1, prefix, 3)) return 0;
    jacobian(&p, odd + digits[top]/2);
    while (--top >= 0) {
        jacobian_twice(&p);
        d = digits[top];
        if (!d) continue;
        add = odd[abs(d)/2];
        if (d < 0) fe_sub(&add.y, &zero, &add.y, 2);
        gap(&h, &p, &add);
        if (fe_zero(&h)) return 0;
        join(&p, &add, &h);
    }
    from_residues(out, &p);
    return 1;
}
#endif

static void term(Point *out, const Point *base, const Felt *n, const Felt *w,
                 const Affine (*rows)[CVM_SIGN_MULTIPLES])
{
    Felt k, three;
    Point neg;
    int i, d;
#ifdef CVM_USE_INT128
    Affine q[2];
    Jacobian p;
    Fe h;
#endif

    scalar_mul(&k, n, w);
    out->x = out->y = out->z = zero;
    if (is_zero(&k)) return;
    if (rows && generator_term(out, &k, rows)) return;
#ifdef CVM_USE_INT128
    /* Short public scalars do not amortize the table inversion. */
    if (k.limb[3] && window_term(out, base, &k)) return;
#endif
    triple(&three, &k);
    neg = *base;
    felt_neg(&neg.y, &neg.y);
    for (i = 253; i > 1 && !bit(&three, i); --i)
        ;
    /* The leading nonzero digit is +1. Both bases are affine here.
       EC_OP's per-bit rejection policy does not apply to ECDSA. */
#ifdef CVM_USE_INT128
    fe_in(&q[0].x, &base->x);
    fe_in(&q[0].y, &base->y);
    q[1].x = q[0].x;
    fe_in(&q[1].y, &neg.y);
    jacobian(&p, q);
    while (--i > 0) {
        jacobian_twice(&p);
        d = bit(&three, i) - bit(&k, i);
        if (!d) continue;
        gap(&h, &p, q);
        if (fe_zero(&h)) {
            /* Finish the current and remaining additions using the
               complete group law, including infinity. */
            from_residues(out, &p);
            accumulate(out, d < 0 ? &neg : base, NULL, 1);
            goto complete;
        }
        join(&p, &q[d < 0], &h);
    }
    from_residues(out, &p);
    return;
complete:
#else
    *out = *base;
#endif
    while (--i > 0) {
        twice(out);
        d = bit(&three, i) - bit(&k, i);
        if (d) accumulate(out, d < 0 ? &neg : base, NULL, 1);
    }
}

static int x_matches(const Point *p, const Felt *r)
{
    Felt t;

    felt_mul(&t, &p->z, &p->z);
    felt_mul(&t, &t, r);
    return cmp(&p->x, &t) == 0;
}

int cvm_ecdsa(const Felt *key, const Felt *msg, const Felt *r, const Felt *s)
{
    Felt a, y;

    if (!cvm_signature_inputs(key, msg, r, s)) return 0;
    cvm_curve_square(&a, key);
    if (!felt_sqrt(&y, &a)) return 0;
    return cvm_ecdsa_lifted(key, &y, msg, r, s, NULL);
}

int cvm_ecdsa_lifted(const Felt *x, const Felt *y, const Felt *msg,
                     const Felt *r, const Felt *s,
                     const Affine (*rows)[CVM_SIGN_MULTIPLES])
{
    Point pub, g, a, b, sum;
    Felt w;

    /* Neither zero nor a noncanonical s may reach the binary inverse. */
    if (!cvm_signature_inputs(x, msg, r, s) || !inverse(&w, s)
        || is_zero(&w) || (w.limb[3] >> 59)) return 0;
    pub.x = *x;
    pub.y = *y;
    pub.z = one;
    load(&g, generator);
    term(&a, &g, msg, &w, rows);
    term(&b, &pub, r, &w, NULL);
    sum = a;
    accumulate(&sum, &b, NULL, 1);
    /* The Lean verifier checks the sum before the difference and rejects
       an infinite result on either branch that it actually evaluates. */
    if (is_zero(&sum.z))
        return 0;
    if (x_matches(&sum, r))
        return 1;
    felt_neg(&b.y, &b.y);
    accumulate(&a, &b, NULL, 1);
    return !is_zero(&a.z) && x_matches(&a, r);
}
