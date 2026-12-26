/* Compressed schedule from CairoVM.Builtin.Poseidon.permute. */
#include "poseidon.h"
#include "poseidon_keys.h"
#include "residue.h"

/* s[0],s[1] enter below 2p. s[2] enters below 8p and always gets
 * cubed. For M = 2^256 > 31.9p, its keyed input x is below 9p, so
 * the square is below (1 + 81/31.9)p < 3.54p and the cube below
 * (1 + 9*3.54/31.9)p < 2p. See tools/lean_residue.lean. */
static void cube_keyed(Fe *x, const Fe *k)
{
    Fe t;

    fe_add(x, x, k);                    /* <9 */
    fe_sqr(&t, x);                      /* <3.54 */
    fe_mul(x, &t, x);                   /* <2 */
}

/* Matrix rows (3,1,1), (1,-1,1), (1,1,-2). */
static void mix(Fe s[3])
{
    Fe xy, xz, z2;

    /* Reuse x+y and x+z across all three rows. */
    fe_add(&xy, &s[0], &s[1]);          /* <4 */
    fe_add(&xz, &s[0], &s[2]);
    fe_add(&z2, &s[2], &s[2]);
    fe_sub(&s[2], &xy, &z2, 4);         /* <8 */
    fe_sub(&s[1], &xz, &s[1], 2);       /* <6 */
    fe_add(&s[0], &s[0], &xz);
    fe_add(&s[0], &s[0], &xy);          /* <10 */
    fe_tidy(&s[0]);
    fe_tidy(&s[1]);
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
