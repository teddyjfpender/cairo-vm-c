#ifndef CVM_TOUCH_H
#define CVM_TOUCH_H
#include "internal.h"

/* Which cells of one machine its program has touched. seen has one byte for
 * each cell that cvm_new reserved, count and whole one entry per segment.
 * count is maintained for segments after the stack, which is counted
 * once at the end of the call. whole marks segments of which every cell counts as touched. */
typedef struct {
    unsigned char *seen;
    size_t *count;
    unsigned char *whole;
} CvmTouch;

/* Where the cells of segment s begin in CvmTouch.seen. All segments lie in one
 * block of memory, except in fuzz builds, see fuzz/guard.c. */
#ifdef CVM_OWN_BLOCKS
size_t cvm_cells_before(const Cvm *v, const Segment *s);
#endif

/* Mark a checked indirect target. Builtins and program cells do not add holes. */
void cvm_touch_cell(const Cvm *v, CvmTouch *t, CvmAddr a);

/* In untraced workers mark successful guarded steps as they execute.
 * The remaining *done - *skipped register rows are in original order. */
CvmError cvm_meter_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                          size_t budget, const CvmAddr *stop, CvmRegs *rows,
                          size_t *done, CvmTouch *touch, size_t *skipped);

/* Add the cells of n finished steps. */
CvmError cvm_touch_rows(const Cvm *v, CvmTouch *t, const CvmRegs *rows, size_t n);
/* The holes of a finished run, whose first args stack cells were its entry
 * arguments. Clears t for the next run, except whole. */
CvmWord cvm_touch_holes(const Cvm *v, CvmTouch *t, size_t args);
#endif
