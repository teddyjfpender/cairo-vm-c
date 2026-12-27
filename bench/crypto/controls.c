/* Same-process controls. For BLAKE2s compare the two revisions. For the
 * new byte APIs, compare this revision with and without CVM_USE_SIMD.
 * Alternate the first library at each trial and compare every output. */
#define _POSIX_C_SOURCE 200809L
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "blake.h"
#include "digest.h"

typedef unsigned char Byte;
typedef struct {
    void (*pairs)(Felt *,const Felt (*)[2],size_t);
    void (*block)(unsigned *,const unsigned *,const unsigned *,unsigned,int);
    void (*blake3)(Byte *,const Byte *,size_t);
    void (*sha3)(Byte *,const Byte *,size_t);
    void (*shake128)(Byte *,size_t,const Byte *,size_t);
    void (*shake256)(Byte *,size_t,const Byte *,size_t);
} Methods;

static unsigned long now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&ts)) abort();
    return ts.tv_sec*1000000000UL+ts.tv_nsec;
}

static void bind_methods(Methods *m, const char *vm, const char *digests)
{
    void *a = dlopen(vm,RTLD_NOW|RTLD_LOCAL);
    void *b = dlopen(digests,RTLD_NOW|RTLD_LOCAL);
    void *p;
    if (!a || !b) abort();
#define GET(field,lib,name) do { \
    p = dlsym(lib,"cvm_" #name); \
    if (!p || sizeof m->field != sizeof p) abort(); \
    memcpy(&m->field,&p,sizeof p); \
} while (0)
    GET(pairs,a,blake_pairs);
    GET(block,a,blake_compress);
    GET(blake3,b,blake3);
    GET(sha3,b,sha3_256);
    GET(shake128,b,shake128);
    GET(shake256,b,shake256);
#undef GET
}

static unsigned long generate(void)
{
    static unsigned long state = 831923;
    state = 6364136223846793005UL * state + 1442695040888963407UL;
    return state ^ (state >> 31);
}

int main(int argc, char **argv)
{
    static const size_t lengths[] = {32, 1024, 2048, 3072, 4096, 16384, 1048576};
    static Byte data[1048576], out[2][32];
    static Felt in[1024][2], pairs[2][1024];
    unsigned block[16], state[2][8];
    unsigned long start;
    Methods m[2];
    int trial, i, j, k, side, rep;
    size_t n, index;
    double elapsed[2];
    if (argc != 4 && argc != 5) return 2;
    bind_methods(&m[0],argv[1],argv[2]);
    bind_methods(&m[1],argv[3],argc == 5 ? argv[4] : argv[3]);
#define PAIR(name,reps,call,results) do { \
    for (k = 0; k < 2; ++k) { \
        side = (trial+k)%2; \
        start = now(); \
        for (i = 0; i < (reps); ++i) m[side].call; \
        elapsed[side] = (now()-start)/(double)(reps); \
    } \
    if (memcmp(results[0],results[1],sizeof results[0])) abort(); \
    printf("%s_%zu %.3f %.3f\n",name,n,elapsed[0],elapsed[1]); \
} while (0)
    for (trial = 0; trial < 60; ++trial) {
        for (i = 0; i < 1024; ++i) for (j = 0; j < 2; ++j) {
            for (k = 0; k < 4; ++k) in[i][j].limb[k] = generate();
            in[i][j].limb[3] >>= 5;
        }
        for (i = 0; i < 16; ++i) block[i] = (unsigned)generate();
        for (i = 0; i < 8; ++i) state[0][i] = state[1][i] = (unsigned)generate();
        for (i = 0; i < (int)sizeof data; ++i) data[i] = (Byte)generate();
        n = 1024;
        PAIR("pairs",64,pairs(pairs[side],(const Felt (*)[2])in,n),pairs);
        n = 64;
        PAIR("compression",16384,block(state[side],state[side],block,i,0),state);
        for (index = 0; index < sizeof lengths / sizeof lengths[0]; ++index) {
            n = lengths[index];
            rep = n == 32 ? 16384 : (int)(3 * sizeof data / n);
            PAIR("blake3",rep,blake3(out[side],data,n),out);
            rep = n == 32 ? 4096 : (int)(sizeof data / n);
            PAIR("sha3",rep,sha3(out[side],data,n),out);
            PAIR("shake128",rep,shake128(out[side],32,data,n),out);
            PAIR("shake256",rep,shake256(out[side],32,data,n),out);
        }
    }
    return 0;
}
