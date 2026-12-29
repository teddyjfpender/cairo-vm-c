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
JACOBIAN_LOCAL int xyzz_add_with(Xyzz *p, const Affine *q, Fe *save, int local)
{
    Fe h, r, hh, hhh, v, t;

    FE_MUL(&h, &q->x, &p->zz);       /* <1.08 */
    fe_sub(&h, &h, &p->x, 2);              /* <3.08 */
    if (fe_zero(&h)) return 0;
    if (save) *save = h;
    FE_MUL(&r, &q->y, &p->zzz);      /* <1.08 */
    FE_SQR(&hh, &h);                 /* <1.30 */
    fe_sub(&r, &r, &p->y, 4);              /* <5.08 */
    FE_MUL(&hhh, &hh, &h);           /* <1.13 */
    FE_MUL(&v, &p->x, &hh);          /* <1.09 */
    FE_SQR(&t, &r);                  /* <1.81 */
    FE_MUL(&p->zz, &p->zz, &hh);     /* <1.05 */
    FE_MUL(&p->zzz, &p->zzz, &hhh);  /* <1.05 */
    fe_add(&p->x, &v, &v);
    fe_add(&p->x, &p->x, &hhh);            /* <3.31 */
    fe_sub(&p->x, &t, &p->x, 4);           /* <5.81 */
    fe_tidy(&p->x);
    fe_sub(&t, &v, &p->x, 2);              /* <3.09 */
    FE_MUL(&hhh, &p->y, &hhh);       /* <1.15 */
    FE_MUL(&t, &t, &r);              /* <1.50 */
    fe_sub(&p->y, &t, &hhh, 2);            /* <3.50 */
    return 1;
}
/* The one copy for all walks but the digit loop of Pedersen, which is worth
 * products in line where ADX has them. */
JACOBIAN int xyzz_add(Xyzz *p, const Affine *q, Fe *save);
#ifndef CVM_BORROW
CVM_ONE
JACOBIAN int xyzz_add(Xyzz *p, const Affine *q, Fe *save)
{
    return xyzz_add_with(p, q, save, 0);
}
#endif
#ifdef CVM_HAVE_ADX_PRODUCT
#define xyzz_add_local(p, q, save) xyzz_add_with(p, q, save, 1)
#else
#define xyzz_add_local xyzz_add
#endif
#endif
