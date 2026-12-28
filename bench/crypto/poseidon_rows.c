/* Compare identical fresh VM segments in two builds of libcvm.a. Build:
 * cc -O3 -Iinclude bench/crypto/poseidon_rows.c build/libcvm.a -o build/rows
 * ./build/rows
 * ./build/rows cache
 * Append --tails to either command for every width from 1 through 16
 * and the 64-row control. The paired driver exposes --poseidon-tails.
 * Run both builds on the same CPU. Results time reset, writes, completion
 * and reads in CPU nanoseconds per permutation. Reuse only the allocation. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "builtin.h"

static CvmAddr cell(size_t n)
{
    CvmAddr a;
    a.seg = 2;
    a.off = n;
    return a;
}

static unsigned long run(Cvm *v, size_t rows, size_t n)
{
    size_t i, j, k;
    CvmAddr stop;
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    unsigned long sum = 0;

    for (i = 0; i < n; ++i) {
        cvm_reset(v);
        for (j = 0; j < rows; ++j) {
            for (k = 0; k < 3; ++k) {
                x.as.f.limb[0] = 3*j+k;
                x.as.f.limb[2] = i;
                if (cvm_write(v,cell(6*j+k),x)) abort();
            }
        }
        if (cvm_complete(v,2,&stop) || stop.off != 6*rows) abort();
        for (j = 0; j < rows; ++j)
            for (k = 0; k < 3; ++k) {
                x = cvm_read(v,cell(6*j+3+k));
                if (x.kind != CVM_FELT) abort();
                sum = 31*sum + x.as.f.limb[0] + 3*x.as.f.limb[1] +
                      5*x.as.f.limb[2] + 7*x.as.f.limb[3];
                x.as.f.limb[1] = x.as.f.limb[3] = 0;
            }
    }
    return sum;
}

int main(int argc, char **argv)
{
    static const size_t caps[] = {1,0,64*6};
    static const size_t standard[] = {1,7,8,9,16,64};
    static const size_t tails[] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,64};
    const size_t *widths = standard;
    size_t count = sizeof standard / sizeof standard[0];
    static const Felt code = {{0x480080027fff8000UL,0,0,0}};
    CvmProgram *p = cvm_program(&code,1);
    Cvm *v;
    CvmCache *cache = NULL;
    size_t i, n;
    clock_t start, end;
    unsigned long sum;

    if (!p) abort();
    v = cvm_new(p,caps,3,0);
    if (!v || cvm_bind(v,2,CVM_POSEIDON)) abort();
    if (argc > 1 && !strcmp(argv[argc-1],"--tails")) {
        widths = tails;
        count = sizeof tails / sizeof tails[0];
        --argc;
    }
    if (argc == 2 && !strcmp(argv[1],"cache")) {
        cache = cvm_cache_new(128);
        if (!cache) abort();
        cvm_use_cache(v,cache);
    } else if (argc != 1) return 2;
    for (i = 0; i < count; ++i) {
        n = 8192/widths[i];
        run(v,widths[i],4);
        start = clock();
        sum = run(v,widths[i],n);
        end = clock();
        if (start == (clock_t)-1 || end == (clock_t)-1 || end <= start) abort();
        printf("%lu rows %.2f ns/row digest %016lx\n",(unsigned long)widths[i],
               (double)(end-start)*1e9/CLOCKS_PER_SEC/(n*widths[i]),sum);
    }
    cvm_use_cache(v,NULL);
    cvm_cache_free(cache);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
