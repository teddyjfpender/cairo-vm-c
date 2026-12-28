/* Paired CPU time per independent permutation. Link the ordinary library.
 * Each repeat uses fresh input and alternates the measured order. All
 * words of both outputs are checked outside the clock. For a separate
 * uncompressed round oracle see tests/poseidon.py. */
#define _POSIX_C_SOURCE 200809L
#include "poseidon.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { MAX_ROWS = 512 };
static Felt samples[2][3*MAX_ROWS];

static unsigned long now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t)) exit(1);
    return 1000000000UL*(unsigned long)t.tv_sec + (unsigned long)t.tv_nsec;
}

static unsigned long word(unsigned long *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 7;
    *seed ^= *seed << 17;
    return *seed;
}

static double timed(size_t width, size_t count, int many)
{
    size_t i;
    unsigned long start, elapsed;
    Felt *s = samples[many];
    start = now();
    if (many) {
        for (i = 0; i < count; i += width)
            if (!cvm_poseidon_many(s+3*i,width)) exit(1);
    } else {
        for (i = 0; i < count; ++i)
            if (!cvm_poseidon(s+3*i,s+3*i)) exit(1);
    }
    elapsed = now()-start;
    if (!elapsed) exit(1);
    return (double)elapsed/count;
}

int main(void)
{
    static const size_t widths[] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,31,32,33,64};
    size_t i, j, k, width, count;
    int round, first;
    double cost[2];
    unsigned long seed = 0x384f453e36a7UL, digest;

    puts("lanes,width,rows,round,first,scalar_ns,many_ns,speedup,digest");
    for (i = 0; i < sizeof widths / sizeof *widths; ++i) {
        width = widths[i];
        count = MAX_ROWS / width * width;
        for (round = -1; round < 12; ++round) {
            for (j = 0; j < 3*count; ++j) {
                for (k = 0; k < 4; ++k)
                    samples[0][j].limb[k] = word(&seed);
                samples[0][j].limb[3] >>= 5;
            }
            memcpy(samples[1],samples[0],3*count*sizeof(Felt));
            first = round % 2 == 0;
            cost[first] = timed(width,count,first);
            cost[!first] = timed(width,count,!first);
            if (memcmp(samples[0],samples[1],3*count*sizeof(Felt))) return 1;
            if (round < 0) continue;
            digest = 0;
            for (j = 0; j < 3*count; ++j)
                for (k = 0; k < 4; ++k)
                    digest = digest*0x9e3779b97f4a7c15UL + samples[0][j].limb[k];
            printf("%lu,%lu,%lu,%d,%s,%.3f,%.3f,%.6f,%016lx\n",
                   (unsigned long)cvm_poseidon_width(), (unsigned long)width,
                   (unsigned long)count, round, first ? "many" : "scalar",
                   cost[0],cost[1],cost[0]/cost[1],digest);
        }
    }
    return 0;
}
