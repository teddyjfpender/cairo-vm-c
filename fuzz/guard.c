/* The VM keeps all segments in one block, where AddressSanitizer cannot see
 * a step from one segment into the next. Only for fuzzing, give each segment
 * a block of its own. The Makefile renames the two functions of store.c. */
#include <stdlib.h>
#include "internal.h"

Cvm *packed_new(const CvmProgram *p, const size_t *caps, size_t n, unsigned ext);
void packed_free(Cvm *v);

void cvm_free(Cvm *v)
{
    size_t i;
    if (!v) return;
    for (i = 0; i < v->count; ++i) free(v->segments[i].data);
    packed_free(v);
}

Cvm *cvm_new(const CvmProgram *p, const size_t *caps, size_t n, unsigned ext)
{
    Cvm *v;
    size_t i, cap;
    v = packed_new(p,caps,n,ext);
    if (!v) return NULL;
    for (i = 0; i < n; ++i) v->segments[i].data = NULL;
    for (i = 0; i < n; ++i) {
        cap = caps[i]-v->segments[i].used;
        if (!cap) continue;
        v->segments[i].data = calloc(cap,sizeof(CvmValue));
        if (!v->segments[i].data) { cvm_free(v); return NULL; }
    }
    return v;
}
