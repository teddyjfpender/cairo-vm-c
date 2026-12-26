/* Match exactly the C interfaces checked by store.c and product.c.
 * No input file, external allocation or correctness bypass in the loop. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "cvm.h"
#define N 4096
#define ROUNDS 1024
#define REQUIRE(x) do { if (!(x)) abort(); } while (0)

static double elapsed(clock_t begin)
{
    return (double)(clock()-begin) * 1e9 / CLOCKS_PER_SEC / N / ROUNDS;
}

int main(void)
{
    CvmAddr dst = {1,0};
    CvmValue word = {CVM_FELT,{{{37,0,0,0}}}};
    Felt program = {{0,0,0,0}}, answer, expected = {{0,0,0,0}};
    static Felt a[N], b[N];
    const size_t capacity[] = {1,N};
    CvmProgram *p;
    Cvm *v;
    size_t i,j;
    CvmWord total, state, want;
    clock_t start;

    p = cvm_program(&program,1);
    REQUIRE(p);
    v = cvm_new(p,capacity,2,0);
    REQUIRE(v);
    start = clock();
    for (j=0; j<ROUNDS; ++j) {
        cvm_reset(v);
        for (dst.off=0; dst.off<N; ++dst.off) REQUIRE(cvm_write(v,dst,word) == CVM_OK);
    }
    printf("fresh %.4f ns/write\n",elapsed(start));
    start = clock();
    for (j=0; j<ROUNDS; ++j)
        for (dst.off=0; dst.off<N; ++dst.off) REQUIRE(cvm_write(v,dst,word) == CVM_OK);
    printf("retry %.4f ns/write\n",elapsed(start));
    for (dst.off=0; dst.off<N; ++dst.off) {
        CvmValue x = cvm_read(v,dst);
        REQUIRE(x.kind == CVM_FELT && x.as.f.limb[0] == 37 &&
                !(x.as.f.limb[1] | x.as.f.limb[2] | x.as.f.limb[3]));
    }
    cvm_free(v);
    cvm_program_free(p);

    state = 222;
    want = 0;
    for (i=0; i<N; ++i) {
        __uint128_t lo, hi;
        state = state*6364136223846793005UL + 1;
        a[i].limb[0] = state;
        state = state*6364136223846793005UL + 1;
        b[i].limb[0] = state;
        state = state*6364136223846793005UL + 1;
        b[i].limb[1] = state;
        lo = (__uint128_t)a[i].limb[0]*b[i].limb[0];
        hi = (__uint128_t)a[i].limb[0]*b[i].limb[1]+(lo>>64);
        expected.limb[0] = (CvmWord)lo;
        expected.limb[1] = (CvmWord)hi;
        expected.limb[2] = (CvmWord)(hi>>64);
        felt_mul(&answer,a+i,b+i);
        for (j=0; j<4; ++j) REQUIRE(answer.limb[j] == expected.limb[j]);
        want += expected.limb[0] ^ expected.limb[1] ^ expected.limb[2];
    }
    total = 0;
    start = clock();
    for (j=0; j<ROUNDS; ++j) for (i=0; i<N; ++i) {
        felt_mul(&answer,a+i,b+i);
        total += answer.limb[0] ^ answer.limb[1] ^ answer.limb[2];
    }
    REQUIRE(total == want*ROUNDS);
    printf("word128 %.4f ns/mul\n",elapsed(start));
    return 0;
}
