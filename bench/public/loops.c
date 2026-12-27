/* Small programs for make check-speed, which counts their instructions. Each is
 * mostly one part of the VM: the main loop, a hint that the loop runs itself, or
 * the general handler of all other hints.
 *
 *     loops recurrence|arithmetic|hinted|syscall|dictionary RUNS
 *
 * Prints the number of steps of one run. */
#include "dict.h"
#include "engine.h"
#include "hints.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MINUS_ONE "0x800000000000011000000000000000000000000000000000000000000000000"
#define MINUS_FOUR "0x800000000000010fffffffffffffffffffffffffffffffffffffffffffffffd"
#define MINUS_ELEVEN "0x800000000000010fffffffffffffffffffffffffffffffffffffffffffffff6"

/* bench/real.cairo: calls, returns, copies and arithmetic. */
static const char *const recurrence[] = {
    "0x20780017fff7ffb", "0x5", "0x480a7ffc7fff8000", "0x480a7ffd7fff8000",
    "0x208b7fff7fff7ffe", "0x484a7ffc7ffc8000", "0x48287ffd7fff8000",
    "0x482680017ffb8000", MINUS_ONE, "0x480a7ffd7fff8000", "0x48127ffd7fff8000",
    "0x1104800180018000", MINUS_ELEVEN, "0x208b7fff7fff7ffe", NULL};

/* Square, copy, count down, jump back. */
static const char *const arithmetic[] = {
    "0x480680017fff8000", "0x1388",
    "0x48507fff7fff8000", "0x48127fff7fff8000", "0x482480017ffd8000", MINUS_ONE,
    "0x20680017fff7fff", MINUS_FOUR, NULL};

/* A hint, count down, jump back. The loop runs the hint of `hinted` itself, a
 * comparison. Those of `syscall` and `dictionary` go through cvm_hint_run. */
static const char *const hinted[] = {
    "0x480680017fff8000", "0x1388",
    "0x40780017fff7fff", "0x1", "0x482480017ffe8000", MINUS_ONE,
    "0x20680017fff7fff", MINUS_FOUR, NULL};

static CvmError answer(void *context, Cvm *v, CvmAddr system)
{
    (void)context;
    (void)v;
    (void)system;
    return CVM_OK;
}

/* An arena at 2 with its infos at 3, and the hint that makes a dictionary at 4. */
static CvmError new_dictionary(Cvm *v, CvmHost *host)
{
    CvmHint alloc;
    CvmAddr a;
    CvmValue x;
    memset(&alloc,0,sizeof alloc);
    alloc.kind = CVM_DICT_ALLOC;
    alloc.args[0].kind = CVM_DEREF;
    alloc.args[0].a.fp = 1;
    alloc.args[0].a.offset = -2;
    host->next_segment = 4;
    a.seg = 2;
    for (a.off = 0; a.off < 3; ++a.off) {
        memset(&x,0,sizeof x);
        x.kind = a.off ? CVM_FELT : CVM_PTR;
        if (!a.off) x.as.p.seg = 3;
        if (cvm_write(v,a,x)) return CVM_LIMIT;
    }
    return cvm_hint(v,&alloc,host);
}

/* Programs that run contracts have the metering loop too. Without this use of it, GCC
 * finds that it is never called here, and joins the other one with functions that both
 * share. The counts would then be lower than any such program gets. */
static CvmStatus (*volatile metering)(CvmWorker *, const CvmRequest *, CvmReceipt *)
    = cvm_worker_call;

int main(int argc, char **argv)
{
    const char *const *text;
    Felt code[16];
    CvmProgram *program;
    CvmHints *hints;
    CvmHint hint;
    CvmHost host;
    CvmRegs start;
    CvmAddr a, stop;
    CvmValue x;
    Cvm *v;
    size_t caps[5], n, runs, done, begin;
    CvmError rc;
    int syscall, dictionary;
    if (!metering) return 2;
    if (argc != 3) return 2;
    syscall = !strcmp(argv[1],"syscall");
    dictionary = !strcmp(argv[1],"dictionary");
    text = !strcmp(argv[1],"recurrence") ? recurrence :
        !strcmp(argv[1],"arithmetic") ? arithmetic : hinted;
    runs = strtoul(argv[2],NULL,10);
    for (n = 0; text[n]; ++n) if (!felt_parse(code+n,text[n])) return 2;
    program = cvm_program(code,n);
    if (!program) return 2;
    memset(&hint,0,sizeof hint);
    hint.pc = 2;
    hint.kind = syscall ? CVM_SYSCALL : dictionary ? CVM_DICT_INIT : CVM_LT;
    hint.args[0].kind = CVM_DEREF;
    hint.args[0].a.fp = syscall || dictionary;
    hint.args[0].a.offset = -1;
    hint.args[1].kind = CVM_IMM;
    hint.args[1].imm.limb[0] = 100;
    hints = cvm_hints(program,&hint,text == hinted);
    caps[0] = n+1;
    caps[1] = 65536;
    caps[2] = caps[3] = caps[4] = 8;
    v = cvm_new(program,caps,5,0);
    if (!hints || !v || cvm_dict_reserve(v,2,2)) return 2;
    memset(&host,0,sizeof host);
    host.syscall = answer;
    done = 0;
    begin = text == recurrence ? 5 : 2;
    stop.seg = 0;
    stop.off = n;
    while (runs--) {
        cvm_reset(v);
        a.seg = 1;
        for (a.off = 0; a.off < begin; ++a.off) {
            /* The caller's frame: 5,000 rounds from 2 and 3, fp and return pc.
             * Or the arena or the answers, and the dictionary. */
            memset(&x,0,sizeof x);
            x.kind = CVM_FELT;
            x.as.f.limb[0] = a.off ? a.off+1 : 5000;
            if (a.off > 2) {
                x.kind = CVM_PTR;
                x.as.p.seg = a.off == 3;
                x.as.p.off = a.off == 3 ? 0 : n;
            }
            if (dictionary || (syscall && a.off)) {
                x.kind = CVM_PTR;
                x.as.p.seg = a.off ? 4 : 2;
                x.as.p.off = a.off ? 0 : 3;
            }
            if (cvm_write(v,a,x)) return 1;
        }
        start.pc.seg = 0;
        start.pc.off = 0;
        start.ap = start.fp = begin;
        cvm_start(v,start);
        if (dictionary && new_dictionary(v,&host)) return 1;
        rc = cvm_run_hinted(v,hints,&host,1000000,&stop,NULL,&done,1);
        if (rc || cvm_regs(v).pc.off != stop.off) {
            fprintf(stderr,"step %lu: %s\n",(CvmWord)done,cvm_error(rc));
            return 1;
        }
    }
    printf("%lu\n",(CvmWord)done);
    cvm_free(v);
    cvm_hints_free(hints);
    cvm_program_free(program);
    return 0;
}
