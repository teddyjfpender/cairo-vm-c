/* Test-only entry into the actual middle rounds. The caller supplies
 * raw representatives, including loose values a canonical API cannot
 * pass. Keep the production entry points and object layout unchanged. */
#include "../src/poseidon.c"

int check_partial_wide(void)
{
#ifdef CVM_USE_INT128
    return 1;
#else
    return 0;
#endif
}

/* Check the unreduced square and double cube exactly, before any
 * later round or conversion could hide an out-of-range representative. */
void check_local_cube(Felt s[2])
{
    Fe twice;

    fe_sqr_local(&s[1], &s[0]);
    fe_add(&twice, &s[0], &s[0]);
    fe_mul_local(&s[0], &s[1], &twice);
}

void check_partial(Felt s[3])
{
#ifdef CVM_USE_INT128
    partial(s, scaled_keys + 12);
#else
    partial(s, round_keys + 12);
#endif
}

/* Indirection is test-only. The VM keeps this entry point private. */
int check_eight(Felt s[24])
{
#ifdef CVM_POSEIDON_BATCH
#ifdef CVM_IFMA_RUNTIME
    if (cvm_poseidon_width() != 8) return 0;
#endif
    cvm_poseidon_batch(s);
    return 1;
#else
    (void)s;
    return 0;
#endif
}

#ifdef CVM_POSEIDON_BATCH
/* Raw base-2^52 digits, digit-major with one limb of each lane.
 * Exercise aliasing for both square and product. Return the loose
 * columns consumed by mixing and the digits required for IFMA. */
CVM_IFMA_TARGET void check_products8(Word out[80], const Word a[40], const Word b[40])
{
    Fe8 x, y;
    int i;
    for (i = 0; i < 5; ++i) {
        x.d[i] = _mm512_loadu_si512(a+8*i);
        y.d[i] = _mm512_loadu_si512(b+8*i);
    }
    if (a == b) product8(&x,&x,&x);
    else product8(&x,&x,&y);
    for (i = 0; i < 5; ++i) _mm512_storeu_si512(out+8*i,x.d[i]);
    carry8(&x);
    for (i = 0; i < 5; ++i) _mm512_storeu_si512(out+40+8*i,x.d[i]);
}
#endif
