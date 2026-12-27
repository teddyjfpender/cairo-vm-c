/* Compressed schedule from CairoVM.Builtin.Poseidon.permute. */
#include "poseidon.h"
#include "poseidon_keys.h"
#include "residue.h"

/* fe_sqr and fe_mul read individual limbs. Store the mixed state and
 * keyed input one limb at a time to avoid packing them into vectors
 * immediately before those scalar loads. On ARM64 pairs of registers
 * do that already, and this only costs instructions. */
static void store(Fe *r, const Fe *a)
{
#if defined(CVM_USE_INT128) && defined(__x86_64__)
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
    for (i = 0; i < 91; ++i) {
        if (i < 4 || i >= 87) {
            cube_keyed(&s[0], k++);
            cube_keyed(&s[1], k++);
        }
        cube_keyed(&s[2], k++);
        mix(s);
    }
    for (i = 0; i < 3; ++i)
        fe_out(&out[i], &s[i]);
    return 1;
}
