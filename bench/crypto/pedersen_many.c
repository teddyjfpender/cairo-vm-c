/* Independent public pairs, through the same immutable table on both
 * sides. Build from the repository root and run with an optional seed.
 *
 * cc -O3 -march=native -DCVM_USE_INT128 -Iinclude src/felt.c src/curve.c \
 *    src/ec.c src/extra.c src/natural.c \
 *    bench/crypto/pedersen_many.c -o build/pedersen-many
 * build/pedersen-many 0x216
 *
 * Each CSV row is a paired sample, in process CPU nanoseconds per hash.
 * Take the median of the per-row speedups for each workload and width.
 * Twelve warm repeats reuse the same corpus. A prepared table contains
 * the full fixed left word for prepared_left and prepared_u64. The right
 * operand is respectively full-width or one random 64-bit word.
 * Generation, table setup, reference calls, warmup and all byte checks
 * stay outside both clocks. No VM, state lookup or receipt is timed. */
#include "curve.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { RANDOM_WORDS, SMALL_WORDS, FIXED_LEFT, FIXED_SMALL, RIGHT_ONE, CASES };
static const char *const names[CASES] = {
    "random", "u64", "prepared_left", "prepared_u64", "right_one"
};
enum { N = 256, ROUNDS = 12 };
static Felt pairs[2*N], original[2*N], result[N], expected[N];

static unsigned long next_word(unsigned long *seed)
{
    unsigned long x;
    x = *seed += 0x9e3779b97f4a7c15UL;
    x = (x ^ (x >> 30))*0xbf58476d1ce4e5b9UL;
    x = (x ^ (x >> 27))*0x94d049bb133111ebUL;
    return x ^ (x >> 31);
}

static Felt sample(unsigned long *seed)
{
    Felt x;
    int i;
    for (i = 0; i < 4; ++i) x.limb[i] = next_word(seed);
    x.limb[3] >>= 5;
    return x;
}

static int prepare(int kind, unsigned long seed, const Felt *left)
{
    static const Felt one = {{1,0,0,0}};
    size_t i, j;
    for (i = 0; i < 2*N; ++i) {
        pairs[i] = sample(&seed);
        if (kind == SMALL_WORDS || kind == FIXED_SMALL)
            for (j = 1; j < 4; ++j) pairs[i].limb[j] = 0;
        if (!(i%2) && (kind == FIXED_LEFT || kind == FIXED_SMALL)) pairs[i] = *left;
        if (i%2 && kind == RIGHT_ONE) pairs[i] = one;
    }
    memcpy(original,pairs,sizeof pairs);
    for (i = 0; i < N; ++i)
        if (!cvm_pedersen(expected+i,pairs+2*i)) return 0;
    return !memcmp(original,pairs,sizeof pairs);
}

static int trial(size_t width, size_t count, int batch, const CvmPedersenTable *table,
                 double *ns)
{
    clock_t start, end;
    size_t i;
    memset(result,0xff,sizeof result);
    start = clock();
    if (batch) {
        for (i = 0; i < count; i += width)
            if (!cvm_pedersen_many(result+i,pairs+2*i,width,table)) return 0;
    } else {
        for (i = 0; i < count; ++i)
            if (!cvm_pedersen_fast(result+i,pairs+2*i,table)) return 0;
    }
    end = clock();
    if (start == (clock_t)-1 || end == (clock_t)-1 || end <= start ||
        memcmp(original,pairs,sizeof pairs) ||
        memcmp(result,expected,count*sizeof *result)) return 0;
    *ns = 1e9*(end-start)/CLOCKS_PER_SEC/count;
    return 1;
}

static int compare(int kind, size_t width, const CvmPedersenTable *table, unsigned long seed)
{
    const size_t count = N/width*width;
    unsigned long digest;
    size_t i, j;
    int first, round;
    double ns[2];

    digest = 0;
    for (i = 0; i < count; ++i)
        for (j = 0; j < 4; ++j)
            digest = digest*257UL + expected[i].limb[j];
    for (round = 0; round <= ROUNDS; ++round) {
        first = (round + kind + (int)width) % 2;
        if (!trial(width,count,first,table,ns+first) ||
            !trial(width,count,!first,table,ns+(!first))) return 0;
        if (round)
            printf("%lu,%s,%lu,%lu,%d,%s,%.3f,%.3f,%.6f,%016lx\n",
                   seed,names[kind],(unsigned long)width,(unsigned long)count,round,
                   first ? "many" : "fast",ns[0],ns[1],ns[0]/ns[1],digest);
    }
    return 1;
}

int main(int argc, char **argv)
{
    static const size_t widths[] = {
        1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,31,32,33,64
    };
    CvmPedersenTable *regular, *prepared, *table;
    unsigned long seed = 0x216UL;
    Felt left;
    size_t i;
    int kind, ok;
    char *end;

    if (argc > 2) return 2;
    if (argc == 2) {
        errno = 0;
        seed = strtoul(argv[1],&end,0);
        if (errno || end == argv[1] || *end) return 2;
    }
    /* Use a separate stream so the chosen left operand is independent
     * of the first random right operand. */
    {
        unsigned long state = seed ^ 0x9e3779b97f4a7c15UL;
        left = sample(&state);
    }
    regular = cvm_pedersen_table_new();
    prepared = cvm_pedersen_table_for_prefix(&left);
    ok = regular && prepared;
    puts("seed,workload,width,pairs,round,first,fast_ns,many_ns,speedup,digest");
    for (kind = 0; kind < CASES && ok; ++kind) {
        table = kind == FIXED_LEFT || kind == FIXED_SMALL ? prepared : regular;
        ok = prepare(kind,seed,&left);
        for (i = 0; i < sizeof widths / sizeof *widths && ok; ++i)
            ok = compare(kind,widths[i],table,seed);
    }
    cvm_pedersen_table_free(prepared);
    cvm_pedersen_table_free(regular);
    if (!ok) fprintf(stderr,"Pedersen setup, clock or scalar comparison failed\n");
    return ok ? 0 : 1;
}
