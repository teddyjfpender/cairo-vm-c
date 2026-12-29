/* Compressed schedule from CairoVM.Builtin.Poseidon.permute. */
#include "poseidon.h"
#include "poseidon_keys.h"
/* The square feeds the product immediately in the partial rounds. */
#define CVM_ADX_REG_INPUTS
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

/* The middle 83 rounds key and cube only z. Carry u=x+y and v=x-y
 * instead of materializing both x and y at each boundary. With w the
 * keyed cube, the same matrix gives
 *
 *      u' = 2*(u+v+w),  v' = 2*u,  z' = u-2*w.
 *
 * Thus only u' needs a tidy. The last round emits x'=2*u+v+w and
 * y'=v+w directly, so the change of coordinates needs no division.
 * See partial_mix and partial_bound in formal/spec/Reduce.lean. */
static void partial(Fe s[3], const Fe *k)
{
    Fe u, v, t, twice, z, x, y, keyed, square;
    int i;

    fe_add(&u, &s[0], &s[1]);          /* <4 */
    fe_sub(&v, &s[0], &s[1], 2);       /* <4 */
    fe_add(&z, &s[2], k++);
    for (i = 0; i < 82; ++i) {
        /* z already includes its key. Prepare the next key while
         * squaring and double the multiplicand before the product.
         * Only one subtraction separates the product from the next
         * square. The doubled cube is below 3p by double_cube. */
        fe_sqr_local(&square, &z);
        fe_add(&twice, &z, &z);         /* <18 */
        fe_add(&t, &u, &v);
        fe_add(&t, &t, &t);             /* <24 */
        fe_add(&v, &u, &u);             /* <8 */
        fe_add(&keyed, &u, k++);        /* <5 */
        fe_mul_local(&x, &square, &twice); /* <3 */
        fe_sub(&y, &keyed, &x, 4);      /* <9 */
        store(&z, &y);
        fe_add(&u, &t, &x);             /* <27 */
        fe_tidy(&u);
    }
    fe_sqr_local(&square, &z);
    fe_mul(&s[2], &square, &z);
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

static size_t active_width(void)
{
#ifdef CVM_IFMA_RUNTIME
    /* Compiler CPU detection accounts for OS-enabled vector state.
     * Use no mutable local cache shared by workers. */
    if (!__builtin_cpu_supports("avx512f") ||
        !__builtin_cpu_supports("avx512ifma")) return 1;
#endif
#ifdef CVM_POSEIDON_BATCH
    return CVM_POSEIDON_BATCH;
#else
    return 1;
#endif
}

size_t cvm_poseidon_width(void)
{
    return active_width();
}

/* Check the whole span before overwriting any input. The IFMA kernel
 * always accesses 24 words. Stage a partial group in private storage. */
int cvm_poseidon_many(Felt *states, size_t count)
{
    size_t i;

    if (!count) return 1;
    if (!states || count > (size_t)-1 / sizeof(Felt) / 3) return 0;
    for (i = 0; i < 3 * count; ++i)
        if (!felt_valid(states + i)) return 0;
#ifdef CVM_POSEIDON_BATCH
    if (active_width() == 8) {
        while (count >= 8) {
            cvm_poseidon_batch(states);
            states += 24;
            count -= 8;
        }
        if (count >= 3) {
            Felt rows[24];
            for (i = 0; i < 3 * count; ++i) rows[i] = states[i];
            for (; i < 24; ++i) rows[i] = states[0];
            cvm_poseidon_batch(rows);
            for (i = 0; i < 3 * count; ++i) states[i] = rows[i];
            return 1;
        }
    }
#endif
    for (i = 0; i < 3 * count; i += 3)
        if (!cvm_poseidon(states + i, states + i)) return 0;
    return 1;
}
