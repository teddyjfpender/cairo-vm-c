/* Private to the fixed PIE layout. Split only Pedersen (segment 3).
 * Each row depends exclusively on its two inputs. A slice shares the
 * immutable cell array and window table but owns all mutable VM scratch.
 * Do not apply this transformation to cross-segment builtins. */
#ifndef SNOS_VERIFY_H
#define SNOS_VERIFY_H
#include "../src/internal.h"
#include <pthread.h>
#include <stdlib.h>

enum { SNOS_CHECK_LIMIT = 4 };
typedef struct {
    Segment segment;
    const CvmPedersenTable *table;
    CvmError status;
    int started;
    pthread_t thread;
} SnosRange;
typedef struct {
    size_t count;
    SnosRange ranges[SNOS_CHECK_LIMIT];
} SnosChecks;

static void *check_range(void *arg) {
    SnosRange *r = arg;
    PairMemo memo = {0};
    Segment segments[4] = {[3]=r->segment};
    Cvm view = {.segments=segments,.count=4,.pairs=&memo,.table=r->table};
    CvmAddr end;
    r->status = cvm_validate(&view,3,&end);
    if (!r->status && (end.seg != 3 || end.off != r->segment.cap))
        r->status = CVM_BUILTIN;
    return NULL;
}

/* The original validator remains the fallback for small, malformed,
 * and partial layouts. The last output may be implicit, exactly as in
 * cvm_validate. No alignment padding or unverified suffix is accepted. */
static void check_begin(SnosChecks *checks, const Cvm *vm, size_t workers) {
    checks->count = 0;
    if (workers < 2 || workers > SNOS_CHECK_LIMIT || vm->count <= 3) return;
    const Segment *s = vm->segments+3;
    if (s->builtin != CVM_PEDERSEN || !s->data || s->cap % 3 ||
        s->used > s->cap || s->cap-s->used > 1 || s->cap/3 < workers) return;
    size_t rows = s->cap/3;
    for (size_t i = 0; i < workers; ++i) {
        size_t first = 3*(rows*i/workers);
        size_t end = 3*(rows*(i+1)/workers);
        SnosRange *r = checks->ranges+i;
        r->segment = (Segment){.data=s->data+first,.cap=end-first,
            .used=(end < s->used ? end : s->used)-first,.builtin=CVM_PEDERSEN};
        r->table = vm->table;
        r->started = !pthread_create(&r->thread,NULL,check_range,r);
        if (!r->started) check_range(r);
    }
    checks->count = workers;
}

/* Join even after an earlier VM failure. Return errors in segment order. */
static CvmError check_finish(SnosChecks *checks, CvmAddr *end) {
    size_t length = 0;
    CvmError status = CVM_OK;
    for (size_t i = 0; i < checks->count; ++i) {
        SnosRange *r = checks->ranges+i;
        if (r->started && pthread_join(r->thread,NULL)) abort();
        if (!status) status = r->status;
        length += r->segment.cap;
    }
    if (!status) *end = (CvmAddr){3,length};
    return status;
}
#endif
