/* The VM keeps all segments in one block, where AddressSanitizer cannot see
 * a step from one segment into the next. Only for fuzzing, give each segment
 * a block of its own. The Makefile renames the three functions of store.c. */
#include <stdlib.h>
#include "internal.h"

Cvm *packed_new(const CvmProgram *p, const size_t *caps, size_t n, unsigned ext);
CvmError packed_shape(Cvm *v, const CvmProgram *p, const size_t *caps);
void packed_free(Cvm *v);

static void drop(Cvm *v)
{
    size_t i;
    for (i = 0; i < v->count; ++i) {
        free(v->segments[i].data);
        v->segments[i].data = NULL;
    }
}

static int guard(Cvm *v, const size_t *caps)
{
    size_t i, cap;
    for (i = 0; i < v->count; ++i) v->segments[i].data = NULL;
    for (i = 0; i < v->count; ++i) {
        cap = caps[i]-v->segments[i].used;
        if (!cap) continue;
        v->segments[i].data = calloc(cap,sizeof(CvmValue));
        if (!v->segments[i].data) { drop(v); return 0; }
    }
    return 1;
}

void cvm_free(Cvm *v)
{
    if (!v) return;
    drop(v);
    packed_free(v);
}

Cvm *cvm_new(const CvmProgram *p, const size_t *caps, size_t n, unsigned ext)
{
    Cvm *v;
    v = packed_new(p,caps,n,ext);
    if (!v || guard(v,caps)) return v;
    packed_free(v);
    return NULL;
}

CvmError cvm_shape(Cvm *v, const CvmProgram *p, const size_t *caps)
{
    CvmValue **old;
    CvmError e;
    size_t i;
    old = malloc(v->count*sizeof *old);
    if (!old) return CVM_LIMIT;
    for (i = 0; i < v->count; ++i) old[i] = v->segments[i].data;
    e = packed_shape(v,p,caps); /* changes nothing if it fails */
    for (i = 0; !e && i < v->count; ++i) free(old[i]);
    free(old);
    return e || guard(v,caps) ? e : CVM_LIMIT;
}
