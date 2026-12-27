#define _POSIX_C_SOURCE 200809L
#include "blake.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef NDEBUG
#error "The benchmark relies on assertions"
#endif
#include "../perseverance/opcode.c"

static uint64_t t(void)
{
    struct timespec a;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &a)) abort();
    return a.tv_sec * 1000000000ul + a.tv_nsec;
}
static uint64_t rng = 12345;
static uint64_t r(void)
{
    rng = rng * 0x495715293762b7ddul + 3ul;
    return rng ^ (rng >> 33);
}
/* Fresh state, code, input transfer and full readback in every sample.
   An inner clock isolates execution of multi-instruction programs. */
static void vm(int n, int rep, int mode)
{
    unsigned out[8 * 1024], want[8 * 1024];
    unsigned h[8], *m = calloc(16 * n, sizeof(unsigned));
    Felt *code = calloc(n, sizeof(Felt));
    unsigned long *cells = calloc(3 * (3 * n + 2), sizeof(unsigned long));
    assert(cells && code && m);
    for (int i = 0; i < 8; i++)
        h[i] = r();
    for (int i = 0; i < 16 * n; i++)
        m[i] = r();
    cells[0] = 1;
    cells[1] = 2;
    cells[4] = 64;
    for (int i = 0; i < n; i++) {
        int start = mode == 2 ? n + 2 : 2;
        int off = start + i;
        code[i].limb[0] = 0x880b000080008001UL + ((32768UL + off) << 32);
        if (mode == 2) {
            code[i].limb[0] += ((unsigned long)i + 2) << 16;
            cells[3 * (2 + i)] = 1;
            cells[3 * (2 + i) + 1] = i ? 4 : 2;
            cells[3 * (2 + i) + 2] = i ? 8 * (i - 1) : 0;
        }
        cells[3 * off] = 1;
        cells[3 * off + 1] = 3;
        cells[3 * off + 2] = 16 * i;
        cells[3 * (off + n)] = 1;
        cells[3 * (off + n) + 1] = 4;
        cells[3 * (off + n) + 2] = 8 * i;
    }
    for (int i = 0; i < n; i++)
        cvm_blake_compress(want + 8 * i, mode == 2 && i ? want + 8 * (i - 1) : h, m + 16 * i, 64,
                           0);
    uint64_t a = t(), inner = 0;
    for (int j = 0; j < rep; j++) {
        Run *vm = opcode_new(code, n, h, m);
        if (!vm || !opcode_stack(vm, cells, (mode == 2 ? 3 : 2) * n + 2))
            abort();
        size_t ap = (mode == 2 ? 2 : 1) * n + 2;
        uint64_t run = n > 1 ? t() : 0;
        if (!opcode_run(vm, ap, 0))
            abort();
        if (n > 1)
            inner += t() - run;
        opcode_output(vm, out);
        assert(!memcmp(want, out, 8 * n * sizeof(unsigned)));
        opcode_free(vm);
    }
    uint64_t elapsed = t() - a;
    printf("%s_%d %.3f %u\n", mode ? "chain" : "independent", n, elapsed / (double)rep,
           out[8 * n - 1]);
    if (n > 1)
        printf("%s_run_%d %.3f %u\n", mode ? "chain" : "independent", n, inner / (double)rep,
               out[8 * n - 1]);
    free(code);
    free(m);
    free(cells);
}
static void hash(int n, int mode, int rep)
{
    Felt *in = calloc(n * 2, sizeof(Felt)), out[n];
    assert(in);
    for (int i = 0; i < 2 * n; i++) {
        in[i].limb[0] = r();
        in[i].limb[1] = r();
        in[i].limb[2] = r();
        in[i].limb[3] = r() >> 5;
    }
    uint64_t a = t();
    for (int i = 0; i < rep; i++) {
        if (mode == 0)
            cvm_blake_pairs(out, (const Felt (*)[2])in, n);
        else
            cvm_blake_felts(out, in, n);
    }
    uint64_t b = t();
    printf("%s_%d %.3f %lu\n", mode ? "felts" : "pairs", n, (b - a) / (double)rep, out[0].limb[0]);
    if (!mode)
        for (int j = 0; j < n; j++) {
            Felt ref;
            cvm_blake_felts(&ref, in + 2 * j, 2);
            assert(!memcmp(&ref, out + j, sizeof ref));
        }
    free(in);
}
static void mixed(int n, int mode, int rep)
{
    Felt *in = calloc(n * 300, sizeof(Felt)), out[n];
    CvmMessage msgs[n];
    assert(in);

    for (int i = 0; i < n; i++) {
        int z = 1 + r() % 17;
        int m = mode == 1 ? (i == 0 ? 1 : 300) : 1 + z * z;
        msgs[i].count = m;
        msgs[i].data = in + i * 300;

        for (int j = i * 300; j < i * 300 + m; j++) {
            in[j].limb[0] = r() >> 1;
            if (r() & 1) {
                in[j].limb[1] = r();
                in[j].limb[2] = r();
                in[j].limb[3] = r() >> 5;
            }
        }
    }
    uint64_t a = t();
    for (int i = 0; i < rep; i++)
        cvm_blake_many(out, msgs, n);
    uint64_t b = t();
    printf("%s_%d %.3f %lu\n", mode ? "skew" : "mixed", n, (b - a) / (double)rep,
           out[n - 1].limb[0]);
    for (int j = 0; j < n; j++) {
        Felt ref;
        cvm_blake_felts(&ref, msgs[j].data, msgs[j].count);
        assert(!memcmp(&ref, out + j, sizeof ref));
    }
    free(in);
}
#ifdef HOST_DIGESTS
#include "digest.h"
static void bytes(size_t n)
{
    static unsigned char input[1048576];
    unsigned char out[32];
    uint64_t start;
    size_t i, reps;

    for (i = 0; i < n; ++i)
        input[i] = (unsigned char)r();
    reps = n == sizeof input ? 8 : 50000;
#define TIME(name, call)                                                                           \
    do {                                                                                           \
        start = t();                                                                               \
        for (i = 0; i < reps; ++i)                                                                 \
            call;                                                                                  \
        printf("%s_%zu %.3f %u\n", name, n, (t() - start) / (double)reps, (unsigned)out[0]);       \
    } while (0)
    TIME("blake3", cvm_blake3(out, input, n));
    TIME("sha3", cvm_sha3_256(out, input, n));
    TIME("shake128", cvm_shake128(out, 32, input, n));
    TIME("shake256", cvm_shake256(out, 32, input, n));
#undef TIME
}
#endif
int main(int argc, char **argv)
{
    if (argc > 1)
        rng = strtoul(argv[1], NULL, 0);
    vm(1, 16384, 0);
    vm(1024, 16, 0);
    vm(1024, 16, 2);
    hash(1, 0, 50000);
    hash(15, 0, 5000);
    hash(1024, 0, 128);
    hash(2000, 2, 80);
    mixed(256, 0, 8);
    mixed(16, 1, 40);
#ifdef HOST_DIGESTS
    bytes(32);
    bytes(1048576);
#endif
    return 0;
}
