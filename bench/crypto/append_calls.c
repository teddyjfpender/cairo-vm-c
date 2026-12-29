/* Time the same compiled contract bodies against two VM revisions.
 * Include reset, actual inputs, metering and one final read. Check every
 * written cell against single stepping before starting either clock. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "touch.h"

enum { INPUT = 16, N = 512, RUNS = 4096 };
static CvmRegs rows[N];
static unsigned char seen[3*N+INPUT];

static void start(Cvm *v, size_t bias)
{
    CvmRegs r = {{0,0},INPUT,INPUT};
    CvmAddr a = {1,0};
    CvmValue x = {CVM_FELT, {{{0,0,0,0}}}};
    cvm_reset(v);
    for (; a.off < INPUT; ++a.off) {
        x.as.f.limb[0] = bias+a.off;
        if (cvm_write(v,a,x)) abort();
    }
    cvm_start(v,r);
}

static unsigned long trial(Cvm *v, const CvmHints *h, int metered, size_t bias)
{
    static size_t counts[2];
    static unsigned char whole[2];
    CvmTouch touch = {seen,counts,whole};
    CvmHost host;
    size_t n, omit;
    CvmAddr last = {1,INPUT+N-1};
    CvmValue x;
    start(v,bias);
    memset(&host,0,sizeof host);
    if (metered) {
        if (cvm_meter_hinted(v,h,&host,N,NULL,rows,&n,&touch,&omit) ||
            n != N || omit > n || cvm_touch_rows(v,&touch,rows,n-omit) ||
            cvm_touch_holes(v,&touch,INPUT)) abort();
    } else if (cvm_run_hinted(v,h,&host,N,NULL,NULL,&n,1) || n != N) abort();
    x = cvm_read(v,last);
    if (x.kind != CVM_FELT) abort();
    return x.as.f.limb[0];
}

static void measure(int mixed, unsigned long seed)
{
    static Felt words[2*N];
    size_t caps[2] = {0,N+INPUT};
    int mode;
    size_t i, n;
    CvmProgram *p;
    CvmHints *h;
    Cvm *v, *ref;
    CvmAddr a = {1,0};
    CvmValue x, y;
    unsigned long sum;
    clock_t begin, end;
    for (i = n = 0; i < N; ++i) {
        if (mixed == 2) {
            words[n++].limb[0] = 0x48127ff07fff8000UL;
        } else if (mixed && i%5 == 3) {
            words[n++].limb[0] = 0x482480017fff8000UL;
            words[n++].limb[0] = 1+i;
        } else if (mixed && i%5 == 1) {
            words[n++].limb[0] = 0x480680017fff8000UL;
            words[n++].limb[0] = seed+i;
        } else {
            words[n++].limb[0] = (i%2 ? 0x48127ff07fff8000UL : 0x480a7ff07fff8000UL)
                                + ((unsigned long)(i%INPUT) << 32);
        }
    }
    caps[0] = n;
    p = cvm_program(words,n);
    if (!p) abort();
    h = cvm_hints(p,NULL,0);
    v = cvm_new(p,caps,2,0);
    ref = cvm_new(p,caps,2,0);
    if (!h || !v || !ref) abort();
    start(ref,seed);
    for (i = 0; i < N; ++i) if (cvm_step(ref)) abort();
    for (mode = 0; mode < 2; ++mode) {
        trial(v,h,mode,seed);
        for (a.off = 0; a.off < INPUT+N; ++a.off) {
            x = cvm_read(v,a);
            y = cvm_read(ref,a);
            if (!cvm_equal(&x,&y)) abort();
        }
        sum = 0;
        begin = clock();
        for (i = 0; i < RUNS; ++i)
            sum = 31*sum + trial(v,h,mode,i+seed);
        end = clock();
        if (end <= begin) abort();
        printf("run_%s_%s %.5f %lu\n", mixed == 2 ? "interval" : mixed ? "mixed" : "copies",
               mode ? "meter" : "plain", 1e9*(end-begin)/(CLOCKS_PER_SEC*(double)N*RUNS),sum);
    }
    cvm_free(ref);
    cvm_free(v);
    cvm_hints_free(h);
    cvm_program_free(p);
}

int main(int argc, char **argv)
{
    unsigned long seed = argc > 1 ? strtoul(argv[1],NULL,0) : 1;
    measure(0,seed);
    measure(1,seed);
    measure(2,seed);
    return 0;
}
