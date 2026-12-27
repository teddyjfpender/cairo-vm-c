#include <assert.h>
#include <stdlib.h>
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
    for (i = 0; i < CVM_RESULTS; ++i) v->results->kind[i] = CVM_POSEIDON;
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
    for (i = 0; i < CVM_RESULTS; ++i) assert(v->results->kind[i] == CVM_NONE);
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

/* Compare the direct build with a caller-supplied return, including a
 * terminal immediate that changes how the preceding word is planned. */
static void class_image(void)
{
    Felt code[4] = {{{0x480680017fff8000UL,0,0,0}},{{17,0,0,0}},
                    {{0x208b7fff7fff7ffeUL,0,0,0}},{{0,0,0,0}}};
    CvmProgram *a, *b;
    size_t n, i;
    for (n = 1; n <= 3; ++n) {
        Felt save = code[n];
        a = cvm_class_program(code,n);
        code[n] = code[2];
        b = cvm_program(code,n+1);
        code[n] = save;
        assert(a && b && a->count == n+1 && b->count == a->count);
        for (i = 0; i < a->count; ++i) {
            assert(a->image[i].kind == CVM_FELT);
            assert(!memcmp(&a->image[i].as.f,&b->image[i].as.f,sizeof(Felt)));
            assert(a->plan[i].valid == b->plan[i].valid);
            assert(a->plan[i].kind == b->plan[i].kind);
            assert(a->plan[i].argument == b->plan[i].argument);
        }
        cvm_program_free(a);
        cvm_program_free(b);
    }
    assert(!cvm_class_program(code,0));
    assert(!cvm_class_program(code,(size_t)-1));
    memset(code,255,sizeof code);
    assert(!cvm_class_program(code,1));
}

/* The sentinel itself must fit the chosen index width. A program
 * with just one word can still carry more than 65535 hint rows. */
static void hint_width(const CvmProgram *p)
{
    CvmHint *rows;
    CvmHints *h;
    size_t i, n;
    rows = calloc(65536UL,sizeof *rows);
    assert(rows);
    for (i = 0; i < 65536UL; ++i) rows[i].kind = CVM_SYSCALL;
    for (n = 65535UL; n <= 65536UL; ++n) {
        h = cvm_plan_hints(p,rows,n);
        assert(h && CVM_BOUND(h,0) == 0 && CVM_BOUND(h,1) == n);
        assert(h->ops[0] == OP_HINT && h->ops[1] == CVM_PLAIN);
        assert(!h->direct[n-1] && h->hints[n-1].kind == CVM_SYSCALL);
        cvm_hints_free(h);
    }
    free(rows);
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
    class_image();
    hint_width(p);
    cleared(p);
    large(p);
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
