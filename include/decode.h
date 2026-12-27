#ifndef CVM_DECODE_H
#define CVM_DECODE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Numbers mirror the wire fields. An immediate is a separate word. */
typedef struct {
    short dst, op0, op1;
    unsigned char dst_fp, op0_fp, source, res, pc, ap, opcode, ext;
} CvmInsn;

/* Decode the low and high limbs of an unreduced unsigned 128-bit word.
 * The caller must first reject any nonzero limb above these two. */
int cvm_decode(CvmInsn *out, unsigned long lo, unsigned long hi);
int cvm_supported(const CvmInsn *d);
#ifdef __cplusplus
}
#endif
#endif
