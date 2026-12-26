/* Private test adapter, never part of libcvm. Check the actual internal
   signed digits after every batch against independent single divsteps. */
#include "../src/felt.c"

int test_div_bits(void)
{
    return DIV_BITS;
}

int test_divsteps(int delta, DivDigits state[4])
{
    return divsteps(delta, state, state+1, state+2, state+3);
}
