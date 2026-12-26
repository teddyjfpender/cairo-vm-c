/* Measure the public finish operation on the same populated VM shape.
 * Reset and populate via normal writes before timing each call. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "temporary.h"

#define N 16384
#define ROUNDS 80
#define CHECK(x) do { if (!(x)) abort(); } while (0)

static CvmValue pointer(long seg, CvmWord offset)
{
    CvmValue v;
    v.kind = CVM_PTR;
    v.as.p.seg = seg;
    v.as.p.off = offset;
    return v;
}

static void one(Cvm *v, int mode, const char *name)
{
    CvmAddr dst = {3,0}, src = {-1,0}, key = {2,0}, a = {1,0};
    CvmValue plain = {CVM_FELT,{{{17,0,0,0}}}}, p, x;
    int j;
    clock_t start, total = 0;
    p = pointer(-1,0);
    for (j = 0; j < ROUNDS; ++j) {
        cvm_reset(v);
        for (a.seg = 1; a.seg <= 4; a.seg += 3)
            for (a.off = 0; a.off < N; ++a.off)
                CHECK(cvm_write(v,a,mode == 2 ? p : plain) == CVM_OK);
        CHECK(cvm_write(v,key,mode ? p : plain) == CVM_OK);
        CHECK(cvm_write(v,src,p) == CVM_OK);
        start = clock();
        CHECK(cvm_temp_finish(v,&dst,1) == CVM_OK);
        total += clock() - start;
        x = cvm_read(v,dst);
        CHECK(x.kind == CVM_PTR && x.as.p.seg == 3 && x.as.p.off == 0);
        x = cvm_read(v,key);
        if (mode) CHECK(x.kind == CVM_PTR && x.as.p.seg == 3 && x.as.p.off == 0);
        else CHECK(x.kind == CVM_FELT && x.as.f.limb[0] == 17);
        for (a.seg = 1; a.seg <= 4; a.seg += 3)
            for (a.off = 0; a.off < N; ++a.off) {
                x = cvm_read(v,a);
                if (mode == 2) CHECK(x.kind == CVM_PTR && x.as.p.seg == 3 && x.as.p.off == 0);
                else CHECK(x.kind == CVM_FELT && x.as.f.limb[0] == 17);
            }
    }
    printf("%s %.4f us\n",name,(double)total*1e6/CLOCKS_PER_SEC/ROUNDS);
}

int main(void)
{
    size_t caps[] = {1,N,1,1,N}, n = 1;
    Felt code = {{0,0,0,0}};
    CvmProgram *p;
    Cvm *v;
    p = cvm_program(&code,1);
    CHECK(p);
    v = cvm_new(p,caps,5,0);
    CHECK(v && !cvm_temp_reserve(v,&n,1));
    one(v,0,"none");
    one(v,1,"isolated");
    one(v,2,"dense");
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
