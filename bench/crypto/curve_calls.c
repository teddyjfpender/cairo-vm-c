/* Measure immutable curve-table setup separately from steady-state
 * FieldSqrt. Build with the same source in each checkout, for example
 * cc -O3 -std=c89 -Iinclude bench/crypto/curve_calls.c build/libcvm.a -o build/curve_calls
 * Pass an optional seed. Rows give CPU ns per call and a checksum. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ec.h"
#include "extra.h"

#define COUNT 512
#define PASSES 4
#define SETUPS 7

static unsigned long now(void)
{
    struct timespec t;

    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) abort();
    return (unsigned long)t.tv_sec*1000000000UL + (unsigned long)t.tv_nsec;
}

static unsigned long digest(unsigned long d, const Felt *value)
{
    int j;

    for (j = 0; j < 4; ++j) d = 257*d + value->limb[j];
    return d;
}

int main(int argc, char **argv)
{
    CvmCurveTable *table;
    Felt input[COUNT], expected[COUNT], x, out;
    unsigned long start, elapsed, seed, check, want;
    int i, j, pass;

    seed = argc > 1 ? strtoul(argv[1], NULL, 0) : 130001;
    elapsed = 0;
    table = NULL;
    for (i = 0; i < SETUPS; ++i) {
        start = now();
        table = cvm_curve_table_new();
        elapsed += now()-start;
        if (!table) return 1;
        if (i+1 < SETUPS) cvm_curve_table_free(table);
    }
    printf("curve_setup %.3f %d\n", elapsed/(double)SETUPS, SETUPS);
    /* Alternate x^2 and 3*x^2. Three is a fixed nonsquare, so
     * the two FieldSqrt branches are equally represented. */
    for (i = 0; i < COUNT; ++i) {
        for (j = 0; j < 4; ++j) {
            seed = seed * 6364136223846793005UL + 1442695040888963407UL;
            x.limb[j] = seed ^ (seed >> 31);
        }
        x.limb[3] >>= 5;
        felt_mul(input+i, &x, &x);
        if (i & 1) {
            felt_add(&x, input+i, input+i);
            felt_add(input+i, input+i, &x);
        }
        if (!cvm_field_sqrt(expected+i, input+i) ||
            !cvm_field_sqrt_fast(&out, input+i, table) ||
            memcmp(&out, expected+i, sizeof out)) return 1;
    }
    want = check = 0;
    for (pass = 0; pass < PASSES; ++pass)
        for (i = 0; i < COUNT; ++i) want = digest(want, expected+i);
    start = now();
    for (pass = 0; pass < PASSES; ++pass) {
        for (i = 0; i < COUNT; ++i) {
            if (!cvm_field_sqrt_fast(&out, input+i, table)) return 1;
            check = digest(check, &out);
        }
    }
    elapsed = now()-start;
    cvm_curve_table_free(table);
    if (check != want) return 1;
    printf("field_sqrt %.3f %lu\n", elapsed/(double)(COUNT*PASSES), check);
    return 0;
}
