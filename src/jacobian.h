#ifndef CVM_JACOBIAN_H
#define CVM_JACOBIAN_H
/* Point additions on residues of residue.h, for ec.c and curve.c. */
#include "residue.h"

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

/* Update x,y,z for distinct x, with h = xq zz - xp <3.2. The caller
 * must refresh zz after any additional scaling of z. */
RESIDUE void join_xyz(Jacobian *p, const Affine *q, const Fe *h)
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
