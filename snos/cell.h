#ifndef SNOS_CELL_H
#define SNOS_CELL_H

#include "cvm.h"
#include <string.h>

/* Cairo PIE 1.1, ordered 40-byte records. Key includes the address tag.
 * The caller has already validated the VM and bounded offsets. */
static inline CvmError snos_put_cell(unsigned char *dst, CvmWord key,
                                    const CvmValue *x, size_t segments)
{
    unsigned long row[5];
    row[0] = key;
    if (x->kind == CVM_PTR) {
        CvmAddr p = x->as.p;
        if ((size_t)p.seg >= segments || p.off >= (1UL<<47)) return CVM_ADDRESS;
        row[1] = ((unsigned long)p.seg<<47) | p.off;
        row[2] = row[3] = 0;
        row[4] = 1UL<<63;
    } else {
        if (x->kind != CVM_FELT) return CVM_OPERAND;
        memcpy(row+1,x->as.f.limb,32);
    }
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    for (int k = 0; k < 5; ++k) row[k] = __builtin_bswap64(row[k]);
#endif
    memcpy(dst,row,40);
    return CVM_OK;
}
#endif
