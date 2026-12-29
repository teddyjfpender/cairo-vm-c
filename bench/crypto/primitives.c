/* Native kernels only. measure.py compares with the matching baseline
 * executable. No clocks in the inner loop and no VM setup here. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "worker.h"
#include "internal.h"
#include "curve_constants.h"
#include "blake.h"
#include "extra.h"

static CvmWord now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)) abort();
    return (CvmWord)t.tv_sec*1000000000UL+(CvmWord)t.tv_nsec;
}

static CvmWord seed;
static CvmWord next_word(void)
{
    seed = seed * 6364136223846793005UL + 1442695040888963407UL;
    return seed ^ (seed >> 31);
}

static void hashes(void)
{
    CvmWord data[16], a[25], b[8], start;
    unsigned state[8], block[16], i;
    const unsigned n = 65536;
    for (i = 0; i < 16; ++i) data[i] = block[i] = (unsigned)next_word();
    for (i = 0; i < 8; ++i) a[i] = b[i] = state[i] = (unsigned)next_word();
    for (i = 8; i < 25; ++i) a[i] = next_word();
#define TIME(name,call,value) do { \
    start = now(); \
    for (i = 0; i < n; ++i) call; \
    printf("%s %.3f %lu\n",name,(now()-start)/(double)n,(CvmWord)(value)); \
} while (0)
    TIME("sha256_block",cvm_sha256_block(b,data),b[0]);
    TIME("sha512_block",cvm_sha512_block(b,data),b[0]);
    TIME("keccak_f",cvm_keccak_f(a),a[0]);
    TIME("blake2s_block",cvm_blake_compress(state,state,block,i,0),state[0]);
#undef TIME
}

/* Exercise the fresh-base path by disabling the optional per-base cache.
 * No repeated-result caching. Compare one whole set to the slow walk. */
static void operations(void)
{
    static const char *names[] = {"ec_op_0","ec_op_1","ec_op_16bit","ec_op_full","ec_op_generator"};
    CvmCurveTable *table;
    Felt in[64][5], out[2], expected[2];
    CvmWord start, check;
    int kind, i, j, count;
    table = cvm_curve_table_new();
    assert(table);
    for (kind = 0; kind < 5; ++kind) {
        for (i = 0; i < 64; ++i) {
            memcpy(in[i],bases[0],2*sizeof(Felt));
            memcpy(in[i]+2,bases[1+i%4],2*sizeof(Felt));
            if (kind == 4) {
                assert(felt_parse(in[i]+2,"0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca"));
                assert(felt_parse(in[i]+3,"0x5668060aa49730b7be4801df46ec62de53ecd11abe43a32873000c36e8dc1f"));
            }
            for (j = 0; j < 4; ++j) in[i][4].limb[j] = kind >= 3 ? next_word() : 0;
            in[i][4].limb[3] >>= 5;
            if (kind < 3) in[i][4].limb[0] = kind == 2 ? 32768+(next_word()&32767) : (CvmWord)kind;
            assert(cvm_ec_op(expected,in[i]));
            assert(cvm_ec_op_fast(out,in[i],table,NULL));
            assert(!memcmp(out,expected,sizeof out));
        }
        count = kind == 0 ? 16384 : kind == 1 ? 4096 : kind == 2 ? 1024 : 256;
        check = 0;
        start = now();
        for (i = 0; i < count; ++i) {
            if (!cvm_ec_op_fast(out,in[i%64],table,NULL)) abort();
            check += out[0].limb[0];
        }
        printf("%s %.3f %lu\n",names[kind],(now()-start)/(double)count,check);
    }
    cvm_curve_table_free(table);
}

/* Cold turnover, amortized setup and a fully warm non-generator.
 * Every row uses one owner slot. The two turnover rows alternate
 * keys, so any derived data must follow the exact owner. */
static void repeated(void)
{
    static const char *names[] = {"ec_op_turnover_4", "ec_op_turnover_32",
                                  "ec_op_warm", "ec_op_warm_sparse"};
    CvmCurveTable *table;
    CvmBases *b;
    Felt in[64][5], out[2], expected[64][2];
    CvmWord start, check;
    int i, j, kind, count;

    table = cvm_curve_table_new();
    assert(table);
    for (kind = 0; kind < 4; ++kind) {
        b = cvm_bases_new(1);
        assert(b);
        for (i = 0; i < 64; ++i) {
            j = kind == 0 ? i/4%2 : kind == 1 ? i/32 : 0;
            memcpy(in[i],bases[0],2*sizeof(Felt));
            memcpy(in[i]+2,bases[1+j],2*sizeof(Felt));
            for (j = 0; j < 4; ++j) in[i][4].limb[j] = next_word();
            in[i][4].limb[3] >>= 5;
            if (kind == 3) {
                memset(in[i]+4,0,sizeof(Felt));
                in[i][4].limb[3] = 1UL << 58;
                in[i][4].limb[0] = 1UL << i;
            }
            assert(cvm_ec_op(expected[i],in[i]));
            assert(cvm_ec_op_fast(out,in[i],table,b));
            assert(!memcmp(out,expected[i],sizeof out));
        }
        check = 0;
        count = kind == 3 ? 1024 : 256;
        start = now();
        for (i = 0; i < count; ++i) {
            j = i%64;
            if (!cvm_ec_op_fast(out,in[j],table,b)) abort();
            if (memcmp(out,expected[j],sizeof out)) abort();
            check += out[0].limb[0];
        }
        printf("%s %.3f %lu\n",names[kind],(now()-start)/(double)count,check);
        cvm_bases_free(b);
    }
    cvm_curve_table_free(table);
}

int main(int argc, char **argv)
{
    seed = argc > 1 ? strtoul(argv[1],NULL,0) : 13;
    hashes();
    operations();
    repeated();
    return 0;
}
