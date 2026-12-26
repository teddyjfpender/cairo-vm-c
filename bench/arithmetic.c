/* Build after make with
 * cc -std=c89 -O3 -Iinclude bench/arithmetic.c build/libcvm.a -o build/arithmetic
 * Timed batches report ANSI C process CPU time, excluding input generation,
 * direct-vs-table correctness checks, and table construction (listed separately).
 * Each call uses fresh deterministic inputs. Report an output checksum so
 * timings can be compared across backends on the same sample. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "felt.h"
#include "curve.h"
#include "../src/pedersen.h"
#include "poseidon.h"

static unsigned long state = 218;

static unsigned long next_word(void)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

static void generate(Felt *f, int small)
{
    f->limb[0] = next_word();
    f->limb[1] = small ? 0 : next_word();
    f->limb[2] = small ? 0 : next_word();
    f->limb[3] = small ? 0 : next_word() >> 5;
}

static void report(const char *name, clock_t start, unsigned long count,
                   unsigned long digest)
{
    clock_t stop;

    stop = clock();
    if (start == (clock_t)-1 || stop == (clock_t)-1 || stop < start)
        exit(EXIT_FAILURE);
    printf("%s %lu %.2f %lx\n", name, count,
           1.0e9 * (stop - start) / CLOCKS_PER_SEC / count, digest);
}

enum Op {
    ADD, MUL, MUL32, MUL64, MUL_ZERO, SQR, DIV, ZERO_DIV,
    POSEIDON, PEDERSEN, PEDERSEN_PARTS, PEDERSEN_SMALL
};

static int batch(enum Op op, const CvmPedersenTable *table,
                 const Felt *inputs, unsigned long count)
{
    static const char *const names[] = {
        "felt_add", "felt_mul", "felt_mul_32", "felt_mul_160x64", "felt_mul_zero",
        "felt_square", "felt_div", "felt_zero_numerator",
        "poseidon", "pedersen_full", "pedersen_parts", "pedersen_64"
    };
    CvmPoint left, right;
    const Felt *x;
    Felt r[3], narrow, small = {{0,0,0,0}};
    clock_t start;
    unsigned long i, hash;

    hash = 0;
    start = clock();
    for (i = 0; i < count; ++i) {
        x = inputs + 3*i;
        switch (op) {
        case ADD: felt_add(r, x, x+1); break;
        case MUL: felt_mul(r, x, x+1); break;
        case MUL32:
            small.limb[0] = x[1].limb[0] & 0xffffffffUL;
            felt_mul(r, x, &small);
            break;
        case MUL64:
            narrow = *x;
            narrow.limb[3] = 0;
            narrow.limb[2] &= 0xffffffffUL;
            small.limb[0] = x[1].limb[0];
            felt_mul(r, &narrow, &small);
            break;
        case MUL_ZERO: felt_mul(r, x, &small); break;
        case SQR: felt_mul(r, x, x); break;
        case DIV: if (!felt_div(r, x, x+1)) return 0; break;
        case ZERO_DIV: if (!felt_div(r, &small, x+1)) return 0; break;
        case POSEIDON: if (!cvm_poseidon(r, x)) return 0; break;
        case PEDERSEN_PARTS:
            /* Both component-cache entries miss, with no lookup cost.
               Same input array and checksum as pedersen_full. */
            cvm_pedersen_part(&left, x, 0, table);
            cvm_pedersen_part(&right, x+1, 1, table);
            cvm_pedersen_combine(r, &left, &right);
            break;
        default: if (!cvm_pedersen_fast(r, x, table)) return 0; break;
        }
        hash = (hash * 65599) ^ r[0].limb[0];
    }
    report(names[op], start, count, hash);
    return 1;
}

/* Timed parses consume prebuilt strings. Four 18-digit groups are
   always below p, so every decimal input has a canonical value. */
static int text_batch(const Felt *inputs, unsigned long n)
{
    const unsigned long base = 1000000000000000000UL;
    const unsigned long *x;
    char (*words)[73];
    unsigned long i, hash;
    clock_t start;
    Felt parsed;
    int decimal;

    words = malloc(n * sizeof *words);
    if (!words) return 0;
    hash = 0;
    start = clock();
    for (i = 0; i < n; ++i) {
        felt_hex(words[i], inputs+i);
        hash = 65599*hash ^ (unsigned long)words[i][2];
    }
    report("felt_hex", start, n, hash);
    for (decimal = 0; decimal <= 1; ++decimal) {
        if (decimal) {
            for (i = 0; i < n; ++i) {
                x = inputs[i].limb;
                sprintf(words[i], "%018lu%018lu%018lu%018lu", x[0]%base,
                        x[1]%base, x[2]%base, x[3]%base);
            }
        }
        hash = 0;
        start = clock();
        for (i = 0; i < n; ++i) {
            if (!felt_parse(&parsed, words[i])) {
                free(words);
                return 0;
            }
            hash = 65599*hash ^ parsed.limb[0];
        }
        report(decimal ? "felt_parse_dec" : "felt_parse_hex", start, n, hash);
    }
    free(words);
    return 1;
}

static int run(const CvmPedersenTable *table, Felt *inputs, unsigned long n)
{
    unsigned long i, j;
    Felt direct, fast;
    int small, op;

    for (small = 0; small <= 1; ++small) {
        for (i = 0; i < n*3; ++i)
            generate(&inputs[i], small);
        for (i = 0; i < n && i < 4; ++i) {
            if (!cvm_pedersen(&direct, inputs+3*i) ||
                !cvm_pedersen_fast(&fast, inputs+3*i, table))
                return 0;
            for (j = 0; j < 4; ++j)
                if (direct.limb[j] != fast.limb[j]) return 0;
        }
        if (!small) {
            if (!text_batch(inputs, n)) return 0;
            for (op = ADD; op <= PEDERSEN_PARTS; ++op)
                if (!batch((enum Op)op, table, inputs, n)) return 0;
        } else if (!batch(PEDERSEN_SMALL, table, inputs, n)) return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    unsigned long n, repeats;
    char *end;
    clock_t start;
    CvmPedersenTable *table;
    Felt *inputs;
    int valid;

    n = 2000;
    repeats = 5;
    if (argc > 3) return 2;
    if (argc > 1) {
        n = strtoul(argv[1], &end, 10);
        if (*end || !n || n > 1000000) return 2;
    }
    if (argc > 2) {
        repeats = strtoul(argv[2], &end, 10);
        if (*end || !repeats || repeats > 1000) return 2;
    }
    puts("operation calls cpu_ns_per_call checksum");
    start = clock();
    table = cvm_pedersen_table_new();
    if (!table) return EXIT_FAILURE;
    report("table_setup", start, 1, 0);
    inputs = malloc(3 * n * sizeof *inputs);
    valid = inputs != NULL;
    while (valid && repeats--)
        valid = run(table, inputs, n);
    free(inputs);
    cvm_pedersen_table_free(table);
    return valid ? EXIT_SUCCESS : EXIT_FAILURE;
}
