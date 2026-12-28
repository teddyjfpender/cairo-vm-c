#ifndef CVM_PACKED_H
#define CVM_PACKED_H
#include <string.h>
#include "cvm.h"

/* The tag is part of limb 3. Zeroed pages are holes. Biasing a felt's
 * high limb by one cannot reach ULONG_MAX: it was at most 2^59 + 17.
 * Pointers reserve ULONG_MAX and carry the exact signed segment bits.
 * Always undo the bias before passing a number to a field operation. */
typedef char cvm_cell_is_32_bytes[sizeof(Felt) == 32 ? 1 : -1];

static Felt packed_pointer(CvmAddr a)
{
    Felt x;
    memcpy(x.limb,&a.seg,sizeof a.seg);
    x.limb[1] = a.off;
    x.limb[2] = 0;
    x.limb[3] = ULONG_MAX;
    return x;
}

static CvmAddr packed_address(const Felt *x)
{
    CvmAddr a;
    memcpy(&a.seg,x->limb,sizeof a.seg);
    a.off = x->limb[1];
    return a;
}

static Felt packed_number(Felt f)
{
    ++f.limb[3];
    return f;
}

static Felt packed_as_felt(Felt x)
{
    --x.limb[3];
    return x;
}
#endif
