#include <assert.h>
#include "cvm.h"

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
