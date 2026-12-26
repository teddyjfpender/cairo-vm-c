#ifndef FUZZ_INPUT_H
#define FUZZ_INPUT_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "felt.h"

/* The bytes of one input, read as a list of choices. Past the end every
 * choice is zero, so each input is valid and a shorter one is simpler. */
typedef struct { const unsigned char *data; size_t left; } Input;

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

/* A broken promise. The message is for the person who reads the report. */
#define PROMISE(c, text) do { if (!(c)) { \
    fprintf(stderr,"%s:%d: broken promise: %s\n",__FILE__,__LINE__,text); \
    abort(); } } while (0)

unsigned byte(Input *in);
unsigned below(Input *in, unsigned n);
unsigned long bytes(Input *in, int n);
/* Pseudo-random filler where the exact values matter less than their number. */
unsigned long mix(unsigned long *seed);
Felt small(unsigned long n);
/* Field elements, mostly close to a value where some carry, borrow, width
 * or comparison changes: 0, p, p/2 and the powers of two. */
Felt value(Input *in);
/* Keep the low bits, for operands with a width limit. */
Felt narrow(Felt x, unsigned bits);
#endif
