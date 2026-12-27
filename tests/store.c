#include <assert.h>
#include <string.h>
#include "internal.h"

/* cvm_clear leaves what a new machine has, whatever the last program did, except for what
 * the owner of the machine gave it. */
static void cleared(const CvmProgram *p)
{
    static const size_t sizes[] = {2, 20, 20, 20};
    Cvm was, *v, *fresh;
    Segment *s;
    size_t i;
    v = cvm_new(p, sizes, 4, 0);
    fresh = cvm_new(p, sizes, 4, 0);
    assert(v && fresh);
    memcpy(&was, v, sizeof was);
    memset(&v->r, 0x5a, sizeof v->r);
    v->excluded_arc = 1;
    v->constant_next.seg = 2;
    v->constant_next.off = 5;
    v->point_index = 3;
    v->blakes = 4;
    v->pairs->valid = ~0UL;
    v->pairs->prefix.valid = 1;
    for (i = 0; i < CVM_RESULTS; ++i) v->results[i].kind = CVM_POSEIDON;
    for (i = 1; i < v->count; ++i) {
        s = v->segments+i;
        memset(s->data, 0x5a, s->cap*sizeof *s->data);
        s->used = s->cap;
        if (i < 2) continue;
        s->builtin = i == 2 ? CVM_ARENA : CVM_PEDERSEN;
        s->arena_info = 3;
    }
    cvm_clear(v);
    assert(!v->pairs->valid && !v->pairs->prefix.valid);
    for (i = 0; i < CVM_RESULTS; ++i) assert(v->results[i].kind == CVM_NONE);
    for (i = 0; i < v->count; ++i) {
        s = v->segments+i;
        assert(s->used == fresh->segments[i].used && s->builtin == fresh->segments[i].builtin);
        assert(s->arena_info == fresh->segments[i].arena_info && !s->signatures);
        if (i) assert(!memcmp(s->data, fresh->segments[i].data, s->cap*sizeof *s->data));
    }
    /* Every other field, also one that is added later. */
    assert(!memcmp(v, &was, sizeof was));
    cvm_free(v);
    cvm_free(fresh);
}

int main(void)
{
    CvmProgram *p;
    Cvm *a, *b;
    Felt code = {{0,0,0,0}};
    CvmAddr dst = {0,0};
    CvmValue x;
    size_t sizes[] = {2, 20};
    p = cvm_program(&code, 1);
    assert(p);
    cleared(p);
    a = cvm_new(p, sizes, 2, 0);
    b = cvm_new(p, sizes, 2, 0);
    assert(a && b);
    x.kind = CVM_FELT;
    x.as.f = code;
    assert(cvm_write(a, dst, x) == CVM_OK);
    x.kind = CVM_PTR;
    x.as.p = dst;
    assert(cvm_write(a, dst, x) == CVM_CONFLICT);
    dst.off++;
    assert(cvm_write(a, dst, x) == CVM_OK);
    assert(cvm_read(b, dst).kind == CVM_EMPTY);
    assert(cvm_size(a, 0) == 2 && cvm_size(b, 0) == 1);
    dst.seg = 1;
    dst.off = 19;
    assert(cvm_write(a, dst, x) == CVM_OK);
    assert(cvm_write(a, dst, x) == CVM_OK);
    x.as.p.seg = -1;
    assert(cvm_write(a, dst, x) == CVM_CONFLICT);
    dst.off = 18;
    assert(!cvm_read(a, dst).kind);
    dst.off = 20;
    assert(cvm_write(a, dst, x) == CVM_LIMIT);
    dst.seg = -1;
    assert(cvm_write(a, dst, x) == CVM_ADDRESS);
    cvm_free(a);
    cvm_free(b);
    cvm_program_free(p);
    return 0;
}
