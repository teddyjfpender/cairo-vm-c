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
    cvm_poseidon_batch(s);
    return 1;
#else
    (void)s;
    return 0;
#endif
}

#ifdef CVM_POSEIDON_BATCH
/* Raw base-2^52 digits, digit-major with one limb of each lane.
 * Exercise the in-place form used at the end of every cube. */
void check_products8(Word out[40], const Word a[40], const Word b[40])
{
    Fe8 x, y;
    int i;
    for (i = 0; i < 5; ++i) {
        x.d[i] = _mm512_loadu_si512(a+8*i);
        y.d[i] = _mm512_loadu_si512(b+8*i);
    }
    product8(&x,&x,&y);
    for (i = 0; i < 5; ++i) _mm512_storeu_si512(out+8*i,x.d[i]);
}
#endif
