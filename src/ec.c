/* Precomputed EC_OP and square roots. The computations and their limits
 * follow Perseverance's STARK_CURVE_CONTRACT.md. The bounds in comments
 * are those of residue.h, where <k means below k*p. */
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "ec.h"
#include "extra.h"
#include "residue.h"
#include "jacobian.h"
#include "curve_constants.h"

#define STEPS 252
#define WIDTH 4
#define WINDOWS (STEPS/WIDTH)
#define MULTIPLES 15

/* p-1 = 2^192 * ODD. Logarithms in the 2-part use base-256 digits. */
#define ODD ((1UL << 59) + 17)
#define DIGITS 24
#define SLOTS 1024

/* Tables hold residues in the form of the build that made them. A process
 * may load two builds of this file. Each ignores tables of the other form. */
#define FORM (fe_one.limb[0])

struct CvmCurveTable {
    Word form;
    Affine power[STEPS];                /* 2^i G */
    Affine multiple[WINDOWS][MULTIPLES];/* (k+1) 2^(4i) G */
    Fe inverse[DIGITS][256];            /* g^(-d 256^i), g = 3^ODD */
    Fe root[256];                       /* g^(d 2^184), all 256th roots of 1 */
    unsigned char filled[SLOTS], log[SLOTS];
};

typedef struct {
    Felt base[2];
    int used, recent;
} Owner;

/* Fingerprints count the uses of bases without a table. A collision can
 * only build a table early. Four ways per set bound the work of any
 * sequence of inputs. */
#define SETS 1024
#define WAYS 4
#define USES 3
typedef struct { Word tag; unsigned uses; } Seen;

struct CvmBases {
    Word form;
    Owner *owner;
    Affine *power;                      /* count rows of STEPS */
    size_t count, hand, hits, built;
    Seen seen[SETS][WAYS];
    unsigned char next[SETS];
    Jacobian walk[STEPS];
    Fe prefix[STEPS];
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

static int invert(Fe *r, const Fe *a)
{
    static const Felt one = {{1, 0, 0, 0}};
    Felt t;

    fe_out(&t, a);
    if (!felt_div(&t, &one, &t)) return 0;
    fe_in(r, &t);
    return 1;
}

/* No point of this prime-order curve has y = 0. */
static void twice(Jacobian *p)
{
    Fe yy, s, m, t, u;

    fe_sqr(&yy, &p->y);                 /* <1.6 */
    fe_mul(&s, &p->x, &yy);             /* <1.2 */
    fe_add(&s, &s, &s);
    fe_add(&s, &s, &s);                 /* s = 4 x y^2 <4.8 */
    fe_sqr(&t, &p->x);                  /* <1.2 */
    fe_add(&m, &t, &t);
    fe_add(&m, &m, &t);
    fe_sqr(&t, &p->zz);                 /* <1.1 */
    fe_add(&m, &m, &t);                 /* m = 3 x^2 + z^4 <4.7 */
    fe_mul(&p->z, &p->y, &p->z);        /* <1.3 */
    fe_add(&p->z, &p->z, &p->z);
    fe_tidy(&p->z);
    fe_sqr(&p->zz, &p->z);
    fe_sqr(&t, &m);                     /* <1.7 */
    fe_add(&u, &s, &s);
    fe_sub(&p->x, &t, &u, 10);
    fe_tidy(&p->x);
    fe_sub(&u, &s, &p->x, 2);           /* <6.8 */
    fe_mul(&t, &m, &u);                 /* <2.1 */
    fe_sqr(&u, &yy);                    /* <1.1 */
    fe_add(&u, &u, &u);
    fe_add(&u, &u, &u);
    fe_add(&u, &u, &u);                 /* 8 y^4 <8.8 */
    fe_sub(&p->y, &t, &u, 9);
    fe_tidy(&p->y);
}

/* Share one inversion among n finite points. */
static int normalize(Affine *out, const Jacobian *p, Fe *prefix, int n)
{
    Fe all, iz, t;
    int i;

    all = fe_one;
    for (i = 0; i < n; ++i) {
        prefix[i] = all;
        fe_mul(&all, &all, &p[i].z);
    }
    if (!invert(&all, &all)) return 0;
    while (n--) {
        fe_mul(&iz, &all, &prefix[n]);
        fe_mul(&all, &all, &p[n].z);
        fe_sqr(&t, &iz);
        fe_mul(&out[n].x, &p[n].x, &t);
        fe_mul(&t, &t, &iz);
        fe_mul(&out[n].y, &p[n].y, &t);
    }
    return 1;
}

static int powers(Affine out[STEPS], const Affine *q, Jacobian *walk, Fe *prefix)
{
    int i;

    jacobian(walk, q);
    for (i = 1; i < STEPS; ++i) {
        walk[i] = walk[i-1];
        twice(walk+i);
    }
    return normalize(out, walk, prefix, STEPS);
}

static int log2_slot(const Fe *a)
{
    return (int)((a->limb[0] * 0x9e3779b97f4a7c15UL) >> 54);
}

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
    if (!invert(&step, &g)) return 0;
    for (i = 0; i < DIGITS; ++i) {
        t->inverse[i][0] = fe_one;
        for (j = 1; j < 256; ++j)
            fe_mul(&t->inverse[i][j], &t->inverse[i][j-1], &step);
        fe_mul(&step, &t->inverse[i][255], &step);
    }
    for (i = 0; i < 184; ++i) fe_sqr(&g, &g);
    b = fe_one;
    for (i = 0; i < 256; ++i) {
        t->root[i] = b;
        fe_unique(&t->root[i]);
        slot = log2_slot(&t->root[i]);
        while (t->filled[slot]) slot = (slot+1) % SLOTS;
        t->filled[slot] = 1;
        t->log[slot] = (unsigned char)i;
        fe_mul(&b, &b, &g);
    }
    fe_unique(&b);
    return same(&b, t->root);           /* The group closes after 256 steps. */
}

static int windows(CvmCurveTable *t)
{
    /* k+1 = (from+1) + 2^bit, where from+1 is not 2^bit. */
    static const signed char from[MULTIPLES] = {-1,-1,0,-1,0,1,2,-1,0,1,2,3,4,5,6};
    static const signed char high[MULTIPLES] = {0,1,1,2,2,2,2,3,3,3,3,3,3,3,3};
    Jacobian row[MULTIPLES];
    Fe prefix[MULTIPLES], h;
    int i, k;

    for (i = 0; i < WINDOWS; ++i) {
        for (k = 0; k < MULTIPLES; ++k) {
            if (from[k] < 0) {
                jacobian(row+k, t->power + WIDTH*i + high[k]);
                continue;
            }
            row[k] = row[(int)from[k]];
            gap(&h, row+k, t->power + WIDTH*i + high[k]);
            if (fe_zero(&h)) return 0;
            join(row+k, t->power + WIDTH*i + high[k], &h);
        }
        if (!normalize(t->multiple[i], row, prefix, MULTIPLES)) return 0;
    }
    return 1;
}

void cvm_curve_table_free(CvmCurveTable *table)
{
    free(table);
}

CvmCurveTable *cvm_curve_table_new(void)
{
    struct { Jacobian walk[STEPS]; Fe prefix[STEPS]; } *work;
    CvmCurveTable *t;
    Affine g;
    int ok;

    t = calloc(1, sizeof *t);
    work = malloc(sizeof *work);
    ok = 0;
    if (t && work) {
        fe_in(&g.x, &gx);
        fe_in(&g.y, &gy);
        ok = powers(t->power, &g, work->walk, work->prefix) && windows(t) && roots(t);
    }
    free(work);
    if (ok) {
        t->form = FORM;
        return t;
    }
    free(t);
    return NULL;
}

CvmBases *cvm_bases_new(size_t count)
{
    CvmBases *b;

    if (!count || count > (size_t)-1/(STEPS*sizeof(Affine))) return NULL;
    b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->form = FORM;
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
    n = (int)(tag >> 54);
    set = b->seen[n];
    for (i = 0; i < WAYS; ++i) {
        s = set+i;
        if (!s->uses || s->tag != tag) continue;
        if (++s->uses < USES) return 0;
        s->uses = 0;
        return 1;
    }
    s = set + b->next[n];
    b->next[n] = (unsigned char)((b->next[n]+1) % WAYS);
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
    if (!powers(row, base, b->walk, b->prefix)) return NULL;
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

/* Each walk returns 0 as soon as two points share an affine x. The
 * builtin compares them at every bit up to the highest set one, whether
 * or not that bit adds. */
static int affine_walk(Jacobian *p, const Affine *q, const Felt *m, int steps)
{
    Fe h;
    int i;

    for (i = 0; i < steps; ++i) {
        gap(&h, p, q+i);
        if (fe_zero(&h)) return 0;
        if (digit(m, i, 1)) join(p, q+i, &h);
    }
    return 1;
}

/* A window starts with sum S and base B = 2^i G. Bit j compares S+low*B
 * with 2^j*B, low being the digit below bit j. Their x agree only if S is
 * (2^j-low)B or -(2^j+low)B. Compare x of S with both, and decline on any
 * match, also one whose sign makes it harmless. */
static int window_walk(Jacobian *p, const CvmCurveTable *t, const Felt *m, int steps)
{
    const Affine *row;
    Fe h;
    int i, j, d, low, width;

    for (i = 0; i < steps; i += WIDTH) {
        width = steps-i < WIDTH ? steps-i : WIDTH;
        row = t->multiple[i/WIDTH];
        d = digit(m, i, width);
        for (j = 0; j < width; ++j) {
            low = d & ((1 << j)-1);
            gap(&h, p, row + (1<<j)-low-1);
            if (fe_zero(&h)) return 0;
            if (!low) continue;
            gap(&h, p, row + (1<<j)+low-1);
            if (fe_zero(&h)) return 0;
        }
        if (!d) continue;
        gap(&h, p, row+d-1);
        if (fe_zero(&h)) return 0;
        join(p, row+d-1, &h);
    }
    return 1;
}

/* Both points move. gap and join with a denominator on each side. */
static int fresh_walk(Jacobian *p, const Affine *base, const Felt *m, int steps)
{
    Jacobian q;
    Affine scaled;
    Fe h, u;
    int i;

    jacobian(&q, base);
    for (i = 0; i < steps; ++i) {
        if (i) twice(&q);
        /* Scale p by z of q. Then q's numerators act as affine ones. */
        fe_mul(&u, &p->x, &q.zz);       /* <1.1 */
        fe_mul(&h, &q.x, &p->zz);       /* <1.1 */
        fe_sub(&h, &h, &u, 2);
        if (fe_zero(&h)) return 0;
        if (!digit(m, i, 1)) continue;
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

static int on_curve(const Affine *a)
{
    Fe t, b;

    fe_sqr(&t, &a->x);
    fe_add(&t, &t, &fe_one);
    fe_mul(&t, &t, &a->x);
    fe_in(&b, &beta);
    fe_add(&t, &t, &b);
    fe_sqr(&b, &a->y);
    fe_sub(&t, &t, &b, 2);
    return fe_zero(&t);
}

static int bits(const Felt *m)
{
    int n;

    for (n = STEPS; n && !digit(m, n-1, 1); --n)
        ;
    return n;
}

static int fast_op(Felt out[2], const Felt in[5], const CvmCurveTable *t, CvmBases *b)
{
    Affine a, q;
    Jacobian p;
    const Affine *row;
    Fe iz, zz;
    int i, steps, ok;

    for (i = 0; i < 5; ++i)
        if (!felt_valid(in+i)) return 0;
    fe_in(&a.x, in);
    fe_in(&a.y, in+1);
    fe_in(&q.x, in+2);
    fe_in(&q.y, in+3);
    if (!on_curve(&a) || !on_curve(&q)) return 0;
    steps = bits(in+4);
    jacobian(&p, &a);
    if (t && same(in+2, &gx) && same(in+3, &gy))
        ok = window_walk(&p, t, in+4, steps);
    else if (b && (row = recall(b, in+2, &q)) != NULL)
        ok = affine_walk(&p, row, in+4, steps);
    else
        ok = fresh_walk(&p, &q, in+4, steps);
    if (!ok || !invert(&iz, &p.z)) return 0;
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
    if (table && table->form != FORM) table = NULL;
    if (bases && bases->form != FORM) bases = NULL;
    if ((table || bases) && fast_op(out, in, table, bases)) return 1;
    return cvm_ec_op(out, in);
}

/* Return d with v = g^(d 2^184), or -1. */
static int logarithm(const CvmCurveTable *t, Fe *v)
{
    int slot;

    fe_unique(v);
    for (slot = log2_slot(v); t->filled[slot]; slot = (slot+1) % SLOTS)
        if (same(t->root + t->log[slot], v)) return t->log[slot];
    return -1;
}

/* Write x^ODD = g^e. x is a square exactly when e is even, and then its
 * root is x^((ODD+1)/2) g^(-e/2). Find e from its lowest digit up. The
 * power 256^(23-j) of x^ODD, cleared of digits below j, is a 256th root
 * of one with logarithm e_j. Return 1, 0 for a nonresidue, -1 to decline. */
static int fast_root(Felt *out, const Felt *value, const CvmCurveTable *t)
{
    Fe x, b, y, v, power[DIGITS];
    Felt r, n;
    int e[DIGITS], i, j, d;

    fe_in(&x, value);
    /* (ODD-1)/2 = 2^58 + 8. */
    b = x;
    for (i = 0; i < 3; ++i) fe_sqr(&b, &b);
    v = b;
    for (i = 0; i < 55; ++i) fe_sqr(&b, &b);
    fe_mul(&b, &b, &v);
    fe_mul(&y, &x, &b);
    fe_mul(&power[DIGITS-1], &y, &b);
    for (j = DIGITS-1; j > 0; --j) {
        power[j-1] = power[j];
        for (i = 0; i < 8; ++i) fe_sqr(&power[j-1], &power[j-1]);
    }
    for (j = 0; j < DIGITS; ++j) {
        v = power[j];
        for (i = 0; i < j; ++i)
            if (e[i]) fe_mul(&v, &v, &t->inverse[DIGITS-1-j+i][e[i]]);
        e[j] = logarithm(t, &v);
        if (e[j] < 0) return -1;
        if (!j && (e[0] & 1)) return 0;
    }
    for (j = 0; j < DIGITS; ++j) {
        d = e[j] >> 1;
        if (j < DIGITS-1) d |= (e[j+1] & 1) << 7;
        if (d) fe_mul(&y, &y, &t->inverse[j][d]);
    }
    fe_out(&r, &y);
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

    if (table && table->form == FORM &&
        (value->limb[0] | value->limb[1] | value->limb[2] | value->limb[3])) {
        found = fast_root(out, value, table);
        if (found >= 0) return found;
    }
    return felt_sqrt(out, value);
}

int cvm_field_sqrt_fast(Felt *out, const Felt *value, const CvmCurveTable *table)
{
    Felt t;

    if (!table) return cvm_field_sqrt(out, value);
    if (!felt_valid(value)) return 0;
    if (cvm_sqrt_fast(out, value, table)) return 1;
    felt_add(&t, value, value);
    felt_add(&t, &t, value);
    return cvm_sqrt_fast(out, &t, table);
}

void cvm_use_curve(Cvm *v, const CvmCurveTable *table, CvmBases *bases)
{
    v->curve = table;
    v->bases = bases;
}
