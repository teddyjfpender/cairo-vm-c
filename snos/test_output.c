/* Synthetic encoder stress. The archive suite checks the actual fields
 * against independent RPC receipts and traces. */
#include "output.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"test_output:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
enum { CAP = 2<<20, ROWS = 4096 };
typedef struct { size_t size, calls, fail; unsigned char bytes[CAP]; } Target;
static Target plain, compressed;
static unsigned char decoded[CAP];
static SnosRead reads[ROWS];

static int write_chunk(void *ctx, const unsigned char *data, size_t size) {
    Target *t = ctx;
    CHECK(size && size <= 65536 && size <= CAP-t->size);
    if (++t->calls == t->fail) return 0;
    memcpy(t->bytes+t->size,data,size);
    t->size += size;
    return 1;
}

static void exercise(SnosFormat format, Target *t, const SnosPending *p) {
    SnosOutput *out = snos_output_new(format,write_chunk,t);
    SnosOutputStats stats;
    CHECK(out && snos_output_write(out,NULL,&stats) && !stats.json_bytes);
    t->fail = 2;
    CHECK(snos_output_write(out,p,&stats) && t->calls == 2);
    CHECK(!stats.json_bytes && !stats.written_bytes);
    t->size = t->calls = t->fail = 0;
    CHECK(!snos_output_write(out,p,&stats) && t->calls > 2);
    CHECK(stats.json_bytes == plain.size && stats.written_bytes == t->size);
    snos_output_free(out);
}

int main(void) {
    BfBlock block = {.number=20};
    BfWitness witness = {0};
    SnosExecution tx = {0};
    SnosPending p = {.input={.height=20,.count=1}};
    p.job.decoded.request.block = &block;
    p.job.capture = (SnosCapture){.count=1,.transactions=&tx,.witnesses=&witness,
                                    .os_reads=reads,.nos=ROWS};
    unsigned long x = 1;
    for (size_t i = 0; i < ROWS; ++i) {
        for (size_t j = 0; j < 4; ++j) {
            x ^= x<<13; x ^= x>>7; x ^= x<<17;
            reads[i].value.limb[j] = x & ((1UL<<59)-1);
            x ^= x<<13; x ^= x>>7; x ^= x<<17;
            reads[i].key.limb[j] = x & ((1UL<<59)-1);
        }
    }
    CHECK(!snos_output_new(SNOS_SUMMARY_JSON,NULL,NULL));
    CHECK(!snos_output_new((SnosFormat)42,write_chunk,NULL));
    exercise(SNOS_WITNESS_JSON,&plain,&p);
    exercise(SNOS_WITNESS_ZSTD,&compressed,&p);
    CHECK(plain.bytes[plain.size-1] == '\n');
    CHECK(ZSTD_findFrameCompressedSize(compressed.bytes,compressed.size) == compressed.size);
    CHECK(ZSTD_decompress(decoded,CAP,compressed.bytes,compressed.size) == plain.size);
    CHECK(!memcmp(plain.bytes,decoded,plain.size));
    CHECK(ZSTD_isError(ZSTD_decompress(decoded,CAP,compressed.bytes,compressed.size-1)));
    compressed.bytes[compressed.size-1] ^= 1;
    CHECK(ZSTD_isError(ZSTD_decompress(decoded,CAP,compressed.bytes,compressed.size)));
    puts("Bounded witness output, retry, frame integrity and JSON parity passed");
    return 0;
}
