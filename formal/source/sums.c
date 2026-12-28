/* src/felt.c without products and quotients, for grouped.c. They have no part in the steps
 * there, which is checked, and are far too large to be looked at in vain. */
#define felt_mul unused_mul
#define felt_div unused_div
#include "../../src/felt.c"
#undef felt_mul
#undef felt_div

void felt_mul(Felt *out, const Felt *a, const Felt *b)
{
    (void)out; (void)a; (void)b;
    __CPROVER_assert(0, "no product");
}

int felt_div(Felt *out, const Felt *a, const Felt *b)
{
    (void)out; (void)a; (void)b;
    __CPROVER_assert(0, "no quotient");
    return 0;
}
