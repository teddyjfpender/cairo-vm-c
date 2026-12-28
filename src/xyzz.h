#ifndef CVM_XYZZ_H
#define CVM_XYZZ_H
/* Mixed additions to a sequence of affine points. Keep both Z^2 and
 * Z^3 rather than Z and Z^2. The next affine y scales in one multiply
 * and the mixed addition no longer needs to square the updated Z.
 * X < 2p, Y < 4p, ZZ and ZZZ < 1.2p. Only finite points enter here. */
#include "jacobian.h"

typedef struct { Fe x, y, zz, zzz; } Xyzz;

RESIDUE void xyzz_start(Xyzz *p, const Affine *q)
{
    p->x = q->x;
    p->y = q->y;
    p->zz = p->zzz = fe_one;
}

/* q.x and q.y below 2p, including signed table entries. On failure
 * the caller restarts with its ordinary exceptional-point rules. */
JACOBIAN_LOCAL int xyzz_add_local(Xyzz *p, const Affine *q, Fe *save)
{
    Fe h, r, hh, hhh, v, t;

    fe_mul_local(&h, &q->x, &p->zz);       /* <1.08 */
    fe_sub(&h, &h, &p->x, 2);              /* <3.08 */
    if (fe_zero(&h)) return 0;
    if (save) *save = h;
    fe_mul_local(&r, &q->y, &p->zzz);      /* <1.08 */
    fe_sqr_local(&hh, &h);                 /* <1.30 */
    fe_sub(&r, &r, &p->y, 4);              /* <5.08 */
    fe_mul_local(&hhh, &hh, &h);           /* <1.13 */
    fe_mul_local(&v, &p->x, &hh);          /* <1.09 */
    fe_sqr_local(&t, &r);                  /* <1.81 */
    fe_mul_local(&p->zz, &p->zz, &hh);     /* <1.05 */
    fe_mul_local(&p->zzz, &p->zzz, &hhh);  /* <1.05 */
    fe_add(&p->x, &v, &v);
    fe_add(&p->x, &p->x, &hhh);            /* <3.31 */
    fe_sub(&p->x, &t, &p->x, 4);           /* <5.81 */
    fe_tidy(&p->x);
    fe_sub(&t, &v, &p->x, 2);              /* <3.09 */
    fe_mul_local(&hhh, &p->y, &hhh);       /* <1.15 */
    fe_mul_local(&t, &t, &r);              /* <1.50 */
    fe_sub(&p->y, &t, &hhh, 2);            /* <3.50 */
    return 1;
}
/* EC_OP shares this operation across several walks. Keep one copy
 * there, while the single Pedersen digit loop can inline it. */
RESIDUE int xyzz_add(Xyzz *p, const Affine *q, Fe *save)
{
    return xyzz_add_local(p, q, save);
}
#endif
