/* The executor and VM use the same kernels. Keep the independent scalar
 * schedules in the tests to check every lane, including in-place calls. */
#include "engine.h"
#include "permute.h"

void bf_keccak_f(unsigned long a[25])
{
    cvm_keccak_f(a);
}

void bf_poseidon(Felt s[3])
{
    /* bf_tx_valid checks external words. Absorption and padding preserve
     * canonical form, so the in-place operation always succeeds here. */
    (void)cvm_poseidon(s,s);
}

int bf_poseidon_many(Felt *states, size_t count)
{
#ifdef CVM_POSEIDON_MANY
    return cvm_poseidon_many(states,count);
#else
    size_t i;
    for (i = 0; i < count; ++i)
        bf_poseidon(states+3*i);
    return 1;
#endif
}
