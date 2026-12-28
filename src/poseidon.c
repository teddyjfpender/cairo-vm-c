/* Compressed schedule from CairoVM.Builtin.Poseidon.permute. */
#include "poseidon.h"
#include "poseidon_keys.h"
#include "residue.h"

/* fe_sqr and fe_mul read individual limbs. Store the mixed state and
 * keyed input one limb at a time to avoid packing them into vectors
 * immediately before those scalar loads. */
static void store(Fe *r, const Fe *a)
{
#ifdef CVM_USE_INT128
    fe_store(r, a->limb[0], a->limb[1], a->limb[2], a->limb[3]);
#else
    *r = *a;
#endif
}

/* s[0],s[1] enter below 2p. s[2] enters below 8p and always gets
 * cubed. For M = 2^256 > 31.9p, its keyed input x is below 9p, so
 * the square is below (1 + 81/31.9)p < 3.54p and the cube below
 * (1 + 9*3.54/31.9)p < 2p. See tools/lean_residue.lean. */
static void cube_keyed(Fe *x, const Fe *k)
{
    Fe t;

    fe_add(&t, x, k);                   /* <9 */
    store(x, &t);
    fe_sqr(&t, x);                      /* <3.54 */
    fe_mul(x, &t, x);                   /* <2 */
}

/* Matrix rows (3,1,1), (1,-1,1), (1,1,-2). */
static void mix(Fe s[3])
{
    Fe xy, xz, z2, x, y, z;

    /* Reuse x+y and x+z across all three rows. */
    fe_add(&xy, &s[0], &s[1]);          /* <4 */
    fe_add(&xz, &s[0], &s[2]);
    fe_add(&z2, &s[2], &s[2]);
    fe_sub(&z, &xy, &z2, 4);            /* <8 */
    fe_sub(&y, &xz, &s[1], 2);          /* <6 */
    fe_add(&x, &s[0], &xz);
    fe_add(&x, &x, &xy);                /* <10 */
    fe_tidy(&x);
    fe_tidy(&y);
    store(&s[0], &x);
    store(&s[1], &y);
    store(&s[2], &z);
    /* s[2] is ready for another cube or the final fe_out. */
}

/* The middle 83 rounds key and cube only z. Carry u=x+y and v=x-y
 * instead of materializing both x and y at each boundary. With w the
 * keyed cube, the same matrix gives
 *
 *      u' = 2*(u+v+w),  v' = 2*u,  z' = u-2*w.
 *
 * Thus only u' needs a tidy. The last round emits x'=2*u+v+w and
 * y'=v+w directly, so the change of coordinates needs no division.
 * See partial_mix and partial_bound in tools/lean_residue.lean. */
static void partial(Fe s[3], const Fe *k)
{
    Fe u, v, t, twice, z, x, y;
    int i;

    fe_add(&u, &s[0], &s[1]);          /* <4 */
    fe_sub(&v, &s[0], &s[1], 2);       /* <4 */
    for (i = 0; i < 82; ++i) {
        /* u < 4p, v < 8p, s[2] < 8p. */
        fe_add(&t, &u, &v);
        fe_add(&v, &u, &u);            /* <8 */
        cube_keyed(&s[2], k++);         /* <2 */
        fe_add(&t, &t, &s[2]);         /* <14 */
        fe_add(&twice, &s[2], &s[2]);
        fe_sub(&z, &u, &twice, 4);     /* <8 */
        fe_add(&u, &t, &t);            /* <28 */
        fe_tidy(&u);
        store(&s[2], &z);
    }
    cube_keyed(&s[2], k);
    fe_add(&y, &v, &s[2]);
    fe_add(&x, &u, &u);
    fe_add(&x, &x, &y);
    fe_add(&twice, &s[2], &s[2]);
    fe_sub(&z, &u, &twice, 4);
    fe_tidy(&x);
    fe_tidy(&y);
    store(&s[0], &x);
    store(&s[1], &y);
    store(&s[2], &z);
}

static void full(Fe s[3], const Fe *k)
{
    int i;

    for (i = 0; i < 4; ++i) {
        cube_keyed(&s[0], k++);
        cube_keyed(&s[1], k++);
        cube_keyed(&s[2], k++);
        mix(s);
    }
}

int cvm_poseidon(Felt out[3], const Felt in[3])
{
    Fe s[3];
    const Fe *k;
    int i;

    for (i = 0; i < 3; ++i) {
        if (!felt_valid(&in[i]))
            return 0;
        fe_in(&s[i], &in[i]);
    }
#ifdef CVM_USE_INT128
    k = scaled_keys;
#else
    k = round_keys;
#endif
    full(s, k);
    partial(s, k + 12);
    full(s, k + 12 + 83);
    for (i = 0; i < 3; ++i)
        fe_out(&out[i], &s[i]);
    return 1;
}

#include "poseidon_batch.h"
#ifdef CVM_POSEIDON_BATCH
#include "poseidon_ifma.h"
#endif
