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
        {
            CvmHints *empty = cvm_hints(a,NULL,0);
            assert(empty && b->plain_ops && !a->plain_ops);
            assert(!memcmp(empty->ops,b->plain_ops,b->count+1));
            cvm_hints_free(empty);
        }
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

/* Run the final hint from the second word on either side of the
 * compact limit. Truncating an endpoint would skip the comparison. */
static void hint_width(void)
{
    static const Felt code[2] = {{{0,0,0,0}},{{0x208b7fff7fff7ffeUL,0,0,0}}};
    static const size_t caps[2] = {2,4};
    CvmProgram *p = cvm_program(code,2);
    CvmHint *rows;
    CvmHints *h;
    CvmRegs start, row;
    CvmHost host;
    CvmValue x;
    CvmAddr a;
    Cvm *v;
    size_t i, n, done;
    int mode;
    memset(&host,0,sizeof host);
    memset(&start,0,sizeof start);
    start.pc.off = 1;
    start.ap = start.fp = 2;
    rows = calloc(65536UL,sizeof *rows);
    assert(p && rows);
    for (i = 0; i < 65536UL; ++i) {
        rows[i].kind = CVM_LT;
        rows[i].args[0].kind = rows[i].args[1].kind = CVM_IMM;
    }
    for (n = 65535UL; n <= 65536UL; ++n) {
        rows[n-1].pc = 1;
        rows[n-1].args[1].imm.limb[0] = 1;
        h = cvm_hints(p,rows,n);
        assert(h && CVM_BOUND(h,1) == n-1 && CVM_BOUND(h,2) == n);
        assert(h->ops[1] == OP_HINT && h->ops[2] == CVM_PLAIN);
        for (mode = 0; mode < 3; ++mode) {
            v = cvm_new(p,caps,2,0);
            assert(v);
            memset(&x,0,sizeof x);
            x.kind = CVM_PTR;
            x.as.p.seg = a.seg = 1;
            a.off = 0;
            assert(!cvm_write(v,a,x));
            x.as.p.seg = 0;
            x.as.p.off = 2;
            a.off = 1;
            assert(!cvm_write(v,a,x));
            cvm_start(v,start);
            assert(!cvm_run_hinted(v,h,&host,1,NULL,mode == 1 ? NULL : &row,&done,mode != 0));
            assert(done == 1 && v->r.pc.off == 2 && !v->r.pc.seg);
            if (mode != 1) assert(row.pc.off == 1 && row.fp == 2 && row.ap == 2);
            a.off = 2;
            x = cvm_read(v,a);
            assert(x.kind == CVM_FELT && x.as.f.limb[0] == 1);
            cvm_free(v);
        }
        cvm_hints_free(h);
        rows[n-1].pc = 0;
        rows[n-1].args[1].imm.limb[0] = 0;
    }
    free(rows);
    cvm_program_free(p);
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
    hint_width();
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
