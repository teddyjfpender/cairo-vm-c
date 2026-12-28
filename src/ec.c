/* Precomputed EC_OP and square roots. The computations and their limits
 * follow Perseverance's STARK_CURVE_CONTRACT.md. The bounds in comments
 * are those of residue.h, where <k means below k*p. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "ec.h"
#include "extra.h"
/* Keep consecutive ADX operations in the dense EC_OP loop local. */
#define CVM_ADX_REG_INPUTS
#define CVM_LEND
#include "residue.h"
#include "xyzz.h"
#include "curve_constants.h"
#include "signature.h"

#define STEPS 252
#define WIDTH CVM_SIGN_WIDTH
#define WINDOWS ((STEPS+WIDTH-1)/WIDTH)
#define MULTIPLES CVM_SIGN_MULTIPLES

/* p-1 = 2^192 * ODD. Recover two base-256 digits together. */
#define ODD ((1UL << 59) + 17)
#define DIGITS 24
#define SLOTS (1UL << 16)

/* Tables hold residues in the form of the build that made them. A process
 * may load two builds of this file. Each ignores tables of the other form. */
#define FORM (fe_one.limb[0])
/* Distinguish this table's root index and window filters from
 * earlier layouts, including when two builds share a process. */
#define CURVE_FORM (FORM ^ 0x0810UL)
#define FILTER_BITS 2048

struct CvmCurveTable {
    Word form;
    unsigned char full[256][16], last[256][16];
    Affine multiple[WINDOWS][MULTIPLES];/* (k+1) 2^(8i) G */
    Fe inverse[DIGITS][256];            /* g^(-d 256^i), g = 3^ODD */
    Fe low[256], high[128];             /* g^(d 2^176) and g^(d 2^184) */
    unsigned short log[SLOTS];          /* one plus a 15-bit digit */
    Word possible[WINDOWS][FILTER_BITS/64];
};

typedef struct {
    Felt base[2];
    int used, recent;
} Owner;

/* Fingerprints count the uses of bases without a table. A collision can
 * only build a table early. Four ways per set bound the work of any
 * sequence of inputs. Each signature brings new points, so a worker can
 * come to write to every set: 16 KiB. */
#define SETS 256
#define WAYS 4
#define USES 3
typedef struct { Word tag; unsigned uses; } Seen;

/* A 3-bit row uses A, 2A, 4A and the NEXT power, 8A. Keep the
 * highest three bits in the existing binary walk. The derived table
 * fits in temporary storage used when building a new owner's powers. */
#define TRIPLES ((STEPS-1)/3)
#define TRIPLE_BATCH 4
#define BASE_FORM (FORM ^ 0x0300UL)
typedef struct {
    Affine row[TRIPLES][7];
    unsigned char check[8][6];
} Triples;

struct CvmBases {
    Word form;
    Owner *owner;
    Affine *power;                      /* count rows of STEPS */
    size_t count, hand, hits, built;
    const Affine *active, *candidate;
    int consecutive, ready;
    unsigned char next[SETS];           /* 0: seen[n] is not yet written */
    Seen seen[SETS][WAYS];
    union {
        struct {
            Jacobian walk[STEPS];
            Fe prefix[STEPS];
        } setup;
        Triples triples;
    } scratch;
};

static const Felt gx = {{
    0x3d723d8bc943cfcaUL, 0xdeacfd9b0d1819e0UL,
    0x7beced415a40f0c7UL, 0x01ef15c18599971bUL
}};
static const Felt gy = {{
    0x2873000c36e8dc1fUL, 0xde53ecd11abe43a3UL,
    0xb7be4801df46ec62UL, 0x005668060aa49730UL
}};

static int same(const Felt *a, const Felt *b)
{
    return !((a->limb[0] ^ b->limb[0]) | (a->limb[1] ^ b->limb[1]) |
             (a->limb[2] ^ b->limb[2]) | (a->limb[3] ^ b->limb[3]));
}

CVM_COLD
static int powers(Affine out[STEPS], const Affine *q, Jacobian *walk, Fe *prefix)
{
    int i;

    jacobian(walk, q);
    for (i = 1; i < STEPS; ++i) {
        walk[i] = walk[i-1];
        jacobian_twice(walk+i);
    }
    return jacobian_normalize(out, walk, prefix, STEPS);
}

static int log2_slot(const Fe *a)
{
    Word low;

    /* A root and its negative have opposite parity and the same
     * even representative. p = 1 mod 2^64. */
    low = a->limb[0];
    if (low & 1) low = 1-low;
    return (int)((low * 0x9e3779b97f4a7c15UL) >> 48);
}

CVM_COLD
static int roots(CvmCurveTable *t)
{
    static const Felt three = {{3, 0, 0, 0}};
    Fe b, g, step;
    int i, j, slot;

    fe_in(&b, &three);
    g = fe_one;
    for (i = 59; i >= 0; --i) {
        fe_sqr(&g, &g);
        if ((ODD >> i) & 1) fe_mul(&g, &g, &b);
    }
    if (!fe_inverse(&step, &g)) return 0;
    for (i = 0; i < DIGITS; ++i) {
        t->inverse[i][0] = fe_one;
        for (j = 1; j < 256; ++j)
            fe_mul(&t->inverse[i][j], &t->inverse[i][j-1], &step);
        fe_mul(&step, &t->inverse[i][255], &step);
    }
    /* Every 65536th root is +/- low[d % 256] * high[d / 256]
     * for exactly one d in [0,32768). Index one of each pair and
     * reconstruct both signs at lookup rather than storing 2 MiB. */
    for (i = 0; i < 176; ++i) fe_sqr(&g, &g);
    b = fe_one;
    for (i = 0; i < 32768; ++i) {
        if (i < 256) t->low[i] = b;
        if (!(i & 255)) t->high[i >> 8] = b;
        fe_unique(&b);
        slot = log2_slot(&b);
        while (t->log[slot]) slot = (slot+1) % SLOTS;
        t->log[slot] = (unsigned short)(i+1);
        fe_mul(&b, &b, &g);
    }
    fe_add(&b, &b, &fe_one);
    return fe_zero(&b);                 /* g^(2^15) = -1 */
}

/* At bit b, S + low B and b B have equal x exactly when S is
 * (b-low) B or -(b+low) B. A match of either x in either sign
 * declines to the reference. Test each magnitude once and leave
 * d itself to the join. At most 1 + 7*2 candidates and a zero
 * terminator fit. A short last byte ends at the highest set bit. */
CVM_COLD
static void comparisons(unsigned char *list, int d, int limit)
{
    unsigned char seen[256] = {0};
    int b, low;

    seen[d] = 1;
    for (b = 1; b <= limit; b *= 2) {
        low = d & (b-1);
        if (!seen[b-low]) {
            *list++ = (unsigned char)(b-low);
            seen[b-low] = 1;
        }
        if (!seen[b+low]) {
            *list++ = (unsigned char)(b+low);
            seen[b+low] = 1;
        }
    }
    *list = 0;
}

CVM_COLD
static int windows(CvmCurveTable *t, const Affine *power,
                   Jacobian *row, Fe *prefix)
{
    const Affine *q;
    Fe h;
    int i, j, k, b;
    Word low, slot;

    for (i = 0; i < 256; ++i) {
        comparisons(t->full[i], i, 255);
        comparisons(t->last[i], i, i);
    }
    for (i = 0; i < STEPS; i += WIDTH) {
        /* Build the upper half from each new power of two. Only
         * the low nibble is reachable in the last generator row. */
        b = 1;
        for (j = 0; j < WIDTH && i+j < STEPS; ++j) {
            q = power+i+j;
            jacobian(row+b-1, q);
            for (k = 1; k < b; ++k) {
                row[b+k-1] = row[k-1];
                gap(&h, row+b+k-1, q);
                if (fe_zero(&h)) return 0;
                join(row+b+k-1, q, &h);
            }
            b *= 2;
        }
        if (!jacobian_normalize(t->multiple[i/WIDTH], row, prefix, b-1)) return 0;
        /* All x residues are below 2p and the bottom word of p is
         * one. A congruent x can differ by -1, 0 or 1 at the bottom.
         * Only a missing bit can rule out the entire row. */
        for (j = 0; j < b-1; ++j) {
            low = t->multiple[i/WIDTH][j].x.limb[0];
            for (k = 0; k < 3; ++k) {
                slot = (low-1+k) & (FILTER_BITS-1);
                t->possible[i/WIDTH][slot/64] |= 1UL << (slot%64);
            }
        }
    }
    return 1;
}

void cvm_curve_table_free(CvmCurveTable *table)
{
    free(table);
}

CVM_COLD
CvmCurveTable *cvm_curve_table_new(void)
{
    struct {
        Affine power[STEPS];
        Jacobian walk[MULTIPLES];
        Fe prefix[MULTIPLES];
    } *work;
    CvmCurveTable *t;
    Affine g;
    Felt generator[2];
    int ok;

    generator[0] = gx;
    generator[1] = gy;
    if (!cvm_on_curve(generator)) return NULL;
    t = calloc(1, sizeof *t);
    work = malloc(sizeof *work);
    ok = 0;
    if (t && work) {
        fe_in(&g.x, &gx);
        fe_in(&g.y, &gy);
        ok = powers(work->power, &g, work->walk, work->prefix) &&
            windows(t, work->power, work->walk, work->prefix) && roots(t);
    }
    free(work);
    if (ok) {
        t->form = CURVE_FORM;
        return t;
    }
    free(t);
    return NULL;
}

CVM_COLD
CvmBases *cvm_bases_new(size_t count)
{
    CvmBases *b;

    if (!count || count > (size_t)-1/(STEPS*sizeof(Affine))) return NULL;
    /* Most workers meet few bases. Leave the large arrays unwritten, so that
     * their pages cost nothing before they are used. */
    b = malloc(sizeof *b);
    if (!b) return NULL;
    memset(b, 0, offsetof(struct CvmBases, seen));
    b->form = BASE_FORM;
    b->active = b->candidate = NULL;
    b->count = count;
    b->owner = calloc(count, sizeof *b->owner);
    b->power = malloc(count * (STEPS*sizeof(Affine)));
    if (!b->owner || !b->power) {
        cvm_bases_free(b);
        return NULL;
    }
    return b;
}

void cvm_bases_free(CvmBases *b)
{
    if (!b) return;
    free(b->owner);
    free(b->power);
    free(b);
}

void cvm_bases_stats(const CvmBases *b, size_t *hits, size_t *built)
{
    *hits = b->hits;
    *built = b->built;
}

/* Count one use. Return whether the base has now earned a table. */
static int earned(CvmBases *b, const Felt q[2])
{
    Seen *set, *s;
    Word tag;
    int i, n;

    tag = q[0].limb[0] ^ (q[0].limb[1] << 1) ^ (q[1].limb[0] * 0x9e3779b97f4a7c15UL);
    tag *= 0x9e3779b97f4a7c15UL;
    n = (int)(tag >> 56);
    set = b->seen[n];
    if (!b->next[n]) {
        memset(set, 0, sizeof b->seen[n]);
        b->next[n] = 1;
    }
    for (i = 0; i < WAYS; ++i) {
        s = set+i;
        if (!s->uses || s->tag != tag) continue;
        if (++s->uses < USES) return 0;
        s->uses = 0;
        return 1;
    }
    s = set + (b->next[n]-1);
    b->next[n] = (unsigned char)(b->next[n]%WAYS + 1);
    s->tag = tag;
    s->uses = 1;
    return 0;
}

static const Affine *recall(CvmBases *b, const Felt q[2], const Affine *base)
{
    Owner *o;
    Affine *row;
    size_t i;

    for (i = 0; i < b->count && b->owner[i].used; ++i) {
        o = b->owner+i;
        if (same(o->base, q) && same(o->base+1, q+1)) {
            o->recent = 1;
            ++b->hits;
            return b->power + i*STEPS;
        }
    }
    if (!earned(b, q)) return NULL;
    if (i == b->count) {
        while (b->owner[b->hand].recent) {
            b->owner[b->hand].recent = 0;
            b->hand = (b->hand+1) % b->count;
        }
        i = b->hand;
        b->hand = (b->hand+1) % b->count;
    }
    o = b->owner+i;
    row = b->power + i*STEPS;
    /* The scratch area changes role. Forget both associations before
     * writing it, even if powers fails or reuses the very same row. */
    b->active = b->candidate = NULL;
    if (!powers(row, base, b->scratch.setup.walk, b->scratch.setup.prefix))
        return NULL;
    o->base[0] = q[0];
    o->base[1] = q[1];
    o->used = o->recent = 1;
    ++b->built;
    return row;
}

static int digit(const Felt *m, int at, int width)
{
    return (int)((m->limb[at/64] >> (at%64)) & ((1UL << width)-1));
}

/* Both operands are below 2p. Equal residues have integer difference
 * 0 or +/-p, hence low limb difference 0 or +/-1. Use that necessary
 * condition first on comparisons that do not also need the gap. */
static int equal_x(const Fe *x, const Fe *y)
{
    Fe h;

    if (x->limb[0] - y->limb[0] + 1 > 2) return 0;
    fe_sub(&h, x, y, 2);
    return fe_zero(&h);
}

/* Each walk returns 0 as soon as two points share an affine x. The
 * builtin compares them at every bit up to the highest set one, whether
 * or not that bit adds. */
CVM_APART
static int affine_walk(Xyzz *p, const Affine *q, const Felt *m, int i, int steps)
{
    Fe h;

    for (; i < steps; ++i) {
        if (!digit(m, i, 1)) {
            fe_mul(&h, &q[i].x, &p->zz);
            if (equal_x(&h, &p->x)) return 0;
        } else {
            if (!xyzz_add(p, q+i, NULL)) return 0;
        }
    }
    return 1;
}

/* ZZ / ZZZ = 1/Z. The common Montgomery factor cancels in
 * the division, so restore it for subsequent residue operations. */
static int xyzz_inverse(Fe *iz, Xyzz *p)
{
    Felt t;

    fe_unique(&p->zz);
    fe_unique(&p->zzz);
    if (!felt_div(&t, &p->zz, &p->zzz)) return 0;
    fe_in(iz, &t);
    return 1;
}

/* Generator windows can need up to fifteen x comparisons per byte.
 * Normalize the starting x of each window once. For a mixed addition
 * Z_next = Z*h, hence 1/Z = h*(1/Z_next). Save h and the old X only
 * for a nonzero digit. Work backwards from the final division already
 * needed for the output. Clear digits change neither X nor Z.
 *
 * A shared x with the selected multiple must still decline immediately,
 * so no zero denominator enters the walk. Other candidates can wait:
 * until a rejection, these are the same sums as the per-bit walk.
 * Never export a point until every required comparison has passed. */
static int window_walk(Xyzz *p, const CvmCurveTable *t, const Felt *m,
                       int steps, Fe *final_inverse)
{
    struct {
        Fe x, h;
        const unsigned char *check;
        int digit;
    } saved[WINDOWS];
    const unsigned char *check;
    const Affine *row;
    Fe iz, zz, x;
    Word slot;
    int j, i, d, width;

    for (j = 0, i = 0; i < steps; ++j, i += WIDTH) {
        width = steps-i < WIDTH ? steps-i : WIDTH;
        d = digit(m, i, width);
        saved[j].digit = d;
        saved[j].check = width == WIDTH ? t->full[d] : t->last[d];
        if (d) {
            row = t->multiple[j] + d-1;
            saved[j].x = p->x;
            if (!xyzz_add(p, row, &saved[j].h)) return 0;
        }
    }
    if (!xyzz_inverse(final_inverse, p)) return 0;
    iz = *final_inverse;
    /* The last digit contains the top set bit. In particular it is
     * nonzero, so x is defined before the first comparison. */
    x = p->x;
    while (j--) {
        if (saved[j].digit) {
            if (j) {
                fe_mul(&iz, &iz, &saved[j].h); /* <1.2 by induction */
                fe_sqr(&zz, &iz);
                fe_mul(&x, &saved[j].x, &zz);  /* <1.1 */
            } else x = saved[j].x;             /* Z starts at one */
        }
        slot = x.limb[0] & (FILTER_BITS-1);
        if (!(t->possible[j][slot/64] & (1UL << (slot%64)))) continue;
        row = t->multiple[j];
        check = saved[j].check;
        while (*check)
            if (equal_x(&x, &row[*check++ - 1].x)) return 0;
    }
    return 1;
}

/* Clear bits take 11 products in both walks. Distinct denominators
 * still avoid rescaling P on those bits and use more squares. A set
 * bit costs 16 products with shared Z versus 24 with distinct Z. */
static int sparse(const Felt *m, int steps)
{
    int i, ones;

    ones = 0;
    for (i = 0; i < 4; ++i) {
#if defined(__GNUC__) && (defined(__POPCNT__) || (defined(__aarch64__) && defined(__ARM_NEON)))
        ones += __builtin_popcountl(m->limb[i]);
#else
        Word w;

        /* Sum adjacent bits in pairs, nibbles and bytes. Each byte
         * holds at most eight. The high byte of the product sums them
         * all without carries. Avoid a compiler runtime call on CPUs
         * without a population count instruction. */
        w = m->limb[i];
        w -= (w >> 1) & 0x5555555555555555UL;
        w = (w & 0x3333333333333333UL) + ((w >> 2) & 0x3333333333333333UL);
        w = (w + (w >> 4)) & 0x0f0f0f0f0f0f0f0fUL;
        ones += (int)((w * 0x0101010101010101UL) >> 56);
#endif
    }
    return 9*ones < steps;
}

/* Complete up to four triples per long call. For A = 2^(3j) Q,
 * 3A = 2A + A, 5A = 4A + A, 6A = 4A + 2A, 7A = 8A - A.
 * Hence all sixteen slopes share one inversion. Use the still
 * unpublished slots for denominators and numerators. */
CVM_COLD
static int extend_triples(Triples *t, const Affine *q, int first, int end)
{
    static const int left[] = {1, 2, 2, 3};
    static const int right[] = {0, 0, 1, 0};
    static const int index[] = {2, 4, 5, 6};
    Fe prefix[4*TRIPLE_BATCH], all, inv, slope, tmp;
    const Affine *a, *b;
    Affine *r, *out;
    int j, k, n;

    all = fe_one;
    n = 0;
    for (j = first; j < end; ++j) {
        r = t->row[j];
        r[0] = q[3*j];
        r[1] = q[3*j+1];
        r[3] = q[3*j+2];
        for (k = 0; k < 4; ++k) {
            a = q+3*j+left[k];
            b = q+3*j+right[k];
            out = r+index[k];
            fe_sub(&out->x, &a->x, &b->x, 2);  /* <4 */
            if (k == 3) fe_add(&out->y, &a->y, &b->y);
            else fe_sub(&out->y, &a->y, &b->y, 2);
            prefix[n++] = all;
            fe_mul(&all, &all, &out->x);       /* <1.2 by induction */
        }
    }
    if (!fe_inverse(&all, &all)) return 0;
    for (j = end-1; j >= first; --j) {
        for (k = 3; k >= 0; --k) {
            a = q+3*j+left[k];
            b = q+3*j+right[k];
            out = t->row[j]+index[k];
            --n;
            fe_mul(&inv, &all, prefix+n);      /* <1.1 */
            fe_mul(&all, &all, &out->x);       /* <1.2 */
            fe_mul(&slope, &out->y, &inv);     /* <1.14 */
            fe_sqr(&tmp, &slope);
            fe_sub(&tmp, &tmp, &a->x, 2);
            fe_sub(&out->x, &tmp, &b->x, 2);   /* <5.1 */
            fe_tidy(&out->x);
            fe_sub(&tmp, &a->x, &out->x, 2);
            fe_mul(&tmp, &tmp, &slope);
            fe_sub(&out->y, &tmp, &a->y, 2);   /* <3.2 */
            fe_tidy(&out->y);
        }
    }
    return 1;
}

static int cached_walk(Xyzz *p, CvmBases *b, const Affine *q,
                       const Felt *m, int steps)
{
    Triples *t;
    const Affine *row;
    const unsigned char *check;
    Fe h;
    Word word;
    int i, j, d, end, shift;

    if (steps < 192 || sparse(m, steps))
        return affine_walk(p, q, m, 0, steps);
    /* recall already matched both coordinates. An owner row remains
     * immutable until recall invalidates active and candidate together.
     * Require four consecutive long walks before paying for promotion. */
    t = &b->scratch.triples;
    if (q != b->active) {
        if (q != b->candidate) {
            b->candidate = q;
            b->consecutive = 1;
        } else ++b->consecutive;
        if (b->consecutive < 4) return affine_walk(p, q, m, 0, steps);
        b->active = q;
        b->ready = 0;
        for (i = 0; i < 8; ++i) comparisons(t->check[i], i, 7);
    }
    b->candidate = NULL;
    if (b->ready < TRIPLES) {
        end = b->ready + TRIPLE_BATCH;
        if (end > TRIPLES) end = TRIPLES;
        if (!extend_triples(t, q, b->ready, end))
            return affine_walk(p, q, m, 0, steps);
        b->ready = end;
    }
    /* Only full triples use the table. The original walk handles the
     * last partial digit and all rows still waiting to be built. */
    for (j = 0, i = 0; j < b->ready && i+3 <= steps; ++j, i += 3) {
        shift = i%64;
        word = m->limb[i/64] >> shift;
        if (shift > 61) word |= m->limb[i/64+1] << (64-shift);
        d = (int)(word & 7);
        row = t->row[j];
        check = t->check[d];
        while (*check) {
            fe_mul(&h, &row[*check++ - 1].x, &p->zz);
            if (equal_x(&h, &p->x)) return 0;
        }
        if (d) {
            if (!xyzz_add(p, row+d-1, NULL)) return 0;
        }
    }
    return affine_walk(p, q, m, i, steps);
}

static int sparse_walk(Jacobian *p, const Affine *base, const Felt *m, int steps)
{
    Jacobian q;
    Affine scaled;
    Fe h, u;
    int i;

    jacobian(&q, base);
    for (i = 0; i < steps; ++i) {
        if (i) jacobian_twice(&q);
        /* Scale p by z of q. Then q's numerators act as affine ones. */
        fe_mul(&u, &p->x, &q.zz);       /* <1.1 */
        fe_mul(&h, &q.x, &p->zz);       /* <1.1 */
        if (!digit(m, i, 1)) {
            if (equal_x(&h, &u)) return 0;
            continue;
        }
        fe_sub(&h, &h, &u, 2);
        if (fe_zero(&h)) return 0;
        p->x = u;
        fe_mul(&u, &q.zz, &q.z);
        fe_mul(&p->y, &p->y, &u);
        scaled.x = q.x;
        scaled.y = q.y;                 /* <2 after doubling */
        /* Rebuild zz once, from the final z after scaling by q.z. */
        join_xyz(p, &scaled, &h);
        fe_mul(&p->z, &p->z, &q.z);
        fe_sqr(&p->zz, &p->z);
    }
    return 1;
}

/* Both points start each bit with the same denominator Z held in q.
 * On a set bit, compute P+Q and 2Q together. With h=Xq-Xp, u=2Yq,
 * r=Yq-Yp and m=3Xq^2+Z^4, the slopes are r/(Zh) and m/(Zu).
 * Give both answers denominator Z' = Z A, where A = h u. Their slope
 * numerators B = r u and C = m h and the scaled Q = (W,V) then give
 *   Xsum = B^2 - (Xp+Xq) A^2,   Xdouble = C^2 - 2 W,
 *   Ysum = B (W-Xsum) - V,      Ydouble = C (W-Xdouble) - V.
 * No rescaling of Q before doubling. A is nonzero after the x check:
 * no finite point on the Stark curve has Y = 0. */
JACOBIAN_LOCAL int add_double(Jacobian *p, Jacobian *q, Fe *fourth)
{
    Fe h, r, u, m, a, b, c, aa, w, v, t;

    fe_sub(&h, &q->x, &p->x, 2);            /* <4 */
    if (fe_zero(&h)) return 0;
    fe_sub(&r, &q->y, &p->y, 4);            /* <8 */
    fe_add(&u, &q->y, &q->y);               /* <8 */
    fe_sqr_local(&m, &q->x);                /* <1.13 */
    fe_mul_local(&a, &h, &u);               /* <2.01 */
    fe_mul_local(&b, &r, &u);               /* <3.01 */
    fe_add(&t, fourth, &m);
    fe_add(&m, &m, &m);
    fe_add(&m, &m, &t);                     /* <5.7 */
    fe_mul_local(&c, &m, &h);               /* <1.72 */
    fe_sqr_local(&aa, &a);                  /* <1.13 */
    fe_mul_local(&q->z, &q->z, &a);         /* <1.13 */
    fe_mul_local(&v, &q->y, &a);            /* <1.26 */
    fe_add(&t, &q->x, &p->x);
    fe_mul_local(&w, &q->x, &aa);           /* W = Xq A^2 <1.08 */
    fe_mul_local(&t, &t, &aa);              /* <1.15 */
    fe_mul_local(&v, &v, &aa);              /* V = Yq A^3 <1.05 */
    fe_sqr_local(&u, &q->z);                /* <1.05 */
    fe_sqr_local(&p->x, &b);
    fe_sqr_local(&q->x, &c);
    fe_sqr_local(fourth, &u);               /* <1.04 */
    fe_sub(&p->x, &p->x, &t, 2);            /* <3.29 */
    fe_add(&t, &w, &w);
    fe_sub(&q->x, &q->x, &t, 3);            /* <4.10 */
    fe_tidy(&p->x);
    fe_tidy(&q->x);
    fe_sub(&t, &w, &p->x, 2);               /* <3.08 */
    fe_sub(&u, &w, &q->x, 2);               /* <3.08 */
    fe_mul_local(&p->y, &b, &t);            /* <1.30 */
    fe_mul_local(&q->y, &c, &u);            /* <1.17 */
    fe_sub(&p->y, &p->y, &v, 2);            /* <3.30 */
    fe_sub(&q->y, &q->y, &v, 2);            /* <3.17 */
    return 1;
}

static int fresh_walk(Jacobian *p, const Affine *base, const Felt *m, int steps)
{
    Jacobian q;
    Fe h, hh, hhh, r, u, v, fourth;
    int i;

    jacobian(&q, base);
    /* Only q.z and fourth are live denominators. The clear and
     * set bit updates both preserve fourth = q.z^4 below 2.3p. */
    fourth = fe_one;
    for (i = 0; i + 1 < steps; ++i) {
        if (digit(m, i, 1)) {
            if (!add_double(p, &q, &fourth)) return 0;
        } else {
            if (equal_x(&q.x, &p->x)) return 0;
            jacobian_scale_local(&q, p, &fourth);
        }
    }
    /* The last bit is set. Only the sum is needed, and the caller
     * normalizes from its z directly without reading p->zz. */
    fe_sub(&h, &q.x, &p->x, 2);         /* <4 */
    if (fe_zero(&h)) return 0;
    fe_sub(&r, &q.y, &p->y, 4);         /* <8 */
    fe_sqr(&hh, &h);                    /* <1.51 */
    fe_mul(&hhh, &hh, &h);              /* <1.2 */
    fe_mul(&q.x, &q.x, &hh);            /* W <1.1 */
    fe_mul(&q.y, &q.y, &hhh);           /* <1.16 */
    fe_mul(&p->z, &q.z, &h);            /* <1.3 */
    fe_sqr(&u, &r);
    fe_add(&u, &u, &hhh);
    fe_add(&v, &q.x, &q.x);
    fe_sub(&p->x, &u, &v, 3);           /* <7.21 */
    fe_tidy(&p->x);
    fe_sub(&u, &q.x, &p->x, 2);         /* <3.1 */
    fe_mul(&u, &u, &r);                 /* <1.78 */
    fe_sub(&p->y, &u, &q.y, 2);         /* <3.78 */
    return 1;
}

static int on_curve(const Affine *a, const Fe *constant)
{
    Fe t, b;

    fe_sqr(&t, &a->x);
    fe_add(&t, &t, &fe_one);
    fe_mul(&t, &t, &a->x);
    fe_add(&t, &t, constant);
    fe_sqr(&b, &a->y);
    fe_sub(&t, &t, &b, 2);
    return fe_zero(&t);
}

static int bits(const Felt *m)
{
    int n;

#ifdef __GNUC__
    for (n = 3; n >= 0; --n)
        if (m->limb[n]) return 64*(n+1) - __builtin_clzl(m->limb[n]);
    return 0;
#else
    for (n = STEPS; n && !digit(m, n-1, 1); --n)
        ;
    return n;
#endif
}

/* Single affine addition. Preserve EC_OP's x collision check and
 * defer writes until both results are known, as out may alias in. */
static int affine_sum(Felt out[2], const Felt in[5])
{
    Felt x, y, slope, dx;

    felt_sub(&dx, in+2, in);
    felt_sub(&slope, in+3, in+1);
    if (!felt_div(&slope, &slope, &dx)) return 0;
    felt_mul(&x, &slope, &slope);
    felt_sub(&x, &x, in);
    felt_sub(&x, &x, in+2);
    felt_sub(&y, in, &x);
    felt_mul(&y, &y, &slope);
    felt_sub(&y, &y, in+1);
    out[0] = x;
    out[1] = y;
    return 1;
}

static int fast_op(Felt out[2], const Felt in[5], const CvmCurveTable *t, CvmBases *b)
{
    Affine a, q;
    Jacobian p;
    Xyzz chain;
    const Affine *row;
    Fe iz, zz;
    int i, steps, ok;

    for (i = 0; i < 5; ++i)
        if (!felt_valid(in+i)) return 0;
    fe_in(&a.x, in);
    fe_in(&a.y, in+1);
    fe_in(&iz, &beta);
    if (!on_curve(&a, &iz)) return 0;
    steps = bits(in+4);
    /* The generator was checked at construction. Require an exact
     * match of both coordinates before relying on that check. */
    if (t && (!same(in+2, &gx) || !same(in+3, &gy))) t = NULL;
    row = NULL;
    if (!t) {
        fe_in(&q.x, in+2);
        fe_in(&q.y, in+3);
        if (!on_curve(&q, &iz)) return 0;
        /* Keep table admission and hits even when m is 0 or 1. */
        if (b) row = recall(b, in+2, &q);
    }
    if (!steps) {
        memmove(out, in, 2*sizeof *out);
        return 1;
    }
    if (steps == 1) return affine_sum(out, in);
    if (t || row) {
        xyzz_start(&chain, &a);
        if (t) {
            if (!window_walk(&chain, t, in+4, steps, &iz)) return 0;
        } else if (!cached_walk(&chain, b, row, in+4, steps) ||
                   !xyzz_inverse(&iz, &chain)) return 0;
        p.x = chain.x;
        p.y = chain.y;
    } else {
        jacobian(&p, &a);
        if (steps > 8 && sparse(in+4, steps))
            ok = sparse_walk(&p, &q, in+4, steps);
        else
            ok = fresh_walk(&p, &q, in+4, steps);
        if (!ok || !fe_inverse(&iz, &p.z)) return 0;
    }
    fe_sqr(&zz, &iz);
    fe_mul(&p.x, &p.x, &zz);
    fe_mul(&zz, &zz, &iz);
    fe_mul(&p.y, &p.y, &zz);
    fe_out(out, &p.x);
    fe_out(out+1, &p.y);
    return 1;
}

int cvm_ec_op_fast(Felt out[2], const Felt in[5],
                   const CvmCurveTable *table, CvmBases *bases)
{
    if (table && table->form != CURVE_FORM) table = NULL;
    if (bases && bases->form != BASE_FORM) bases = NULL;
    if ((table || bases) && fast_op(out, in, table, bases)) return 1;
    return cvm_ec_op(out, in);
}

/* a^(2^n) in place, for n > 0. One loop keeps the value in registers for all
 * long chains, where a call for each square would store and load it. */
CVM_ONE CVM_APART
static void squares(Fe *a, int n)
{
    do fe_sqr_local(a, a); while (--n);
}

/* Recover a 16-bit digit. Only slot numbers are cached. Compare
 * the entire reconstructed root even when the initial slot agrees. */
static int logarithm(const CvmCurveTable *t, Fe *v)
{
    int slot, d;
    Fe root;

    fe_unique(v);
    for (slot = log2_slot(v); t->log[slot]; slot = (slot+1) % SLOTS) {
        d = t->log[slot]-1;
        fe_mul(&root, &t->low[d & 255], &t->high[d >> 8]);
        fe_unique(&root);
        if (same(v, &root)) return d;
        fe_add(&root, &root, v);
        if (fe_zero(&root)) return d+32768;
    }
    return -1;
}

/* Write x^ODD = g^e. x is a square exactly when e is even, and then its
 * root is x^((ODD+1)/2) g^(-e/2). Find e from its lowest digit up. The
 * power 256^(22-j) of x^ODD, cleared of bytes below j, is a 65536th
 * root of one with index e_j + 256 e_(j+1). This halves the number of
 * stages and reduces the maximum number of byte corrections from 276
 * to 132. Return 1 for a verified result, 0 for
 * a nonresidue outside FieldSqrt, or -1 to decline. */
static int fast_root(Felt *out, const Felt *value, const CvmCurveTable *t,
                     int field_hint)
{
    /* 3^(-(ODD-1)/2) mod p, ordinary representation. */
    static const Felt correction = {{
        0x757f50af91d85ac0UL, 0x16d421b3911564b3UL,
        0x775b22cd56b0fb4aUL, 0x0365b26a8dc150acUL
    }};
    Fe x, b, y, v, power[DIGITS/2];
    Felt r, n;
    int e[DIGITS], i, j, d;

    fe_in(&x, value);
    /* (ODD-1)/2 = 2^58 + 8. */
    b = x;
    squares(&b, 3);
    v = b;
    squares(&b, 55);
    fe_mul(&b, &b, &v);
    fe_mul(&y, &x, &b);
    fe_mul(&v, &y, &b);
    power[DIGITS/2-1] = v;
    for (j = DIGITS/2-1; j > 0; --j) {
        squares(&v, 16);
        power[j-1] = v;
    }
    for (j = 0; j < DIGITS; j += 2) {
        v = power[j/2];
        d = logarithm(t, &v);
        if (d < 0) return -1;
        if (!field_hint && !j && (d & 1)) return 0;
        e[j] = d & 255;
        e[j+1] = d >> 8;
        /* Apply each recovered byte to every later power now.
         * For target byte i the exponent was shifted by DIGITS-2-i
         * bytes. Thus k contributes row DIGITS-2-i+k, in 0..DIGITS-3.
         * Each power receives the same factors in ascending order.
         * The products in the inner loop have independent destinations. */
        if (e[j]) {
            for (i = j+2; i < DIGITS; i += 2)
                fe_mul_local(power+i/2, power+i/2, &t->inverse[DIGITS-2-i+j][e[j]]);
        }
        if (e[j+1]) {
            for (i = j+2; i < DIGITS; i += 2)
                fe_mul_local(power+i/2, power+i/2, &t->inverse[DIGITS-1-i+j][e[j+1]]);
        }
    }
    for (j = 0; j < DIGITS; ++j) {
        d = e[j] >> 1;
        if (j < DIGITS-1) d |= (e[j+1] & 1) << 7;
        if (d) fe_mul(&y, &y, &t->inverse[j][d]);
    }
    if (e[0] & 1) {
        /* FieldSqrt takes a root of 3x for a nonsquare x. After the
         * digit loop y^2 = x*g for odd e, and correction^2 = 3/g.
         * Multiplication by an ordinary constant also removes the
         * Montgomery factor. Check the candidate against 3x below. */
        fe_mul(&r, &y, &correction);
        fe_unique(&r);
        felt_add(&n, value, value);
        felt_add(&v, &n, value);
        value = &v;
    } else fe_out(&r, &y);
    felt_mul(&n, &r, &r);
    if (!same(&n, value)) return -1;
    felt_neg(&n, &r);
    for (i = 3; i > 0 && n.limb[i] == r.limb[i]; --i)
        ;
    *out = n.limb[i] < r.limb[i] ? n : r;
    return 1;
}

int cvm_sqrt_fast(Felt *out, const Felt *value, const CvmCurveTable *table)
{
    int found;

    if (table && table->form == CURVE_FORM &&
        (value->limb[0] | value->limb[1] | value->limb[2] | value->limb[3])) {
        found = fast_root(out, value, table, 0);
        if (found >= 0) return found;
    }
    return felt_sqrt(out, value);
}

int cvm_field_sqrt_fast(Felt *out, const Felt *value, const CvmCurveTable *table)
{
    int found;

    if (!table) return cvm_field_sqrt(out, value);
    if (!felt_valid(value)) return 0;
    if (table->form == CURVE_FORM &&
        (value->limb[0] | value->limb[1] | value->limb[2] | value->limb[3])) {
        found = fast_root(out, value, table, 1);
        if (found >= 0) return found;
    }
    return cvm_field_sqrt(out, value);
}

void cvm_use_curve(Cvm *v, const CvmCurveTable *table, CvmBases *bases)
{
    v->curve = table;
    v->bases = bases;
}

/* Use the same public-key lift and generator as cvm_ecdsa. A table
 * with another field representation never supplies coordinates. */
int cvm_ecdsa_fast(const Felt *key, const Felt *msg, const Felt *r,
                   const Felt *s, const CvmCurveTable *table)
{
    Felt a, y;

    if (!cvm_signature_inputs(key, msg, r, s)) return 0;
    if (!table || table->form != CURVE_FORM) return cvm_ecdsa(key, msg, r, s);
    cvm_curve_square(&a, key);
    if (!cvm_sqrt_fast(&y, &a, table)) return 0;
    return cvm_ecdsa_lifted(key, &y, msg, r, s, table->multiple);
}
