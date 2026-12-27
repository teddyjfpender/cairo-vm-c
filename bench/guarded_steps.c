/* From the repository root, after make all:
 * cc -std=c89 -O3 -Iinclude bench/guarded_steps.c build/libcvm.a -o build/guarded
 * Each call resets the machine, writes the input and runs N steps. Check
 * every cell and each observed register row against the unoptimized driver.
 * "add" is a control for straight-line code without inverse deduction. */
#include <stdio.h>
#include <time.h>
#include "../src/internal.h"

enum { N = 512, RUNS = 3000 };
enum { BRANCH, DIFFERENCE, ADD };

static int same(CvmRegs a, CvmRegs b)
{
    return SAME(a.pc,b.pc) && a.ap == b.ap && a.fp == b.fp;
}

static int measure(int mode, int observe, const char *name)
{
    static const size_t caps[] = {2*N,N+2};
    static Felt code[2*N];
    static CvmRegs plain[N], rows[N];
    static CvmValue expected[N];
    CvmRegs start = {{0,0},2,2}, end;
    CvmValue x = {CVM_FELT, {{{N+1,0,0,0}}}};
    CvmAddr at = {1,0};
    CvmHint hint = {0};
    CvmHost host = {0};
    CvmProgram *p;
    CvmHints *h;
    Cvm *v;
    CvmError err;
    size_t i, j, done;
    clock_t begin, elapsed;
    int ok;
    /* jnz rel 0, ap++ with a true predicate, or a chain that adds
     * or subtracts one from the last cell on every instruction. */
    for (j = 0; j < N; ++j) {
        code[2*j].limb[0] = mode == BRANCH ? 0x0a0680017fff8000UL :
            mode == DIFFERENCE ? 0x4824800180007fffUL : 0x482480017fff8000UL;
        code[2*j+1].limb[0] = mode != BRANCH;
    }
    hint.kind = CVM_LT;
    hint.args[0].kind = CVM_DEREF;
    hint.args[0].a.offset = -1;
    hint.args[1].kind = CVM_IMM;
    hint.args[1].imm.limb[2] = 1;
    p = cvm_program(code,mode == BRANCH ? 2 : 2*N);
    if (!p) return 0;
    h = cvm_hints(p,&hint,mode == BRANCH);
    v = cvm_new(p,caps,2,0);
    ok = 0;
    if (!h || !v) goto cleanup;
    begin = elapsed = 0;
    for (i = 0; i <= RUNS; ++i) {
        if (i == 1) begin = clock();
        cvm_reset(v);
        for (at.off = 0; at.off < 2; ++at.off)
            if (cvm_write(v,at,x)) goto cleanup;
        cvm_start(v,start);
        if (!i) err = cvm_run_hinted(v,h,&host,N,NULL,plain,&done,0);
        else if (observe) err = cvm_observe_hinted(v,h,&host,N,NULL,rows,&done);
        else err = cvm_run_hinted(v,h,&host,N,NULL,NULL,&done,1);
        if (err || done != N || cvm_size(v,1) != N+2) goto cleanup;
        if (!i) end = cvm_regs(v);
        else if (!same(cvm_regs(v),end)) goto cleanup;
        if (i == RUNS) elapsed = clock();
        if (!i || i == RUNS) {
            for (j = 0; j < N; ++j) {
                at.off = 2+j;
                if (!i) expected[j] = cvm_read(v,at);
                else if (!cvm_equal(expected+j,&v->segments[1].data[at.off]) ||
                         (observe && !same(plain[j],rows[j]))) goto cleanup;
            }
        }
    }
    if (begin == (clock_t)-1 || elapsed == (clock_t)-1 || elapsed <= begin)
        goto cleanup;
    printf("%s %s %d %.3f\n",name,observe ? "rows" : "plain",RUNS*N,
           1e9*(elapsed-begin)/CLOCKS_PER_SEC/RUNS/N);
    ok = 1;
cleanup:
    cvm_free(v);
    cvm_hints_free(h);
    cvm_program_free(p);
    return ok;
}

int main(void)
{
    int observe;
    puts("case trace steps cpu_ns_per_step");
    for (observe = 0; observe < 2; ++observe)
        if (!measure(BRANCH,observe,"branch") ||
            !measure(DIFFERENCE,observe,"difference") ||
            !measure(ADD,observe,"add")) return 1;
    return 0;
}
