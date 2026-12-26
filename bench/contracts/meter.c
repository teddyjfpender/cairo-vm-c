/* Native clocks for raw contract CPU timings. Caller provides parsed inputs. */
#define _POSIX_C_SOURCE 200809L
#include "cvm.h"
#include <time.h>

typedef struct {
    CvmAddr address;
    CvmValue value;
} Binding;

typedef struct {
    const Felt *words;
    size_t length;
    const Binding *bindings;
    size_t cells;
    const size_t *caps;
    size_t segments;
    CvmRegs start, end;
    size_t steps;
} Image;

static unsigned long now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return (unsigned long)t.tv_sec * 1000000000UL + (unsigned long)t.tv_nsec;
}

static int equal(CvmRegs a, CvmRegs b)
{
    return a.pc.seg == b.pc.seg && a.pc.off == b.pc.off &&
           a.ap == b.ap && a.fp == b.fp;
}

/* Fresh VM including predecode, first execution with no CPU-produced cells,
 * then repeated assigned-memory replays in the same VM. */
int measure_frame(const Image *image, size_t repetitions, unsigned long times[3])
{
    CvmProgram *p;
    Cvm *v;
    CvmError err;
    size_t i, done;
    unsigned long begin, loaded, cold, warm, finish;
    int ok;

    ok = 0;
    begin = now();
    p = cvm_program(image->words, image->length);
    if (!p) return 0;
    v = cvm_new(p, image->caps, image->segments, 0);
    if (!v) goto out;
    cvm_require_v4(v, 1);
    for (i = 0; i < image->cells; ++i) {
        if (cvm_write(v, image->bindings[i].address, image->bindings[i].value))
            goto out;
    }
    cvm_start(v, image->start);
    loaded = now();
    err = cvm_run(v, image->steps, NULL, NULL, &done, 1);
    cold = now();
    if (err || done != image->steps || !equal(cvm_regs(v), image->end))
        goto out;
    cvm_assigned_only(v, 1);
    warm = now();
    for (i = 0; i < repetitions; ++i) {
        cvm_start(v, image->start);
        err = cvm_run(v, image->steps, NULL, NULL, &done, 1);
        if (err || done != image->steps || !equal(cvm_regs(v), image->end))
            goto out;
    }
    finish = now();
    if (!begin || !loaded || !cold || !warm || !finish) goto out;
    times[0] = loaded - begin;
    times[1] = cold - loaded;
    times[2] = finish - warm;
    ok = 1;
out:
    cvm_free(v);
    cvm_program_free(p);
    return ok;
}

/* bench/assigned_cpu.py and the Rust assigned peer both use this clock.
 * Time from the loaded initial registers to the first stop. Exclude resets,
 * trace allocation and all comparisons. Alternate tracing order per sample. */
static unsigned long thread_time(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) return 0;
    return (unsigned long)t.tv_sec * 1000000000UL + (unsigned long)t.tv_nsec;
}

int measure_assigned(Cvm *v, CvmRegs start, CvmAddr stop, CvmRegs end,
                     const CvmRegs *expected, CvmRegs *scratch,
                     size_t limit, size_t count, size_t samples,
                     unsigned long *times)
{
    size_t i, j, k, done, mode;
    unsigned long begin, finish;
    CvmError err;
    for (i = 0; i < samples; ++i) {
        for (j = 0; j < 2; ++j) {
            mode = j ^ (i & 1);
            cvm_start(v, start);
            begin = thread_time();
            err = cvm_run(v, limit, &stop, mode ? scratch : NULL, &done, 1);
            finish = thread_time();
            if (!begin || finish < begin || err || done != count ||
                !equal(cvm_regs(v), end)) return 0;
            times[2*i + mode] = finish - begin;
            if (mode)
                for (k = 0; k < done; ++k)
                    if (!equal(expected[k], scratch[k])) return 0;
        }
    }
    return 1;
}
