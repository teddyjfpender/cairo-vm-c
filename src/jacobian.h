#ifndef CVM_JACOBIAN_H
#define CVM_JACOBIAN_H
/* Point additions on residues of residue.h, for ec.c and curve.c. */
#include <stddef.h>
#include "residue.h"

/* ec.c lends the larger formulas and curve.c borrows them, so that the library has
 * each once. Any other file that includes this gets copies of its own. */
#if defined(CVM_LEND) || defined(CVM_BORROW)
#define JACOBIAN
#define jacobian_scale cvm_jacobian_scale
#define jacobian_normalize cvm_jacobian_normalize
#define join_xyz cvm_join_xyz
#define xyzz_add cvm_xyzz_add
#else
#define JACOBIAN RESIDUE
#endif

/* Keep the two dense EC_OP bit updates in the same loop. For ADX,
 * avoiding a call per product also avoids saving and restoring all
 * the integer registers that the two carry chains use. One product in
 * line takes about 400 bytes. So only that loop and the digit loop of
 * Pedersen have them, and the rest shares one copy of each formula,
 * which calls: `local` says which of the two a formula is for. */
#ifdef __GNUC__
#define JACOBIAN_LOCAL RESIDUE __inline__ __attribute__((always_inline))
#else
#define JACOBIAN_LOCAL RESIDUE
#endif
/* GCC makes a copy of a function for each constant argument. A few tests saved are
 * not worth that for these, which are little else than products. */
#if defined(__GNUC__) && !defined(__clang__)
#define CVM_ONE __attribute__((noinline,noclone))
#else
#define CVM_ONE
#endif
#define FE_MUL(r,a,b) (local ? fe_mul_local(r,a,b) : fe_mul(r,a,b))
#define FE_SQR(r,a) (local ? fe_sqr_local(r,a) : fe_sqr(r,a))

typedef struct { Fe x, y; } Affine;
/* (x/z^2, y/z^3), with zz = z^2. Always finite here.
 * x <2, y <4, z <2, zz <1.2. */
typedef struct { Fe x, y, z, zz; } Jacobian;

RESIDUE void jacobian(Jacobian *p, const Affine *a)
{
    p->x = a->x;
    p->y = a->y;
    p->z = p->zz = fe_one;
}

/* A product of two residues in [0,2p) is below 1.13p. Every
 * denominator passed here is below 2p. In Montgomery form R^2/(R*z)
 * gives R/z directly, including when the destination is the source. */
RESIDUE int fe_inverse(Fe *r, const Fe *a)
{
#ifdef CVM_USE_INT128
    Fe t;
    t = *a;
    fe_unique(&t);
    return felt_div(r, &fe_square_radix, &t);
#else
    return felt_div(r, &fe_one, a);
#endif
}

JACOBIAN int jacobian_normalize(Affine *out, const Jacobian *p, Fe *prefix, int n);
JACOBIAN void jacobian_scale(Jacobian *p, Jacobian *other, Fe *fourth);
JACOBIAN void join_xyz(Jacobian *p, const Affine *q, const Fe *h);

#ifndef CVM_BORROW
/* Share one inversion among n > 0 finite points. Tables of points need this, no
 * loop of a hash or a sum does, so GCC may prefer small code. */
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((cold))
#endif
CVM_ONE
JACOBIAN int jacobian_normalize(Affine *out, const Jacobian *p, Fe *prefix, int n)
{
    Fe all, iz, t;
    int i;

    all = p[0].z;
    for (i = 1; i < n; ++i) {
        prefix[i] = all;
        fe_mul(&all, &all, &p[i].z);
    }
    if (!fe_inverse(&all, &all)) return 0;
    while (n--) {
        if (n) {
            fe_mul(&iz, &all, &prefix[n]);
            fe_mul(&all, &all, &p[n].z);
        } else iz = all;
        fe_sqr(&t, &iz);
        fe_mul(&out[n].x, &p[n].x, &t);
        fe_mul(&t, &t, &iz);
        fe_mul(&out[n].y, &p[n].y, &t);
    }
    return 1;
}

/* No point of this prime-order curve has y = 0. A second point
 * sharing p's denominator must follow its rescaling by 2y. With
 * other present only x,y of other and x,y,z of p are live. The
 * caller supplies Z^4 instead of ZZ. Reuse 8 y^4 from the y update
 * to form (2 y Z)^4 = 16 y^4 Z^4 in one product. On entry and exit
 * fourth <2.3 since 1 + 17.6*2.3/31.9 < 2.3. The ordinary single
 * point path keeps ZZ. Both paths return x,y below 2. */
JACOBIAN_LOCAL void jacobian_scale_with(Jacobian *p, Jacobian *other, Fe *fourth, int local)
{
    Fe yy, s, m, t, u, y2, xx, zz;

    FE_SQR(&yy, &p->y);               /* <1.51 */
    FE_SQR(&xx, &p->x);               /* <1.2 */
    if (other) zz = *fourth;                /* <2.3 */
    else FE_SQR(&zz, &p->zz);         /* <1.1 */
    fe_add(&y2, &p->y, &p->y);              /* <8 */
    fe_scale(&s, &yy, 2);                   /* 4 y^2 <6.04 */
    if (other) {
        FE_MUL(&other->x, &other->x, &s); /* <1.4 */
        FE_MUL(&t, &s, &y2);          /* 8 y^3 <2.52 */
        FE_MUL(&other->y, &other->y, &t); /* <1.4 */
    }
    FE_MUL(&s, &p->x, &s);            /* s = 4 x y^2 <1.4 */
    fe_add(&m, &xx, &xx);
    fe_add(&m, &m, &xx);
    fe_add(&m, &m, &zz);                    /* m = 3 x^2 + z^4 <5.9 */
    FE_MUL(&p->z, &y2, &p->z);        /* <1.51 */
    if (!other) FE_SQR(&p->zz, &p->z);
    FE_SQR(&t, &m);                   /* <2.1 */
    FE_SQR(&xx, &yy);                 /* y^4 <1.1 */
    fe_scale(&xx, &xx, 3);                  /* 8 y^4 <8.8 */
    if (other) {
        fe_add(&u, &xx, &xx);               /* 16 y^4 <17.6 */
        FE_MUL(fourth, &u, &zz);      /* <2.3 */
    }
    fe_add(&u, &s, &s);
    fe_sub(&p->x, &t, &u, 3);
    fe_tidy(&p->x);
    fe_sub(&u, &s, &p->x, 2);               /* <3.4 */
    FE_MUL(&t, &m, &u);               /* <1.63 */
    fe_sub(&p->y, &t, &xx, 9);
    fe_tidy(&p->y);
}

/* The one copy that every other caller shares. */
CVM_ONE
JACOBIAN void jacobian_scale(Jacobian *p, Jacobian *other, Fe *fourth)
{
    jacobian_scale_with(p, other, fourth, 0);
}
#endif
#ifdef CVM_HAVE_ADX_PRODUCT
#define jacobian_scale_local(p, other, fourth) jacobian_scale_with(p, other, fourth, 1)
#else
#define jacobian_scale_local jacobian_scale
#endif

RESIDUE void jacobian_twice(Jacobian *p)
{
    jacobian_scale(p, NULL, NULL);
}

#ifndef CVM_BORROW
/* Update x,y,z for distinct x, with h = xq zz - xp <3.2. The caller
 * must refresh zz after any additional scaling of z. */
CVM_ONE
JACOBIAN void join_xyz(Jacobian *p, const Affine *q, const Fe *h)
{
    Fe r, hh, hhh, v, t;

    fe_mul(&r, &q->y, &p->z);
    fe_mul(&r, &r, &p->zz);             /* <1.1 */
    fe_sub(&r, &r, &p->y, 4);           /* <5.1 */
    fe_sqr(&hh, h);                     /* <1.4 */
    fe_mul(&hhh, &hh, h);               /* <1.2 */
    fe_mul(&v, &p->x, &hh);             /* <1.1 */
    fe_mul(&p->z, &p->z, h);            /* <1.3 */
    fe_sqr(&t, &r);                     /* <1.9 */
    fe_add(&p->x, &v, &v);
    fe_add(&p->x, &p->x, &hhh);        /* 2v + h^3 <3.4 */
    fe_sub(&p->x, &t, &p->x, 5);       /* <6.9 */
    fe_tidy(&p->x);
    fe_sub(&t, &v, &p->x, 2);           /* <3.1 */
    fe_mul(&t, &t, &r);                 /* <1.5 */
    fe_mul(&hhh, &p->y, &hhh);          /* <1.2 */
    fe_sub(&p->y, &t, &hhh, 2);         /* <3.5 */
}
#endif

RESIDUE void join(Jacobian *p, const Affine *q, const Fe *h)
{
    join_xyz(p, q, h);
    fe_sqr(&p->zz, &p->z);
}

/* xq zz - xp, zero exactly when p and q share an affine x. */
RESIDUE void gap(Fe *h, const Jacobian *p, const Affine *q)
{
    fe_mul(h, &q->x, &p->zz);
    fe_sub(h, h, &p->x, 2);
}

#endif
