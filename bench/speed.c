#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "plain.h"

#ifdef CVM_BENCH_AOT
typedef CvmError (*Runner)(Cvm *,size_t,const CvmAddr *,CvmRegs *,size_t *);
CvmError cvm_sum(Cvm *,size_t,const CvmAddr *,CvmRegs *,size_t *);
CvmError cvm_mul(Cvm *,size_t,const CvmAddr *,CvmRegs *,size_t *);
CvmError cvm_fib(Cvm *,size_t,const CvmAddr *,CvmRegs *,size_t *);
#endif

static unsigned long nanos(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
    return (unsigned long)t.tv_sec * 1000000000UL + (unsigned long)t.tv_nsec;
}

int main(int argc, char **argv)
{
    Felt code[130], back;
    CvmProgram *p;
    Plain v;
    size_t caps[2], n, i, j, done, steps;
    CvmRegs r = {{0,0},2,2};
    CvmAddr a = {1,0};
    CvmValue x;
    CvmError err;
    unsigned long instr, begin, elapsed, digest;
    int imm, fast, dump, compact;
    char *end, buf[FELT_HEX_SIZE];
#ifdef CVM_BENCH_AOT
    Runner runner;
#endif

    if (argc < 3 || argc > 4) return 2;
    steps = strtoul(argv[2], &end, 10);
    if (*end || !steps || steps > 16000000) return 2;
    fast = argc == 3 || !strcmp(argv[3],"fast");
    compact = argc == 4 && !strcmp(argv[3],"compact");
    imm = !strcmp(argv[1],"sum");
    if (imm) instr = 0x482480017fff8000UL;
    else if (!strcmp(argv[1],"fib")) instr = 0x48307ffe7fff8000UL;
    else if (!strcmp(argv[1],"mul")) instr = 0x48507ffe7fff8000UL;
    else return 2;
#ifdef CVM_BENCH_AOT
    runner = NULL;
    if (!fast && !strcmp(argv[3],"aot"))
        runner = imm ? cvm_sum : (instr == 0x48307ffe7fff8000UL ? cvm_fib : cvm_mul);
    else
#endif
    if (!fast && !compact && strcmp(argv[3],"ref")) return 2;
    memset(code, 0, sizeof code);
    for (i = n = 0; i < 64; ++i) {
        code[n++].limb[0] = instr;
        if (imm) code[n++].limb[0] = 1;
    }
    back = code[n];
    back.limb[0] = n;
    code[n++].limb[0] = 0x010780017fff7fffUL;
    felt_neg(code+n, &back);
    caps[0] = ++n;
    caps[1] = steps + 2;
    p = cvm_program(code,n);
    if (!plain_new(&v,p,caps,compact)) return 1;
    plain_start(&v,r);
    x.kind = CVM_FELT;
    x.as.f = back;
    for (a.off = 0; a.off < 2; ++a.off) {
        x.as.f.limb[0] = a.off + 2;
        if (plain_write(&v,a,x)) return 1;
    }
    begin = nanos();
#ifdef CVM_BENCH_AOT
    if (runner) err = runner(v.regular,steps,NULL,NULL,&done);
    else
#endif
    err = plain_run(&v,steps,&done,fast);
    elapsed = nanos() - begin;
    if (err) {
        fprintf(stderr,"step %lu: %s\n",(unsigned long)done,cvm_error(err));
        return 1;
    }
    r = plain_regs(&v);
    digest = 14695981039346656037UL;
    if ((v.small ? cvm_compact_size(v.small,1) : cvm_size(v.regular,1)) != r.ap) return 1;
    for (a.off = 0; a.off < r.ap; ++a.off) {
        x = plain_read(&v,a);
        if (x.kind != CVM_FELT) return 1;
        for (j = 0; j < 4; ++j) digest = (digest ^ x.as.f.limb[j])*1099511628211UL;
    }
    printf("%lu %lu %ld %lu %lu %lu %lu\n",elapsed,(unsigned long)done,
        r.pc.seg,r.pc.off,r.ap,r.fp,digest);
    dump = getenv("CVM_BENCH_DUMP") != NULL;
    if (dump) for (a.off = 0; a.off < r.ap; ++a.off) {
        x = plain_read(&v,a);
        felt_hex(buf,&x.as.f);
        puts(buf);
    }
    plain_free(&v);
    cvm_program_free(p);
    return 0;
}
