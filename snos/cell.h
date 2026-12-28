#ifndef SNOS_CELL_H
#define SNOS_CELL_H

#include "cvm.h"
#include <string.h>

/* The destination may be unaligned. Write each field directly to avoid
 * building a 40-byte temporary and then reloading it across word boundaries. */
static inline void snos_put_word(unsigned char *dst, CvmWord word)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    word = __builtin_bswap64(word);
#endif
    memcpy(dst,&word,8);
}

/* Cairo PIE 1.1, ordered 40-byte records. Key includes the address tag.
 * The caller has already validated the VM and bounded offsets. */
static inline CvmError snos_put_cell(unsigned char *dst, CvmWord key,
                                    const CvmValue *x, size_t segments)
{
    if (x->kind == CVM_PTR) {
        CvmAddr p = x->as.p;
        if ((size_t)p.seg >= segments || p.off >= (1UL<<47)) return CVM_ADDRESS;
        snos_put_word(dst+8,((unsigned long)p.seg<<47) | p.off);
        memset(dst+16,0,16);
        snos_put_word(dst+32,1UL<<63);
    } else {
        if (x->kind != CVM_FELT) return CVM_OPERAND;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        for (int k = 0; k < 4; ++k) snos_put_word(dst+8+8*k,x->as.f.limb[k]);
#else
        memcpy(dst+8,x->as.f.limb,32);
#endif
    }
    snos_put_word(dst,key);
    return CVM_OK;
}
#endif
