/* Test the real C hint cursor against an independently sorted permutation.
 * No CPU execution, source linearity check or CASM acceptance is implied. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "internal.h"
#include "dict.h"
#include "temporary.h"

#define N 4096
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "dict.c:%d failed: %s\n", __LINE__, #expr); exit(1); \
} } while (0)

static CvmValue num(CvmWord n)
{
    CvmValue x = {CVM_FELT, {{{0,0,0,0}}}};
    x.as.f.limb[0] = n;
    return x;
}

static CvmAddr at(long seg, CvmWord off)
{
    CvmAddr a;
    a.seg = seg;
    a.off = off;
    return a;
}

static CvmValue ptr(CvmAddr a)
{
    CvmValue x = {CVM_PTR, {{{0,0,0,0}}}};
    x.as.p = a;
    return x;
}

static CvmError start(Cvm *vm, CvmAddr base, size_t n, size_t out)
{
    CvmValue args[3];
    CvmAddr dst[2];
    dst[0] = at(1, out);
    dst[1] = at(1, out+1);
    args[0] = ptr(base);
    args[1] = num(3*n);
    args[2] = num(n);
    return cvm_dict_execute(vm, CVM_DICT_SQUASH, NULL, args, dst);
}

static void expect(Cvm *vm, CvmHintKind op, size_t out, CvmValue expected)
{
    CvmAddr dst;
    CvmValue x, arg;
    dst = at(1, out);
    arg = ptr(dst);
    CHECK(cvm_dict_execute(vm, op, NULL, &arg, &dst) == CVM_OK);
    x = cvm_read(vm, dst);
    CHECK(cvm_equal(&x, &expected));
}

static CvmValue keys[N];
static size_t order[N];

static int compare_index(const void *a, const void *b)
{
    size_t x, y;
    int i;
    x = *(const size_t *)a;
    y = *(const size_t *)b;
    for (i = 3; i >= 0; --i) {
        if (keys[x].as.f.limb[i] < keys[y].as.f.limb[i]) return -1;
        if (keys[x].as.f.limb[i] > keys[y].as.f.limb[i]) return 1;
    }
    return (x > y) - (x < y);
}

static void load_keys(Cvm *vm, size_t n)
{
    size_t i;
    cvm_reset(vm);
    for (i = 0; i < n; ++i) {
        order[i] = i;
        CHECK(cvm_write(vm, at(2, 2+3*i), keys[i]) == CVM_OK);
    }
}

/* Try a different byte-key squash with an invalid second output.
 * Neither a failed scatter nor a cursor rewind is observable. */
static void reject_replacement(Cvm *vm)
{
    size_t i;
    CvmValue args[3];
    CvmAddr dst[2];
    for (i = 0; i < 128; ++i)
        CHECK(cvm_write(vm, at(3, 3*i), num(200 - i)) == CVM_OK);
    CHECK(cvm_write(vm, at(1, 3), num(99)) == CVM_OK);
    CHECK(start(vm, at(3, 0), 128, 2) == CVM_CONFLICT);
    CHECK(!cvm_read(vm, at(1, 2)).kind);
    args[0] = ptr(at(3, 0));
    args[1] = num(384);
    args[2] = num(128);
    dst[0] = dst[1] = at(1, 2);
    CHECK(cvm_dict_execute(vm, CVM_DICT_SQUASH, NULL, args, dst) == CVM_CONFLICT);
    CHECK(!cvm_read(vm, at(1, 2)).kind);
}

static void verify(Cvm *vm, size_t n)
{
    size_t i, x, y, out;
    int more;
    CvmValue k, big;
    CvmAddr dst;
    load_keys(vm, n);
    qsort(order, n, sizeof *order, compare_index);
    CHECK(start(vm, at(2, 2), n, 0) == CVM_OK);
    k = keys[order[n-1]];
    big = cvm_read(vm, at(1, 0));
    CHECK(big.kind == CVM_FELT && big.as.f.limb[0] ==
          (CvmWord)((k.as.f.limb[2] | k.as.f.limb[3]) != 0));
    k = cvm_read(vm, at(1, 1));
    CHECK(cvm_equal(&k, &keys[order[0]]));
    out = 4;
    for (i = 0; i < n; ++i) {
        if (i == n/2 && n >= 128) reject_replacement(vm);
        x = order[i];
        expect(vm, CVM_DICT_ACCESS, out++, num(x));
        y = i+1 < n ? order[i+1] : x;
        more = y != x && cvm_equal(&keys[x], &keys[y]);
        expect(vm, CVM_DICT_SKIP, out++, num(!more));
        expect(vm, CVM_DICT_CONTINUE, out++, num(more));
        if (more) expect(vm, CVM_DICT_DELTA, out++, num(y-x-1));
        else if (i+1 < n) expect(vm, CVM_DICT_NEXT, out++, keys[y]);
    }
    dst = at(1, out);
    CHECK(cvm_dict_execute(vm, CVM_DICT_NEXT, NULL, NULL, &dst) == CVM_HINT);
    CHECK(cvm_dict_execute(vm, CVM_DICT_DELTA, NULL, NULL, &dst) == CVM_HINT);
}

static void boundaries(Cvm *vm)
{
    const size_t tmp[1] = {4};
    CvmAddr rule;
    cvm_reset(vm);
    CHECK(start(vm, at(2, 0), 0, 0) == CVM_HINT);
    CHECK(start(vm, at(2, 0), N+1, 0) == CVM_LIMIT);
    CHECK(start(vm, at(2, ULONG_MAX-2), 2, 0) == CVM_ADDRESS);
    CHECK(start(vm, at(2, ULONG_MAX-3), 2, 0) == CVM_HINT);
    CHECK(start(vm, at(-1, 0), 1, 0) == CVM_HINT);
    CHECK(start(vm, at(4, 0), 1, 0) == CVM_HINT);
    CHECK(cvm_write(vm, at(2, 0), num(11)) == CVM_OK);
    CHECK(cvm_write(vm, at(2, 6), num(22)) == CVM_OK);
    CHECK(start(vm, at(2, 0), 3, 0) == CVM_HINT);
    CHECK(cvm_write(vm, at(2, 3), ptr(at(1, 0))) == CVM_OK);
    CHECK(start(vm, at(2, 0), 3, 0) == CVM_HINT);
    CHECK(!cvm_read(vm, at(1, 0)).kind);
    /* Cross from immutable code (key 0) to mutable segment-zero suffix. */
    CHECK(cvm_write(vm, at(0, 3), num(13)) == CVM_OK);
    CHECK(start(vm, at(0, 0), 2, 0) == CVM_OK);
    expect(vm, CVM_DICT_NEXT, 2, num(13));
    cvm_reset(vm);
    CHECK(cvm_temp_reserve(vm, tmp, 1) == CVM_OK);
    CHECK(cvm_write(vm, at(-1, 0), num(2)) == CVM_OK);
    CHECK(cvm_write(vm, at(-1, 3), num(1)) == CVM_OK);
    CHECK(start(vm, at(-1, 0), 2, 0) == CVM_OK);
    expect(vm, CVM_DICT_ACCESS, 2, num(1));
    rule = at(2, 2);
    CHECK(cvm_temp_finish(vm, &rule, 1) == CVM_OK);
    CHECK(start(vm, at(-1, 0), 2, 0) == CVM_HINT);
    CHECK(start(vm, rule, 2, 0) == CVM_OK);
    expect(vm, CVM_DICT_NEXT, 3, num(2));
}

static void workload(size_t n, int mode)
{
    size_t i;
    CvmWord x;
    x = 137;
    for (i = 0; i < n; ++i) {
        x = 1664525UL * x + 1013904223UL;
        switch (mode) {
        case 0: keys[i] = num(7); break;
        case 1: keys[i] = num(i/2); keys[i].as.f.limb[2] = 1; break;
        case 2: keys[i] = num((x >> 16) & 255); break;
        case 3: keys[i] = num(x); keys[i].as.f.limb[2] = x; break;
        default: keys[i] = num(n-1-i); break;
        }
    }
}

static void tests(Cvm *vm)
{
    size_t n, i, j, k, limit;
    int mode;
    const size_t lengths[] = {127, 128, 129, 256, N};
    boundaries(vm);
    /* Every nonempty list through length six over three ordered keys. */
    for (n = 1, limit = 3; n <= 6; ++n, limit *= 3) {
        for (j = 0; j < limit; ++j) {
            for (i = 0, k = j; i < n; ++i, k /= 3)
                keys[i] = num(k%3);
            verify(vm, n);
        }
    }
    for (i = 0; i < sizeof lengths / sizeof *lengths; ++i) {
        n = lengths[i];
        for (mode = 0; mode < 5; ++mode) {
            workload(n, mode);
            verify(vm, n);
        }
    }
    /* Last-row inversion, 255/256 boundary and high-limb-only outliers. */
    for (i = 0; i < 4; ++i) {
        workload(128, 0);
        keys[126] = num(255);
        keys[126].as.f.limb[i] += 1;
        verify(vm, 128);
    }
    puts("dict: 1092 exhaustive + 29 boundary lists, span and rollback passed");
}

static void bench(Cvm *vm, int repeats)
{
    const char *names[] = {"equal", "ordered128", "byte", "wide", "reverse"};
    int mode, i;
    clock_t begin, end;
    for (mode = 0; mode < 5; ++mode) {
        workload(N, mode);
        load_keys(vm, N);
        CHECK(start(vm, at(2, 2), N, 0) == CVM_OK);
        begin = clock();
        for (i = 0; i < repeats; ++i)
            CHECK(start(vm, at(2, 2), N, 0) == CVM_OK);
        end = clock();
        printf("%s %.3f us\n", names[mode],
               1e6 * (end-begin) / CLOCKS_PER_SEC / repeats);
    }
}

int main(int argc, char **argv)
{
    Felt code = {{0,0,0,0}};
    const size_t caps[] = {4, 4*N+5, 3*N, 384};
    CvmProgram *p;
    Cvm *vm;
    int repeats;
    p = cvm_program(&code, 1);
    CHECK(p != NULL);
    vm = cvm_new(p, caps, 4, 0);
    CHECK(vm != NULL && cvm_dict_reserve(vm, 0, N) == CVM_OK);
    if (argc == 1) tests(vm);
    else {
        CHECK(argc <= 3 && !strcmp(argv[1], "--bench"));
        repeats = argc == 3 ? atoi(argv[2]) : 200;
        CHECK(repeats > 0);
        bench(vm, repeats);
    }
    cvm_free(vm);
    cvm_program_free(p);
    return 0;
}
