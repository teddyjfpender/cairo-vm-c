/* Run StarkWare's compiled recurrence program with no host shortcuts. */
#define _POSIX_C_SOURCE 200809L
#include "plain.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef CVM_BENCH_AOT
extern CvmError cvm_recur(Cvm *, size_t, const CvmAddr *, CvmRegs *, size_t *);
#endif

static unsigned long now_ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
        perror("clock_gettime");
        exit(2);
    }
    return (unsigned long)t.tv_sec * 1000000000UL + (unsigned long)t.tv_nsec;
}

static void load(Felt code[14])
{
    FILE *f;
    const char *path;
    size_t i;
    char word[80];

    path = getenv("CVM_REAL_WORDS");
    f = fopen(path ? path : "bench/real.words", "r");
    if (!f) {
        perror("real.words");
        exit(2);
    }
    for (i = 0; i < 14; ++i) {
        if (fscanf(f, "%79s", word) != 1 || !felt_parse(code+i, word)) {
            fprintf(stderr, "bad program word %lu\n", (unsigned long)i);
            exit(2);
        }
    }
    if (fscanf(f, "%79s", word) != EOF || ferror(f) || fclose(f))
        exit(2);
}

static int setup(Plain *vm, unsigned long rounds)
{
    CvmRegs start = {{0, 0}, 5, 5};
    CvmAddr a = {1, 0};
    CvmValue v;
    memset(&v, 0, sizeof v);
    for (; a.off < 5; ++a.off) {
        if (a.off < 3) {
            v.kind = CVM_FELT;
            v.as.f.limb[0] = a.off ? a.off + 1 : rounds;
        } else {
            v.kind = CVM_PTR;
            v.as.p.seg = a.off == 3 ? 1 : 0;
            v.as.p.off = a.off == 3 ? 0 : 14;
        }
        if (plain_write(vm, a, v) != CVM_OK)
            return 0;
    }
    plain_start(vm, start);
    return 1;
}

/* Pointers get an all-ones high limb, outside the canonical felt range. */
static unsigned long snapshot(Plain *vm, unsigned long ap, int dump)
{
    CvmAddr a = {1, 0};
    CvmValue v;
    Felt x;
    int k;
    unsigned long digest = 14695981039346656037UL;

    for (; a.off < ap; ++a.off) {
        v = plain_read(vm, a);
        if (v.kind == CVM_PTR) {
            x.limb[0] = (unsigned long)v.as.p.seg;
            x.limb[1] = v.as.p.off;
            x.limb[2] = 0;
            x.limb[3] = ULONG_MAX;
        } else if (v.kind == CVM_FELT) {
            x = v.as.f;
        } else {
            fprintf(stderr, "hole at 1:%lu\n", a.off);
            exit(1);
        }
        for (k = 0; k < 4; ++k)
            digest = (digest ^ x.limb[k]) * 1099511628211UL;
        if (dump) {
            printf("0x%016lx%016lx%016lx%016lx\n", x.limb[3], x.limb[2],
                   x.limb[1], x.limb[0]);
        }
    }
    return digest;
}

int main(int argc, char **argv)
{
    CvmProgram *p;
    Plain vm;
    CvmError rc;
    CvmRegs r;
    Felt code[14];
    size_t caps[2], done;
    unsigned long steps, rounds, elapsed, digest;
    char *end;
    const char *engine;
    int result = 1;

    if ((argc != 3 && argc != 4) || strcmp(argv[1], "recur"))
        return 2;
    steps = strtoul(argv[2], &end, 10);
    if (*end || steps < 4 || steps > 10000000 || (steps-4)%8)
        return 2;
    engine = argc == 4 ? argv[3] : "fast";
    if (strcmp(engine, "fast") && strcmp(engine, "ref") && strcmp(engine, "compact")
#ifdef CVM_BENCH_AOT
        && strcmp(engine, "aot")
#endif
    )
        return 2;
    rounds = (steps - 4) / 8;
    caps[0] = 14;
    caps[1] = 7 * (rounds + 1);
    load(code);
    p = cvm_program(code, 14);
    if (!p)
        return 2;
    if (!plain_new(&vm, p, caps, !strcmp(engine, "compact")) || !setup(&vm, rounds))
        goto out;
    elapsed = now_ns();
#ifdef CVM_BENCH_AOT
    if (!strcmp(engine, "aot"))
        rc = cvm_recur(vm.regular, steps, NULL, NULL, &done);
    else
#endif
        rc = plain_run(&vm, steps, &done, !strcmp(engine, "fast"));
    elapsed = now_ns() - elapsed;
    r = plain_regs(&vm);
    if (rc || done != steps || r.ap != caps[1] ||
        r.pc.seg != 0 || r.pc.off != 14 || r.fp != 0) {
        fprintf(stderr, "recur failed at %lu: %s\n", (unsigned long)done, cvm_error(rc));
        goto out;
    }
    digest = snapshot(&vm, r.ap, 0);
    printf("%lu %lu %ld %lu %lu %lu %lu\n",
           elapsed, (unsigned long)done, r.pc.seg, r.pc.off, r.ap, r.fp, digest);
    if (getenv("CVM_BENCH_DUMP"))
        snapshot(&vm, r.ap, 1);
    result = 0;
out:
    plain_free(&vm);
    cvm_program_free(p);
    return result;
}
