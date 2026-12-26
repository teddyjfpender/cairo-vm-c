#ifndef CVM_TOUCH_H
#define CVM_TOUCH_H
#include "internal.h"

/* Which cells of one machine its program has touched. seen has one byte for
 * each cell that cvm_new reserved, count and whole one entry per segment.
 * whole marks segments of which every cell counts as touched. */
typedef struct {
    unsigned char *seen;
    size_t *count;
    unsigned char *whole;
} CvmTouch;

/* Add the cells of n finished steps. */
CvmError cvm_touch_rows(const Cvm *v, CvmTouch *t, const CvmRegs *rows, size_t n);
/* The holes of a finished run, whose first args stack cells were its entry
 * arguments. Clears t for the next run, except whole. */
CvmWord cvm_touch_holes(const Cvm *v, CvmTouch *t, size_t args);
#endif
