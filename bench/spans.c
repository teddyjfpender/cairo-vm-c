/* Same source for base and candidate. Time reset, initialization, execution
 * and every requested row. Compare all stack cells, rows, registers and
 * proof metadata with the checked interpreter before and after timing. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "proof.h"
#ifdef CVM_BENCH_COMPACT
#include "compact.h"
#endif

enum { SUM, FIB, MUL, MIXED, RECUR };
enum { PLAIN, TRACE, STWO, PADDED };
enum { STEPS = 1020, LIMIT = 1024 };
static const char *const jobs[] = {"sum", "fib", "mul", "mixed", "recur"};
static const char *const modes[] = {"plain", "trace", "stwo", "padded"};

typedef struct {
    Cvm *vm;
#ifdef CVM_BENCH_COMPACT
    CvmCompact *compact;
#endif
    CvmRegs rows[LIMIT], end;
    size_t done;
    CvmProof padded;
    CvmUnpadded stwo;
    unsigned char seen[LIMIT];
} Sample;

static unsigned long nanos(clockid_t id)
{
    struct timespec t;
    if (clock_gettime(id,&t)) exit(2);
    return (unsigned long)t.tv_sec*1000000000UL+(unsigned long)t.tv_nsec;
}

static size_t image(Felt *code, int job, int mode, CvmConfig *cfg)
{
    static const unsigned long add = 0x482480017fff8000UL, push = 0x480680017fff8000UL;
    static const unsigned long operations[] = {
        0x482480017fff8000UL, 0x48307ffe7fff8000UL, 0x48507ffe7fff8000UL
    };
    static const unsigned long cycle[] = {
        0x482480017fff8000UL, 0x48127fff7fff8000UL, 0x48307ffe7fff8000UL,
        0x480680017fff8000UL, 0x48307ffe7fff8000UL, 0x48507ffe7fff8000UL
    };
    unsigned long op;
    size_t n = 0, i;
    if (job == RECUR) {
        char word[80];
        FILE *f = fopen("bench/real.words","r");
        if (!f) exit(2);
        for (i = 0; i < 14; ++i)
            if (fscanf(f,"%79s",word) != 1 || !felt_parse(code+i,word)) exit(2);
        if (fscanf(f,"%79s",word) != EOF || ferror(f) || fclose(f)) exit(2);
        return i;
    }
    if (mode >= STWO) {
        cfg->proof = cfg->modular = 1;
        cfg->layout = mode == STWO ? "all_cairo_stwo" : "plain";
        code[n++].limb[0] = push;
        code[n++].limb[0] = 2;
        code[n++].limb[0] = push;
        code[n++].limb[0] = 3;
    }
    for (i = 0; i < STEPS; ++i) {
        op = job == MIXED ? cycle[i%6] : operations[job];
        code[n++].limb[0] = op;
        if (op == add || op == push) code[n++].limb[0] = op == add ? 1 : 5;
    }
    if (mode >= STWO) {
        cfg->finish = n;
        code[n++].limb[0] = 0x010780017fff7fffUL;
        code[n++].limb[0] = 0;
    }
    return n;
}

static void execute(Sample *s, int fast, int job, int mode, const CvmConfig *cfg)
{
    CvmRegs start = {{0,0},2,2};
    CvmValue v = {CVM_FELT, {{{0,0,0,0}}}};
    CvmAddr a = {1,0};
    CvmRegs *rows = mode == PLAIN ? NULL : s->rows;
    if (mode == STWO) {
        if (cvm_proof_unpadded(s->vm,cfg,LIMIT,rows,&s->stwo,fast)) exit(1);
        s->done = s->stwo.steps;
    } else if (mode == PADDED) {
        if (cvm_proof_run(s->vm,cfg,LIMIT,rows,s->seen,sizeof s->seen,&s->padded,fast))
            exit(1);
        s->done = s->padded.steps;
    } else {
        if (job == RECUR) start.ap = start.fp = 5;
#ifdef CVM_BENCH_COMPACT
        if (s->compact) cvm_compact_reset(s->compact);
        else
#endif
            cvm_reset(s->vm);
        for (; a.off < start.ap; ++a.off) {
            if (job != RECUR) v.as.f.limb[0] = a.off+2;
            else if (a.off < 3) v.as.f.limb[0] = a.off ? a.off+1 : (STEPS-4)/8;
            else {
                v.kind = CVM_PTR;
                v.as.p.seg = a.off == 3;
                v.as.p.off = a.off == 3 ? 0 : 14;
            }
#ifdef CVM_BENCH_COMPACT
            if (s->compact) {
                if (cvm_compact_write(s->compact,a,v)) exit(1);
                continue;
            }
#endif
            if (cvm_write(s->vm,a,v)) exit(1);
        }
#ifdef CVM_BENCH_COMPACT
        if (s->compact) {
            cvm_compact_start(s->compact,start);
            if (cvm_compact_run(s->compact,STEPS,NULL,rows,&s->done,fast)) exit(1);
            s->end = cvm_compact_regs(s->compact);
            return;
        }
#endif
        cvm_start(s->vm,start);
        if (cvm_run(s->vm,STEPS,NULL,rows,&s->done,fast)) exit(1);
    }
    s->end = cvm_regs(s->vm);
}

static int matches(const Sample *ref, const Sample *out, int mode)
{
    CvmAddr a = {1,0};
    CvmValue x, y;
    size_t used = cvm_size(ref->vm,1);
    if (ref->done != out->done || memcmp(&ref->end,&out->end,sizeof ref->end) ||
        (mode != PLAIN && memcmp(ref->rows,out->rows,ref->done*sizeof *ref->rows))) return 0;
#ifdef CVM_BENCH_COMPACT
    if (out->compact) {
        if (used != cvm_compact_size(out->compact,1)) return 0;
    } else
#endif
    if (used != cvm_size(out->vm,1) ||
        (mode == STWO && memcmp(&ref->stwo,&out->stwo,sizeof ref->stwo)) ||
        (mode == PADDED && (memcmp(&ref->padded,&out->padded,sizeof ref->padded) ||
                             memcmp(ref->seen,out->seen,used)))) return 0;
    for (; a.off < used; ++a.off) {
        x = cvm_read(ref->vm,a);
#ifdef CVM_BENCH_COMPACT
        if (out->compact) y = cvm_compact_read(out->compact,a);
        else
#endif
            y = cvm_read(out->vm,a);
        if (x.kind != y.kind ||
            (x.kind == CVM_FELT && memcmp(&x.as.f,&y.as.f,sizeof x.as.f)) ||
            (x.kind == CVM_PTR && memcmp(&x.as.p,&y.as.p,sizeof x.as.p))) return 0;
    }
    return 1;
}

static int measure(int job, int mode, size_t rounds)
{
    static Sample ref, out;
    Felt code[2*LIMIT];
    size_t caps[CVM_PROOF_SEGMENTS], n, i;
    CvmProgram *p;
    CvmConfig cfg;
    CvmRunner q;
    unsigned long cpu, wall;
    memset(&cfg,0,sizeof cfg);
    memset(code,0,sizeof code);
    caps[0] = image(code,job,mode,&cfg);
    caps[1] = LIMIT;
    n = 2;
    if (mode >= STWO) {
        if (cvm_prepare_runner(&q,&cfg)) return 0;
        n = q.segments;
        for (i = 2; i < n; ++i) caps[i] = 4;
    }
    p = cvm_program(code,caps[0]);
    if (!p || !(ref.vm = cvm_new(p,caps,n,0))) return 0;
    cvm_require_v4(ref.vm,1);
#ifdef CVM_BENCH_COMPACT
    out.compact = cvm_compact_new(p,caps,n);
    if (!out.compact) return 0;
    cvm_compact_require_v4(out.compact,1);
#else
    out.vm = cvm_new(p,caps,n,0);
    if (!out.vm) return 0;
    cvm_require_v4(out.vm,1);
#endif
    execute(&ref,0,job,mode,&cfg);
    execute(&out,1,job,mode,&cfg);
    if (ref.done != (mode == STWO ? STEPS+3 : mode == PADDED ? LIMIT : STEPS) ||
        !matches(&ref,&out,mode)) return 0;
    wall = nanos(CLOCK_MONOTONIC);
    cpu = nanos(CLOCK_PROCESS_CPUTIME_ID);
    for (i = 0; i < rounds; ++i) execute(&out,1,job,mode,&cfg);
    cpu = nanos(CLOCK_PROCESS_CPUTIME_ID)-cpu;
    wall = nanos(CLOCK_MONOTONIC)-wall;
    if (!matches(&ref,&out,mode)) return 0;
    printf("%s %s %lu %lu %lu\n",jobs[job],modes[mode],
           (unsigned long)(rounds*out.done),cpu,wall);
    cvm_free(ref.vm);
#ifdef CVM_BENCH_COMPACT
    cvm_compact_free(out.compact);
#else
    cvm_free(out.vm);
#endif
    cvm_program_free(p);
    return 1;
}

int main(int argc, char **argv)
{
    int job, mode;
    char *end;
    size_t rounds = 1000;
    if (argc > 2) return 2;
    if (argc == 2) {
        rounds = strtoul(argv[1],&end,10);
        if (!rounds || rounds > 1000000 || *end) return 2;
    }
    for (job = SUM; job <= RECUR; ++job)
        for (mode = PLAIN; mode <= PADDED; ++mode) {
#ifdef CVM_BENCH_COMPACT
            if (mode >= STWO) continue;
#endif
            if (job == RECUR && mode >= STWO) continue;
            if (!measure(job,mode,rounds)) {
                fprintf(stderr,"%s %s failed\n",jobs[job],modes[mode]);
                return 1;
            }
        }
    return 0;
}
