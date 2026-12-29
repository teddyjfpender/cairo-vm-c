/* Public fixed-base Pedersen calls. Build against a checkout with
 * cc -O3 -march=native -DCVM_USE_INT128 -Iinclude -Isrc \
 *    bench/crypto/pedersen_calls.c build/libcvm.a -o build/pedersen-calls
 * An optional unsigned seed selects the corpus. Times exclude generation,
 * table creation and all reference calls. Each line reports one operation,
 * process CPU nanoseconds per call and the checksum of all result limbs. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "pedersen.h"

enum { FULL, SHORT, PARTS, MERGE, VARY, LEFT, RIGHT, ONE, CASES };
static const char *const names[CASES] = {
    "pedersen_full", "pedersen_u64", "pedersen_parts", "pedersen_merge",
    "pedersen_vary", "pedersen_fixed_left", "pedersen_fixed_right",
    "pedersen_right_one"
};

#define N 192
typedef struct {
    Felt pair[2], want;
    CvmPoint a, b;
} Sample;
static Sample samples[N];

static unsigned long next_word(unsigned long *state)
{
    unsigned long x;

    x = *state += 0x9e3779b97f4a7c15UL;
    x = (x ^ (x >> 30))*0xbf58476d1ce4e5b9UL;
    x = (x ^ (x >> 27))*0x94d049bb133111ebUL;
    return x ^ (x >> 31);
}

static int run(Felt *out, const Sample *s, int kind,
               const CvmPedersenTable *table, PedersenPrefix *memo)
{
    CvmPoint a, b;

    if (kind == FULL || kind == SHORT)
        return cvm_pedersen_fast(out, s->pair, table);
    if (kind == PARTS) {
        cvm_pedersen_part(&a, s->pair, 0, table);
        cvm_pedersen_part(&b, s->pair+1, 1, table);
        cvm_pedersen_combine(out, &a, &b);
    } else if (kind == MERGE)
        cvm_pedersen_combine(out, &s->a, &s->b);
    else
        return cvm_pedersen_memo(out, s->pair, table, memo);
    return 1;
}

static int measure(int kind, unsigned long seed, const CvmPedersenTable *table)
{
    PedersenPrefix memo;
    Sample *s;
    Felt out;
    clock_t start, end;
    unsigned long digest, expected;
    int i, j, k, n;

    memset(&memo, 0, sizeof memo);
    for (i = 0; i < N; ++i) {
        s = samples+i;
        for (j = 0; j < 2; ++j) {
            for (k = 0; k < 4; ++k)
                s->pair[j].limb[k] = next_word(&seed);
            s->pair[j].limb[3] >>= 5;
            if (kind == SHORT)
                for (k = 1; k < 4; ++k) s->pair[j].limb[k] = 0;
        }
        if (kind == LEFT) s->pair[0] = samples[0].pair[0];
        if (kind == RIGHT) s->pair[1] = samples[0].pair[1];
        if (kind == ONE) {
            memset(s->pair+1, 0, sizeof *s->pair);
            s->pair[1].limb[0] = 1;
        }
        if (kind == MERGE) {
            cvm_pedersen_part(&s->a, s->pair, 0, table);
            cvm_pedersen_part(&s->b, s->pair+1, 1, table);
        }
        if (!cvm_pedersen(&s->want, s->pair) ||
            !run(&out, s, kind, table, &memo) ||
            memcmp(&out, &s->want, sizeof out)) return 0;
    }
    n = kind == MERGE ? 128 : 16;
    expected = 0;
    for (j = 0; j < n; ++j)
        for (i = 0; i < N; ++i)
            for (k = 0; k < 4; ++k)
                expected = expected*257UL + samples[i].want.limb[k];
    memset(&memo, 0, sizeof memo);
    digest = 0;
    start = clock();
    for (j = 0; j < n; ++j)
        for (i = 0; i < N; ++i) {
            if (!run(&out, samples+i, kind, table, &memo)) return 0;
            for (k = 0; k < 4; ++k)
                digest = digest*257UL + out.limb[k];
        }
    end = clock();
    if (start == (clock_t)-1 || end == (clock_t)-1 ||
        end <= start || digest != expected) return 0;
    printf("%s %.3f %lu\n", names[kind],
           1.0e9*(end-start)/CLOCKS_PER_SEC/(N*n), digest);
    return 1;
}

int main(int argc, char **argv)
{
    unsigned long seed;
    CvmPedersenTable *table;
    int i;

    seed = argc > 1 ? strtoul(argv[1], NULL, 0) : 0x2847UL;
    table = cvm_pedersen_table_new();
    if (!table) return 1;
    for (i = 0; i < CASES; ++i)
        if (!measure(i, seed, table)) {
            fprintf(stderr, "Pedersen comparison or clock failed on %s\n", names[i]);
            cvm_pedersen_table_free(table);
            return 1;
        }
    cvm_pedersen_table_free(table);
    return 0;
}
