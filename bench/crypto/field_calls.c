/* Run this same driver against both trees. A case prints
 * name, elapsed nanoseconds per call and checksum. Compare the checksums
 * across builds. This is a throughput probe, not a correctness oracle.
 * cc -O3 -march=native -DCVM_USE_INT128 -Iinclude -Isrc \
 *    bench/crypto/field_calls.c build/libcvm.a -o build/field-calls
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "poseidon.h"
#include "residue.h"

enum { LANES = 16, N = 1048576 };

static double now(void)
{
    struct timespec t;

    if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

static void report(const char *name, double start, int count, Felt *v,
                   int lanes, int montgomery)
{
    double elapsed;
    Word sum;
    int i, j;

    elapsed = now() - start;
    sum = 0;
    for (i = 0; i < lanes; ++i) {
        if (montgomery) fe_out(v+i, v+i);
        if (!felt_valid(v+i)) exit(1);
        for (j = 0; j < 4; ++j)
            sum = (sum ^ v[i].limb[j])*0x9e3779b97f4a7c15UL;
    }
    printf("%s %.4f %016lx\n", name, elapsed/count, sum);
}

static Word state = 0x863e0d001181adc0UL;

static Word next_word(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

int main(int argc, char **argv)
{
    Felt rhs[256], narrow[256], factor[256], v[LANES];
    Fe b[256];
    double start;
    int i, j, k;

    if (argc > 2) return 2;
    if (argc == 2) {
        char *end;

        errno = 0;
        state ^= strtoul(argv[1], &end, 10);
        if (errno || end == argv[1] || *end || !state) return 2;
    }

    /* Each result feeds a subsequent call. Keep the other operand in
       a 256-element working set, with distinct seeds for each lane. */
    for (i = 0; i < 256; ++i) {
        for (j = 0; j < 4; ++j) rhs[i].limb[j] = next_word();
        rhs[i].limb[3] >>= 5;
        rhs[i].limb[0] |= 1;
        narrow[i] = rhs[i];
        narrow[i].limb[2] = narrow[i].limb[3] = 0;
        factor[i] = narrow[i];
        factor[i].limb[1] = 0;
        if (i % 3 == 0) factor[i].limb[0] &= 0xffffffffUL;
        if (i % 3 == 1) factor[i].limb[0] &= (1UL << 54)-1;
        fe_in(b+i, rhs+i);
    }

    memcpy(v, rhs+48, sizeof v);
    start = now();
    for (i = 0; i < 4*N; ++i) {
        k = i & (LANES-1);
        felt_add(v+k, v+k, rhs+(i & 255));
    }
    report("felt_add", start, 4*N, v, LANES, 0);

    memcpy(v, rhs+48, sizeof v);
    start = now();
    for (i = 0; i < 4*N; ++i) {
        k = i & (LANES-1);
        felt_sub(v+k, v+k, rhs+(i & 255));
    }
    report("felt_sub", start, 4*N, v, LANES, 0);

    memcpy(v, rhs+48, sizeof v);
    start = now();
    for (i = 0; i < N; ++i) {
        k = i & (LANES-1);
        felt_mul(v+k, v+k, rhs+(i & 255));
    }
    report("felt_mul", start, N, v, LANES, 0);

    memcpy(v, narrow+48, sizeof v);
    start = now();
    for (i = 0; i < N; ++i) {
        k = i & (LANES-1);
        v[k].limb[2] = v[k].limb[3] = 0;
        felt_mul(v+k, v+k, narrow+(i & 255));
    }
    report("felt_mul128", start, N, v, LANES, 0);

    memcpy(v, rhs+48, sizeof v);
    start = now();
    for (i = 0; i < N; ++i) {
        k = i & (LANES-1);
        felt_mul(v+k, v+k, factor+(i & 255));
    }
    report("felt_mulword", start, N, v, LANES, 0);

    memcpy(v, rhs+48, sizeof v);
    start = now();
    for (i = 0; i < N; ++i) {
        k = i & (LANES-1);
        felt_mul(v+k, v+k, v+k);
    }
    report("felt_square", start, N, v, LANES, 0);

    memcpy(v, rhs+48, sizeof v);
    start = now();
    for (i = 0; i < N/32; ++i) {
        k = i & (LANES-1);
        if (!felt_div(v+k, v+k, rhs+(i & 255))) return 1;
    }
    report("felt_div", start, N/32, v, LANES, 0);

    memcpy(v, b+48, sizeof v);
    start = now();
    for (i = 0; i < 2*N; ++i) {
        k = i & (LANES-1);
        fe_mul(v+k, v+k, b+(i & 255));
    }
    report("fe_mul", start, 2*N, v, LANES, 1);

    memcpy(v, b+48, sizeof v);
    start = now();
    for (i = 0; i < 2*N; ++i) {
        k = i & (LANES-1);
        fe_sqr(v+k, v+k);
    }
    report("fe_sqr", start, 2*N, v, LANES, 1);

    memcpy(v, b+48, sizeof v);
    start = now();
    for (i = 0; i < 2*N; ++i) {
        k = i & (LANES-1);
        fe_add(v+k, v+k, b+(i & 255));
        fe_sub(v+k, v+k, b+((i+1) & 255), 2);
        fe_tidy(v+k);
    }
    report("fe_add_sub_tidy", start, 2*N, v, LANES, 1);

    memcpy(v, rhs+48, sizeof v);
    start = now();
    for (i = 0; i < N/128; ++i)
        if (!cvm_poseidon(v, v)) return 1;
    report("poseidon", start, N/128, v, 3, 0);
    return 0;
}
