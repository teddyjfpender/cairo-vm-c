#ifndef CVM_PRODUCT_ADX_H
#define CVM_PRODUCT_ADX_H
/* Exact 256 x 256 -> 512 bits. Shared by canonical and Montgomery
 * reduction. The functions fill a caller-local eight-word result
 * before the caller writes through any aliased destination. */
#include "felt.h"

#if defined(CVM_USE_INT128) && defined(__x86_64__) && \
    defined(__ADX__) && defined(__BMI2__) && \
    defined(__GNUC__) && defined(__OPTIMIZE__) && !defined(CVM_NO_ASM)
#define CVM_HAVE_ADX_PRODUCT 1

/* Local consumers, such as the Poseidon partial rounds, can keep
 * intermediate operands in registers instead of materializing a Felt.
 * Clang takes memory whenever it may, and would first copy each operand
 * to the stack. So it reads them where they are. */
#if defined(CVM_ADX_REG_INPUTS) && !defined(__clang__)
#define ADX_IN "rm"
#else
#define ADX_IN "m"
#endif

/* After the first row, add a word times b to four words at offset i.
 * CF carries the low halves, OF the high halves. Neither carry leaves
 * the five-word sum. The unshifted new row is < R^5 - R^4, and the
 * four old words are < R^4. Each block starts a fresh carry chain and
 * declares every read and clobber. See tools/lean_residue.lean. */
#define ADDROW(i,w,x,y,z,last) \
    __asm__( \
        "movq %[a], %%rdx\n\t" \
        "xorq %[end], %[end]\n\t" \
        "mulxq %[b0], %[l], %[h]\n\t" \
        "adcxq %[l], %[s0]\n\t" \
        "adoxq %[h], %[s1]\n\t" \
        "mulxq %[b1], %[l], %[h]\n\t" \
        "adcxq %[l], %[s1]\n\t" \
        "adoxq %[h], %[s2]\n\t" \
        "mulxq %[b2], %[l], %[h]\n\t" \
        "adcxq %[l], %[s2]\n\t" \
        "adoxq %[h], %[s3]\n\t" \
        "mulxq %[b3], %[l], %[h]\n\t" \
        "adcxq %[l], %[s3]\n\t" \
        "adoxq %[h], %[end]\n\t" \
        "adcq $0, %[end]" \
        : [s0] "+&r"(w), [s1] "+&r"(x), [s2] "+&r"(y), [s3] "+&r"(z), \
          [end] "=&r"(last), [l] "=&r"(l), [h] "=&r"(h) \
        : [a] ADX_IN(a->limb[i]), [b0] ADX_IN(b->limb[0]), [b1] ADX_IN(b->limb[1]), \
          [b2] ADX_IN(b->limb[2]), [b3] ADX_IN(b->limb[3]) : "cc", "rdx")

static __inline__ __attribute__((always_inline))
void cvm_mul_words(unsigned long r[8], const Felt *a, const Felt *b)
{
    unsigned long t0, t1, t2, t3, t4, t5, t6, t7, l, h;
    __asm__(
        "movq %[a], %%rdx\n\t"
        "mulxq %[b0], %[t0], %[t1]\n\t"
        "mulxq %[b1], %[l], %[t2]\n\t"
        "addq %[l], %[t1]\n\t"
        "mulxq %[b2], %[l], %[t3]\n\t"
        "adcq %[l], %[t2]\n\t"
        "mulxq %[b3], %[l], %[t4]\n\t"
        "adcq %[l], %[t3]\n\t"
        "adcq $0, %[t4]"
        : [t0] "=&r"(t0), [t1] "=&r"(t1), [t2] "=&r"(t2),
          [t3] "=&r"(t3), [t4] "=&r"(t4), [l] "=&r"(l)
        : [a] ADX_IN(a->limb[0]), [b0] ADX_IN(b->limb[0]), [b1] ADX_IN(b->limb[1]),
          [b2] ADX_IN(b->limb[2]), [b3] ADX_IN(b->limb[3]) : "cc", "rdx");
    ADDROW(1,t1,t2,t3,t4,t5);
    ADDROW(2,t2,t3,t4,t5,t6);
    ADDROW(3,t3,t4,t5,t6,t7);
    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3;
    r[4] = t4; r[5] = t5; r[6] = t6; r[7] = t7;
}

static __inline__ __attribute__((always_inline))
void cvm_square_words(unsigned long r[8], const Felt *a)
{
    unsigned long t0, t1, t2, t3, t4, t5, t6, t7, l, h;

    /* Six cross products occupying columns 1 through 6. */
    __asm__(
        "movq %[a0], %%rdx\n\t"
        "mulxq %[a1], %0, %1\n\t"
        "mulxq %[a2], %6, %2\n\t"
        "addq %6, %1\n\t"
        "mulxq %[a3], %6, %3\n\t"
        "adcq %6, %2\n\t"
        "adcq $0, %3\n\t"
        "movq %[a1], %%rdx\n\t"
        "xorq %4, %4\n\t"
        "mulxq %[a2], %6, %7\n\t"
        "adcxq %6, %2\n\t"
        "adoxq %7, %3\n\t"
        "mulxq %[a3], %6, %7\n\t"
        "adcxq %6, %3\n\t"
        "adoxq %7, %4\n\t"
        "adcq $0, %4\n\t"
        "movq %[a2], %%rdx\n\t"
        "mulxq %[a3], %6, %5\n\t"
        "addq %6, %4\n\t"
        "adcq $0, %5"
        : "=&r"(t1), "=&r"(t2), "=&r"(t3), "=&r"(t4), "=&r"(t5),
          "=&r"(t6), "=&r"(l), "=&r"(h)
        : [a0] ADX_IN(a->limb[0]), [a1] ADX_IN(a->limb[1]),
          [a2] ADX_IN(a->limb[2]), [a3] ADX_IN(a->limb[3])
        : "cc", "rdx");
    /* Double off-diagonals with CF while adding squares with OF. */
    __asm__(
        "xorq %7, %7\n\t"
        "movq %[a0], %%rdx\n\t"
        "mulxq %%rdx, %0, %9\n\t"
        "adcxq %1, %1\n\t"
        "adoxq %9, %1\n\t"
        "movq %[a1], %%rdx\n\t"
        "mulxq %%rdx, %8, %9\n\t"
        "adcxq %2, %2\n\t"
        "adoxq %8, %2\n\t"
        "adcxq %3, %3\n\t"
        "adoxq %9, %3\n\t"
        "movq %[a2], %%rdx\n\t"
        "mulxq %%rdx, %8, %9\n\t"
        "adcxq %4, %4\n\t"
        "adoxq %8, %4\n\t"
        "adcxq %5, %5\n\t"
        "adoxq %9, %5\n\t"
        "movq %[a3], %%rdx\n\t"
        "mulxq %%rdx, %8, %9\n\t"
        "adcxq %6, %6\n\t"
        "adoxq %8, %6\n\t"
        "adcxq %7, %7\n\t"
        "adoxq %9, %7"
        : "=&r"(t0), "+&r"(t1), "+&r"(t2), "+&r"(t3),
          "+&r"(t4), "+&r"(t5), "+&r"(t6), "=&r"(t7),
          "=&r"(l), "=&r"(h)
        : [a0] ADX_IN(a->limb[0]), [a1] ADX_IN(a->limb[1]),
          [a2] ADX_IN(a->limb[2]), [a3] ADX_IN(a->limb[3])
        : "cc", "rdx");
    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3;
    r[4] = t4; r[5] = t5; r[6] = t6; r[7] = t7;
}
#undef ADDROW
#undef ADX_IN
#endif
#endif
