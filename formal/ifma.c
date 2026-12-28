/* Compile the production intrinsics into two straight-line functions.
 * The public API handles packing, canonicality, and the scalar fallback. */
#include "poseidon.c"

void prod8(Fe8 *out, const Fe8 *a, const Fe8 *b)
{
    Fe8 x = *a, y = *b;
    product8(out, &x, &y);
}

void sqr8(Fe8 *out, const Fe8 *a)
{
    product8(out, a, a);
}
