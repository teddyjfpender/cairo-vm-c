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
