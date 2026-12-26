#ifndef CVM_COMPILER_H
#define CVM_COMPILER_H
#include <stdio.h>
#include "runner.h"

/* A narrow compiler JSON reader for the standalone example.
 * On success the caller owns code. No references into the input survive. */
typedef struct {
    Felt *code;
    size_t words;
    CvmBuiltin names[CVM_DECLARATIONS];
    CvmConfig cfg;
} Image;

int read_image(FILE *in, Image *out, int proof);
#endif
