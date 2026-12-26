#include <assert.h>
#include <string.h>
#include "encode.h"

static unsigned char bytes[160];

static CvmError receive(void *ctx, const unsigned char *data, size_t n)
{
    size_t *used;
    used = ctx;
    if (n > sizeof bytes-*used) return CVM_LIMIT;
    memcpy(bytes+*used,data,n);
    *used += n;
    return CVM_OK;
}

int main(void)
{
    Felt code[] = {{{5,0,0,0}}};
    size_t caps[] = {1,8,0};
    CvmProgram *p;
    Cvm *v;
    CvmValue x = {CVM_FELT,{{{99,0,0,0}}}};
    CvmAddr a = {1,2};
    size_t n;
    unsigned char raw[160];
    p = cvm_program(code,1);
    v = cvm_new(p,caps,3,0);
    assert(v);
    assert(!cvm_write(v,a,x));
    ++a.off;
    x.kind = CVM_PTR;
    x.as.p.seg = 2;
    x.as.p.off = 0;
    assert(!cvm_write(v,a,x));
    n = 0;
    assert(!cvm_encode_pie(v,receive,&n) && n == 120);
    assert(bytes[7] == 128 && bytes[8] == 5);
    assert(bytes[40] == 2 && bytes[45] == 128 && bytes[48] == 99);
    assert(bytes[80] == 3 && bytes[94] == 1 && bytes[119] == 128);
    cvm_reset(v);
    memcpy(raw,bytes,n);
    raw[96] = 1;
    assert(cvm_load_pie(v,raw,n) == CVM_OPERAND);
    raw[96] = 0;
    raw[88] = 1;
    assert(cvm_load_pie(v,raw,n) == CVM_ADDRESS);
    raw[88] = 0;
    raw[80] = 2;
    assert(cvm_load_pie(v,raw,n) == CVM_ADDRESS);
    raw[80] = 3;
    raw[119] = 64;
    assert(cvm_load_pie(v,raw,n) == CVM_OPERAND);
    raw[119] = 128;
    raw[7] = 0;
    assert(cvm_load_pie(v,raw,n) == CVM_ADDRESS);
    raw[7] = 128;
    raw[8] = 6;
    assert(cvm_load_pie(v,raw,n) == CVM_CONFLICT);
    assert(cvm_load_pie(v,bytes,n-1) == CVM_OPERAND);
    assert(cvm_size(v,1) == 0);
    assert(!cvm_load_pie(v,bytes,n) && cvm_size(v,1) == 4);
    assert(cvm_read(v,a).as.p.seg == 2);
    assert(cvm_encode_pie(v,receive,&n) == CVM_LIMIT);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
