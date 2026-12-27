#include <assert.h>
#include <string.h>
#include "internal.h"
#include "circuit.h"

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
    v->segments[3].cap = 7;                     /* as after a hint that asks for less */
    cvm_clear(v, 2, 20);
    assert(!v->pairs->valid && !v->pairs->prefix.valid);
    for (i = 0; i < CVM_RESULTS; ++i) assert(v->results[i].kind == CVM_NONE);
    for (i = 0; i < v->count; ++i) {
        s = v->segments+i;
        assert(s->used == fresh->segments[i].used && s->builtin == fresh->segments[i].builtin);
        assert(s->cap == fresh->segments[i].cap);
        assert(s->arena_info == fresh->segments[i].arena_info && !s->signatures);
        if (i) assert(!memcmp(s->data, fresh->segments[i].data, s->cap*sizeof *s->data));
    }
    /* Every other field, also one that is added later. */
    assert(!memcmp(v, &was, sizeof was));
    cvm_free(v);
    cvm_free(fresh);
}

/* Segment 1 may grow to its 20 cells, no other. */
static int widen(void *context, long seg, size_t off)
{
    Cvm *v = context;
    if (seg != 1 || off >= 20) return 0;
    v->segments[1].cap = 20;
    return 1;
}

/* Each way to write asks for room once and then does all of its work. */
static void growing(const CvmProgram *p)
{
    const size_t sizes[] = {2,20};
    const CvmAddr zero = {0,2};
    CvmAddr at = {1,5};
    CvmValue y, x = {CVM_FELT,{{{7,0,0,0}}}};
    Segment *s;
    Cvm *v;
    size_t changes = 0;
    v = cvm_new(p,sizes,2,0);
    assert(v && !cvm_circuit_reserve(v,1));
    s = v->segments+1;
    s->cap = 1;
    assert(cvm_check(v,at,&x) == CVM_LIMIT && cvm_write(v,at,x) == CVM_LIMIT);
    assert(cvm_write_gate(v,at,&x,&changes,9) == CVM_LIMIT && !changes && !s->used);
    v->grow = widen;
    v->grow_context = v;
    assert(!cvm_check(v,at,&x) && s->cap == 20 && !s->used);
    s->cap = 1;
    assert(!cvm_write(v,at,x) && s->cap == 20 && s->used == 6);
    s->cap = 6;
    at.off = 7;
    assert(!cvm_write_gate(v,at,&x,&changes,9) && s->used == 8);
    assert(changes == 1 && SAME(v->undo->addr,at) && v->undo->used == 6);
    y = cvm_read(v,at);
    assert(cvm_equal(&x,&y));
    /* A value that is refused stays so when there is room for it. */
    s->cap = 8;
    at.off = 8;
    x.as.f.limb[3] = ~0UL;
    assert(cvm_write(v,at,x) == CVM_OPERAND && s->used == 8);
    x.as.f.limb[3] = 0;
    s->cap = 8;
    assert(cvm_write_gate(v,at,&x,&changes,1) == CVM_LIMIT && *v->full == CVM_FULL_GATES);
    assert(s->used == 8 && changes == 1);
    at.off = 20;
    assert(cvm_check(v,at,&x) == CVM_LIMIT && cvm_write(v,at,x) == CVM_LIMIT && *v->full == 1);
    assert(cvm_write_gate(v,at,&x,&changes,9) == CVM_LIMIT && changes == 1 && s->used == 8);
    assert(cvm_write(v,zero,x) == CVM_LIMIT && !*v->full);
    cvm_free(v);
}

/* Sparse writes in a large reservation must have the same initial and
 * reset contents on both allocation paths. */
static void large(const CvmProgram *p)
{
    size_t caps[] = {1, 262144};
    CvmAddr at = {1,0};
    Cvm *v = cvm_new(p,caps,2,0);
    CvmValue x, got;
    Felt f = {{7,0,0,0}};
    assert(v);
    x.kind = CVM_FELT;
    x.as.f = f;
    at.off = caps[1]-1;
    assert(!cvm_write(v,at,x));
    got = cvm_read(v,at);
    assert(got.kind == CVM_FELT && got.as.f.limb[0] == 7);
    at.off = 32768;
    assert(cvm_read(v,at).kind == CVM_EMPTY);
    cvm_reset(v);
    at.off = caps[1]-1;
    assert(cvm_read(v,at).kind == CVM_EMPTY);
    x.as.f.limb[0] = 8;
    assert(!cvm_write(v,at,x));
    got = cvm_read(v,at);
    assert(got.kind == CVM_FELT && got.as.f.limb[0] == 8);
    cvm_free(v);
}

int main(void)
{
    CvmProgram *p;
    Cvm *a, *b;
    Felt code = {{0,0,0,0}};
    const Felt prime = {{1,0,0,0x0800000000000011UL}};
    CvmAddr dst = {0,0};
    CvmValue x;
    size_t sizes[] = {2, 20};
    p = cvm_program(&code, 1);
    assert(p);
    cleared(p);
    large(p);
    a = cvm_new(p, sizes, 2, 0);
    b = cvm_new(p, sizes, 2, 0);
    assert(a && b);
    growing(p);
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
    /* The largest felt, then the field prime and more, which are none. */
    dst.seg = 1;
    dst.off = 17;
    x.kind = CVM_FELT;
    x.as.f = prime;
    assert(cvm_write(a, dst, x) == CVM_OPERAND);
    x.as.f.limb[3] = 0x0fffffffffffffffUL;
    assert(cvm_write(a, dst, x) == CVM_OPERAND);
    x.as.f = prime;
    x.as.f.limb[0] = 0;
    assert(cvm_write(a, dst, x) == CVM_OK);
    cvm_free(a);
    cvm_free(b);
    cvm_program_free(p);
    return 0;
}
