#include "decode.h"
#include <limits.h>

#if ULONG_MAX < 0xffffffffffffffffUL || SHRT_MIN > -32768
#error "The Lean host64 profile requires an LP64 target with signed 16-bit offsets"
#endif

static int one_hot_or_zero(unsigned x)
{
    return (x & (x - 1)) == 0;
}

/* CairoVM/Decode/Rules.lean. Offset validity for immediate addressing
 * belongs to operand evaluation, not the wire format. */
int cvm_decode(CvmInsn *d, unsigned long lo, unsigned long hi)
{
    unsigned f, source, pc, opcode;
    if (hi > 1) return 0;
    f = (unsigned)(lo >> 48);
    d->dst = (short)((int)(lo & 65535) - 32768);
    d->op0 = (short)((int)((lo >> 16) & 65535) - 32768);
    d->op1 = (short)((int)((lo >> 32) & 65535) - 32768);
    d->dst_fp = f & 1;
    d->op0_fp = (f >> 1) & 1;
    d->source = (unsigned char)(source = (f >> 2) & 7);
    d->res = (f >> 5) & 3;
    d->pc = (unsigned char)(pc = (f >> 7) & 7);
    d->ap = (f >> 10) & 3;
    d->opcode = (unsigned char)(opcode = (f >> 12) & 7);
    d->ext = (unsigned char)((hi << 1) | (f >> 15));
    if (!(f | hi)) return 1;    /* passes all that follows. Most are small constants */
    if (!one_hot_or_zero(source) || !one_hot_or_zero(pc) ||
        !one_hot_or_zero(opcode) || d->res == 3 || d->ap == 3 ||
        (d->pc == 4 && d->res)) return 0;
    if (d->ext == 1 || d->ext == 2)
        return d->opcode == 0 && d->source >= 2 && d->res == 0 &&
               d->pc == 0 && d->ap != 1;
    if (d->ext == 3)
        return d->res != 0 && d->source != 0 && d->pc == 0 &&
               d->opcode == 4 && d->ap != 1;
    if (d->opcode == 1)
        return !d->ap && !d->dst && d->op0 == 1 &&
               !d->dst_fp && !d->op0_fp;
    if (d->opcode == 2)
        return d->dst == -2 && d->op1 == -1 && d->dst_fp &&
               d->source == 2 && d->res == 0 && d->pc == 1;
    return 1;
}

/* Additional v4 instruction set gate. Input has already passed the
 * v3.2 wire decoder, including CALL, RET and extension constraints. */
int cvm_supported(const CvmInsn *d)
{
    int dummy0, dummy_dst, reg;
    if (d->source == 1 && d->op1 != 1) return 0;
    if (d->ext) return 1;
    dummy0 = d->op0_fp && d->op0 == -1;
    dummy_dst = d->dst_fp && d->dst == -1;
    reg = d->source > 1;
    switch (d->opcode) {
    case 1: return !d->res && ((d->pc == 2 && d->source == 1) ||
                               (d->pc == 1 && reg));
    case 2: return dummy0 && !d->ap;
    case 4:
        if (d->pc || d->ap == 1) return 0;
        return d->res ? d->source != 0 : (!d->source || dummy0);
    }
    if (d->res) return 0;
    if (d->pc == 0)
        return dummy0 && dummy_dst && d->ap == 1 && d->source;
    if (d->ap == 1) return 0;
    if (d->pc == 4) return dummy0 && d->source == 1;
    if (!dummy_dst) return 0;
    if (d->pc == 2) return dummy0 && d->source;
    return !d->source || (dummy0 && reg);
}
