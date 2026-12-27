/* Full SHA-2 syscall chains through the public worker API.
 *
 * make build/libcvm.a
 * cc -std=c89 -O3 -Iinclude -Iexamples -Itests bench/crypto/sha_calls.c \
 *    tests/contract.c tests/shown.c build/libcvm.a -o build/sha_calls
 * build/sha_calls [target_blocks_per_case]
 * Omit tests/shown.c on older revisions where that file is absent.
 *
 * Each JSON line measures repeated calls of a compiled contract. Time
 * includes argument transfer, execution, receipt production and checking.
 * Engine creation, compilation, input generation and one warmup per case
 * are outside the timer. Use the same driver on both library builds. */
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <time.h>
#include "contract.h"

#ifdef NDEBUG
#error "tests/contract.c needs assertions enabled"
#endif

#define LONG_CHAIN 128
static Script script;
static Felt input[8 + LONG_CHAIN*16];

/* Hashlib reference digests. For a chain of n blocks, hash
 * bytes((i + i//256) & 255 for i in range((n-1)*block_bytes)) + b'abc'.
 * Only the last block contains padding. */
static const CvmWord digest[2][2][8] = {
    {
        {0xba7816bfUL, 0x8f01cfeaUL, 0x414140deUL, 0x5dae2223UL,
         0xb00361a3UL, 0x96177a9cUL, 0xb410ff61UL, 0xf20015adUL},
        {0xa3049635UL, 0xafb59febUL, 0x8da3c344UL, 0x050d8ca9UL,
         0x93b55feaUL, 0xef8fbd30UL, 0x7388ed2dUL, 0x3dc0c676UL}
    }, {
        {0xddaf35a193617abaUL, 0xcc417349ae204131UL, 0x12e6fa4e89a97ea2UL, 0x0a9eeee64b55d39aUL,
         0x2192992a274fc1a8UL, 0x36ba3c23a3feebbdUL, 0x454d4423643ce80eUL, 0x2a9ac94fa54ca49fUL},
        {0x229efacf26755191UL, 0x4120eba020be3816UL, 0x7ba2bb1ad114e162UL, 0x7ef8b60c25dc0d7fUL,
         0x8ba72826e418f890UL, 0x7e20d86bb9e47d22UL, 0xe0d5cb81d17a71edUL, 0xd65c4d43f6c91ab5UL}
    }
};

static void arguments(int wide, CvmWord blocks)
{
    static const CvmWord iv[8] = {
        0x6a09e667f3bcc908UL, 0xbb67ae8584caa73bUL, 0x3c6ef372fe94f82bUL, 0xa54ff53a5f1d36f1UL,
        0x510e527fade682d1UL, 0x9b05688c2b3e6c1fUL, 0x1f83d9abfb41bd6bUL, 0x5be0cd19137e2179UL
    };
    CvmWord i, j, x, k, bytes;
    bytes = wide ? 8 : 4;
    memset(input,0,sizeof input);
    for (i = 0; i < 8; ++i) input[i] = num(wide ? iv[i] : iv[i] >> 32);
    k = 0;
    for (i = 8; i < 8+16*(blocks-1); ++i) {
        x = 0;
        for (j = 0; j < bytes; ++j, ++k)
            x = (x << 8) | ((k+k/256) & 255);
        input[i] = num(x);
    }
    input[i] = num(wide ? 0x6162638000000000UL : 0x61626380UL);
    input[i+15] = num(8*(k+3));
}

static void program(Script *s, int wide, CvmWord blocks)
{
    CvmWord i;
    size_t state;
    memset(s,0,sizeof *s);
    entry(s,CVM_EXTERNAL,num(1));
    state = 0;
    for (i = 0; i < blocks; ++i) {
        ask(s,wide ? "Sha512ProcessBlock" : "Sha256ProcessBlock");
        if (i) copy(s,state);           /* pointer returned by the last syscall */
        else arg(s,0);                  /* IV */
        arg(s,8+16*i);
        state = answer(s,4,1)+2;
    }
    /* Like leave(), but return the final eight words as [state,state+8). */
    counter(s);
    op(s,0x482680017ffb8000UL);
    op(s,s->cursor);
    push(s,num(0));
    load_from(s,state);
    op(s,0x482480017fff8000UL);
    op(s,8);
    op(s,0x208b7fff7fff7ffeUL);
}

#ifdef CHECK_SHA_FAULTS
/* Type errors belong to the packet parser, before charging or reading
 * either span. Exercise every packet that shares this two-pointer path,
 * with a bad first argument, a bad second, or both. */
static void packet_faults(void)
{
    static const char *const names[] = {
        "Sha256ProcessBlock", "Sha512ProcessBlock", "Secp256k1Add", "Secp256r1Add"
    };
    size_t i, mask, j;
    World w;
    Felt bad;

    for (i = 0; i < sizeof names/sizeof *names; ++i) {
        for (mask = 1; mask < 4; ++mask) {
            memset(&script,0,sizeof script);
            entry(&script,CVM_EXTERNAL,num(1));
            ask(&script,names[i]);
            for (j = 0; j < 2; ++j) {
                if (mask & (1UL << j)) word(&script,100+j);
                else arg(&script,0);
            }
            answer(&script,4,1);
            leave(&script,0,ARGS,0,0);
            open_world(&w,NULL);
            place(&w,0,&script);
            w.call.host = NULL;
            j = mask & 1 ? 0 : 1;
            bad = num(100+j);
            if (run(&w,0,num(1)) != CVM_ENDED ||
                w.r.failure.reason != CVM_WHY_ARGUMENT ||
                w.r.failure.cell != j+2 || !same(&w.r.failure.value,bad)) {
                fprintf(stderr,"Wrong packet fault for %s, mask %lu\n",names[i],(unsigned long)mask);
                exit(1);
            }
            close_world(&w);
        }
    }
}

/* ABI with per-argument fault details. The block is checked before
 * the chaining state. Every offset must report the first bad value,
 * including when another value also exceeds the word width. */
static void faults(int wide)
{
    World w;
    Felt bad;
    size_t j, limb;
    program(&script,wide,1);
    open_world(&w,NULL);
    place(&w,0,&script);
    w.call.host = NULL;
    w.call.args = input;
    w.call.count = 24;
    w.call.gas = 10000+(wide ? 2403810UL : 829995UL);
    for (limb = wide ? 1 : 0; limb < 4; ++limb) {
        for (j = 0; j < 24; ++j) {
            arguments(wide,1);
            bad = num(j);
            bad.limb[limb] |= limb ? 1 : 1UL << 32;
            input[j] = bad;
            if (j != 7 && j != 23) input[j+1].limb[2] = 4;
            if (j >= 8) input[0].limb[1] = 8;
            if (run(&w,0,num(1)) != CVM_ENDED ||
                w.r.failure.reason != CVM_WHY_ARGUMENT ||
                w.r.failure.cell != (j < 8 ? 2UL : 3UL) ||
                !same(&w.r.failure.value,bad)) {
                fprintf(stderr,"Incorrect SHA failure at index %lu, limb %lu\n",
                        (unsigned long)j,(unsigned long)limb);
                exit(1);
            }
            arguments(wide,1);
            if (run(&w,0,num(1)) != CVM_RETURNED || w.r.result_count != 8) exit(1);
        }
    }
    close_world(&w);
}
#endif

static CvmWord now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&ts)) {
        perror("clock_gettime");
        exit(1);
    }
    return (CvmWord)ts.tv_sec*1000000000UL+(CvmWord)ts.tv_nsec;
}

static void measure(int wide, CvmWord blocks, CvmWord calls)
{
    World w;
    Felt expected[8];
    CvmWord i, start, elapsed;
    CvmSys sys;
    sys = wide ? CVM_SYS_SHA512_PROCESS_BLOCK : CVM_SYS_SHA256_PROCESS_BLOCK;
    arguments(wide,blocks);
    program(&script,wide,blocks);
    for (i = 0; i < 8; ++i) expected[i] = num(digest[wide][blocks > 1][i]);
    open_world(&w,NULL);
    place(&w,0,&script);
    w.call.host = NULL;
    w.call.args = input;
    w.call.count = 8+16*blocks;
    w.call.gas = 10000+blocks*(wide ? 2403810UL : 829995UL);
    if (run(&w,0,num(1)) != CVM_RETURNED) {
        is(&w,CVM_RETURNED,CVM_WHY_NOTHING);
        exit(1);
    }
    start = now();
    for (i = 0; i < calls; ++i) {
        if (cvm_worker_call(w.worker,&w.call,&w.r) != CVM_RETURNED ||
            w.r.status != CVM_RETURNED || w.r.failure.reason != CVM_WHY_NOTHING ||
            w.r.gas_used != w.call.gas || w.r.gas_left || w.r.calls != 1 ||
            w.r.total.steps != 8*blocks+6 || w.r.total.syscall_count <= (size_t)sys ||
            w.r.total.syscalls[sys].count != blocks || w.r.total.syscalls[sys].items ||
            w.r.result_count != 8 || memcmp(w.r.result,expected,sizeof expected)) {
            fprintf(stderr,"SHA-%d, %lu blocks, receipt or digest mismatch at call %lu\n",
                    wide ? 512 : 256,blocks,i);
            exit(1);
        }
    }
    elapsed = now()-start;
    printf("{\"algorithm\":\"sha%d\",\"blocks\":%lu,\"calls\":%lu,\"cpu_ns\":%lu,"
           "\"ns_per_call\":%.2f,\"steps\":%lu,\"gas\":%lu,\"digest\":\"",
           wide ? 512 : 256,blocks,calls,elapsed,(double)elapsed/calls,
           w.r.total.steps,w.r.gas_used);
    for (i = 0; i < 8; ++i) printf(wide ? "%016lx" : "%08lx",w.r.result[i].limb[0]);
    puts("\"}");
    close_world(&w);
}

int main(int argc, char **argv)
{
    char *end;
    int wide;
    long target;
    target = 65536;
    if (argc > 1) {
        target = strtol(argv[1],&end,10);
        if (argc != 2 || *end || target < 1 || target > 100000000) {
            fprintf(stderr,"usage: sha_calls [target_blocks_per_case (1..100000000)]\n");
            return 2;
        }
    }
#ifdef CHECK_SHA_FAULTS
    packet_faults();
#endif
    for (wide = 0; wide < 2; ++wide) {
#ifdef CHECK_SHA_FAULTS
        faults(wide);
#endif
        measure(wide,1,(CvmWord)target);
        measure(wide,LONG_CHAIN,((CvmWord)target+LONG_CHAIN-1)/LONG_CHAIN);
    }
    return 0;
}
