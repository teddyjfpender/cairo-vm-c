/* Expose the unmodified 512-bit intermediate to tests/field.py. */
#include "../src/product_adx.h"

#ifdef CVM_HAVE_ADX_PRODUCT
void test_product_words(unsigned long out[8], const Felt *x, const Felt *y)
{
    if (x == y)
        cvm_square_words(out, x);
    else
        cvm_mul_words(out, x, y);
}
#endif
