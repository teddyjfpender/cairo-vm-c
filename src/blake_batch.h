#ifndef CVM_BLAKE_BATCH_H
#define CVM_BLAKE_BATCH_H

#if defined(CVM_USE_SIMD)
/* A test can ask for more lanes than the target has. */
#if defined(CVM_BLAKE_WIDTH)
#elif defined(__AVX512F__)
#define CVM_BLAKE_WIDTH 16
#elif defined(__AVX2__)
#define CVM_BLAKE_WIDTH 8
#else
#define CVM_BLAKE_WIDTH 4
#endif

/* AVX-512 has a four-row kernel for short batches. AVX2 needs
 * three live lanes to pay for the transpose on short batches. */
#if CVM_BLAKE_WIDTH >= 8
#if CVM_BLAKE_WIDTH == 16
#define CVM_BLAKE_MIN 2
#else
#define CVM_BLAKE_MIN 3
#endif
/* One independent, already validated compression per populated lane. */
typedef struct {
    unsigned h[CVM_BLAKE_WIDTH][8], m[CVM_BLAKE_WIDTH][16];
    unsigned count[CVM_BLAKE_WIDTH], final[CVM_BLAKE_WIDTH];
} CvmBlakeBlocks;

void cvm_blake_blocks(CvmBlakeBlocks *blocks, int active);
#else
#define CVM_BLAKE_MIN CVM_BLAKE_WIDTH
#endif
#endif
#endif
