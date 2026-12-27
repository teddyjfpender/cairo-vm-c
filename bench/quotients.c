/* Cost of deducing a missing multiplier in complete VM runs. From the root:
 * cc -std=c89 -O3 -Iinclude bench/quotients.c build/libcvm.a -o build/quotients
 * The reference executes one run without shortcuts and checks every output.
 * Timed runs include resetting and reseeding the VM. Program and hint table
 * construction stay outside the clock, as for repeated calls to one class. */
#include <stdio.h>
#include <time.h>
#include "hints.h"

enum { N = 400 };
enum { EQUAL, WORD, FIXED, CHAIN, DISTINCT };

static CvmWord next_word(void)
{
    static CvmWord s = 40017;
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
}

static CvmValue number(void)
{
    CvmValue a = {CVM_FELT, {{{0,0,0,0}}}};
    int i;
    for (i = 0; i < 4; ++i) a.as.f.limb[i] = next_word();
    a.as.f.limb[3] >>= 5;
    return a;
}

static int measure(int mode, const char *name, size_t runs)
{
    static const size_t caps[] = {N+1,3*N};
    static Felt code[N], expected[N];
    static CvmValue input[2*N];
    CvmProgram *p;
    CvmHints *h;
    CvmHost host = {0};
    CvmRegs start = {{0,0},0,0};
    CvmAddr at;
    CvmValue x;
    CvmWord hash;
    Cvm *v;
    size_t i, j, k, done, cells;
    clock_t begin, end;
    int ok;
    cells = mode == DISTINCT ? 2*N : 2;
    for (i = 0; i < cells; ++i) input[i] = number();
    if (mode == EQUAL || mode == WORD) {
        /* 2^128 / 2^128 and 1200 / 3 occur in the public contract. */
        if (!felt_parse(&input[0].as.f,mode == EQUAL ? "0x100000000000000000000000000000000" : "1200") ||
            !felt_parse(&input[1].as.f,mode == EQUAL ? "0x100000000000000000000000000000000" : "3"))
            return 0;
    }
    for (i = 0; i < N; ++i) {
        /* [fp] = [ap] * [fp+1], [ap-1] = [ap] * [fp+1],
         * [ap-2] = [ap] * [ap-1], or [fp+i] = [ap] * [fp+i+N]. */
        code[i].limb[0] = mode == CHAIN ? 0x48507fff80007ffeUL :
            mode == FIXED ? 0x4848800180007fffUL :
            mode == DISTINCT ? 0x4849800080008000UL + ((CvmWord)(i+N) << 32) + i :
            0x4849800180008000UL;
    }
    p = cvm_program(code,N);
    if (!p) return 0;
    h = cvm_hints(p,NULL,0);
    v = cvm_new(p,caps,2,0);
    start.ap = cells;
    ok = 0;
    if (!h || !v) goto done;
    at.seg = 1;
    hash = 0;
    begin = end = 0;
    for (i = 0; i <= runs; ++i) {
        if (i == 1) begin = clock();
        cvm_reset(v);
        for (at.off = 0; at.off < cells; ++at.off)
            if (cvm_write(v,at,input[at.off])) goto done;
        cvm_start(v,start);
        if (cvm_run_hinted(v,h,&host,N,NULL,NULL,&done,i != 0) || done != N ||
            cvm_regs(v).pc.off != N || cvm_regs(v).ap != N+cells) goto done;
        if (i == runs) end = clock();
        if (!i || i == runs) {
            for (j = 0; j < N; ++j) {
                at.off = cells+j;
                x = cvm_read(v,at);
                if (x.kind != CVM_FELT) goto done;
                if (!i) expected[j] = x.as.f;
                else for (k = 0; k < 4; ++k)
                    if (x.as.f.limb[k] != expected[j].limb[k]) goto done;
            }
        }
        at.off = cells + i%N;
        x = cvm_read(v,at);
        hash = hash*65599 + x.as.f.limb[0];
    }
    if (begin == (clock_t)-1 || end == (clock_t)-1 || end < begin) goto done;
    printf("%s %lu %.2f %lx\n",name,(CvmWord)(runs*N),
           1e9*(end-begin)/CLOCKS_PER_SEC/runs/N,hash);
    ok = 1;
done:
    cvm_free(v);
    cvm_hints_free(h);
    cvm_program_free(p);
    return ok;
}

int main(void)
{
    puts("case steps cpu_ns_per_step checksum");
    return !(measure(EQUAL,"equal",2000) && measure(WORD,"word",2000) &&
             measure(FIXED,"same_divisor",100) && measure(CHAIN,"chain",100) &&
             measure(DISTINCT,"unrelated",100));
}
