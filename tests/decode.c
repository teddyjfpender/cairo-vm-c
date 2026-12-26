#include "decode.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    CvmInsn d;
    unsigned long i, n, lo;
    for (n = i = 0; i < 131072UL; i++) {
        lo = (i << 48) | 0x800180018000UL;
        if (cvm_decode(&d, lo, i >> 16)) {
            assert(d.ext == i >> 15);
            assert(d.dst == 0 && d.op0 == 1 && d.op1 == 1);
            ++n;
        }
    }
    assert(n == 1080);
    printf("%lu valid flag patterns at call offsets\n", n);
    assert(cvm_decode(&d, 0x208b7fff7fff7ffeUL, 0));
    assert(!cvm_decode(&d, 0x208b7fff7fff7fffUL, 0));
    assert(!cvm_decode(&d, 0, 2));
    assert(cvm_decode(&d, 0x1104800180018000UL, 0));
    assert(cvm_supported(&d));
    assert(cvm_decode(&d, 0x010480017fff7fffUL, 0));
    assert(!cvm_supported(&d));
    assert(cvm_decode(&d, 0x010780017fff7fffUL, 0));
    assert(cvm_supported(&d));
    assert(!cvm_decode(&d, 0x1104800180018001UL, 0));
    return 0;
}
