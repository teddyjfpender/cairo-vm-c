/* Public index parser checks and optional same-parent retry qualification
 * with the independently pinned archives supplied by test_snapshot.py. */
#define _POSIX_C_SOURCE 200809L
#include "snapshot_internal.h"
#include "bundle.h"
#include "dispatch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"test_index:%d: %s\n",__LINE__,#x); exit(1); } } while (0)

typedef struct {
    unsigned char *bytes;
    size_t size, calls, fault;
    int corrupt;
} Source;

static int read_at(void *ctx, size_t offset, unsigned char *dst, size_t size) {
    Source *s = ctx;
    ++s->calls;
    if (offset > s->size || !size || size > s->size-offset) return 0;
    if (s->fault == s->calls && !s->corrupt) return 0;
    memcpy(dst,s->bytes+offset,size);
    if (s->fault == s->calls) dst[0] ^= 1;
    return 1;
}

static Source load(const char *path) {
    FILE *f = fopen(path,"rb");
    CHECK(f && !fseek(f,0,SEEK_END));
    long n = ftell(f);
    CHECK(n > 0 && n <= (1L<<30) && !fseek(f,0,SEEK_SET));
    Source s = {.bytes=malloc(n),.size=(size_t)n};
    CHECK(s.bytes && fread(s.bytes,1,n,f) == (size_t)n && !fclose(f));
    return s;
}

static double ms(void) {
    struct timespec t;
    CHECK(!clock_gettime(CLOCK_MONOTONIC,&t));
    return t.tv_sec*1e3+t.tv_nsec*1e-6;
}

static void malformed(CvmEngine *e) {
    unsigned char index[INDEX_HEADER+ROW_BYTES*2+ACCOUNT_ROW+CLASS_ROW] = INDEX_TAG;
    SnosInput s = {.height=17};
    SnosIndexStats stats;
    Source src = {0};
    SnosIndex *reader;
    unsigned char pin[32];
    for (size_t i = 0; i <= sizeof index; ++i) {
        CHECK(snos_snapshot_sha(index,i,pin));
        CHECK(snos_index_open(e,&s,index,i,pin,read_at,&src,1,&reader,&stats));
        CHECK(!reader && !stats.records && !src.calls);
    }
    index[11] = index[15] = 1;
    for (size_t i = 0; i < 3; ++i) {
        index[INDEX_HEADER] = (unsigned char)i;
        CHECK(snos_snapshot_sha(index,sizeof index,pin));
        CHECK(snos_index_open(e,&s,index,sizeof index,pin,read_at,&src,1,&reader,&stats));
        CHECK(!reader && !src.calls);
    }
    CHECK(snos_index_build(e,&s,index,4,pin,1,NULL,NULL,NULL));
    snos_index_free(NULL);
}

static void check_pending(SnosIndex *r, BfSession *session, SnosInput *s, SnosWorkspace *w) {
    const SnosPending *p = snos_index_pending(r);
    CHECK(p && p->before && p->after && p->classes && p->job.capture.count == 4);
    Felt key = p->job.capture.transactions[0].receipt.calls[0].class_hash;
    CHECK(snos_index_code(r,p->classes,&key) && !snos_index_code(r,NULL,&key));
    CHECK(snos_index_stage(r,session,s,w,NULL,NULL));
    /* Exercise the typed provider's exact job and root binding. This
     * deliberately incomplete program must never return an OS result. */
    Felt code[] = {{{0}}};
    size_t caps[16] = {0};
    SnosSite site = {0,SNOS_STATE_ROOTS,{{SNOS_FP,1,0},{SNOS_FP,2,0}}};
    SnosMap map = {.plan={.code=code,.words=1,.capacity=caps,.segments=16,.max_steps=1},
                   .sites=&site,.count=1,.scope_limit=2,.hint_limit=1};
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosProvider os = snos_dispatch_provider(d);
    SnosRun *run;
    SnosReport report;
    for (int i = 0; i < 2; ++i) {
        CHECK(!snos_dispatch_bind_index(d,r));
        CHECK(snos_index_run_os(r,&os,&run,&report) && !run && report.vm && report.capture_bytes);
        CHECK(snos_index_run_os(r,&os,&run,&report) && !run && !report.vm);
    }
    snos_index_discard(r);
    CHECK(!snos_index_pending(r) && snos_dispatch_bind_index(d,r));
    CHECK(snos_index_run_os(r,&os,&run,NULL) && !run);
    snos_dispatch_free(d);
}

static void qualify(CvmEngine *e, char **argv) {
    Source src = load(argv[1]), index = load(argv[2]), batch = load(argv[3]);
    Felt hash;
    SnosInput s;
    CHECK(felt_parse(&hash,argv[4]));
    CHECK(!snos_input_parse(&s,20061000,&hash,(const char *)batch.bytes,batch.size));
    unsigned char digest[32];
    CHECK(snos_snapshot_sha(index.bytes,index.size,digest));
    SnosIndexStats stats;
    SnosIndex *r;
    BfSession *session = bf_session_create(e);
    SnosWorkspace w = {.decode=malloc(1<<20),.decode_size=1<<20,
                       .capture=malloc(4<<20),.capture_size=4<<20};
    CHECK(w.decode && w.capture && session);
    SnosPrepared out;
    SnosReport report;
    for (int i = 0; i < 2; ++i) {
        src.calls = 0;
        src.fault = 1;
        src.corrupt = i;
        CHECK(snos_index_open(e,&s,index.bytes,index.size,digest,read_at,&src,4,&r,&stats));
        CHECK(!r && src.calls == 1);
    }
    src.calls = src.fault = 0;
    CHECK(!snos_index_open(e,&s,index.bytes,index.size,digest,read_at,&src,4,&r,&stats));
    CHECK(r && stats.records == 2);
    /* No index lifetime requirement. Fail the first demanded row, then
     * corrupt a later one. Both failures must permit clean retry. */
    free(index.bytes);
    for (int i = 0; i < 2; ++i) {
        src.fault = src.calls + 1 + (size_t)i;
        src.corrupt = i;
        CHECK(snos_index_run(r,session,&s,&w,&out,&report,&stats));
        CHECK(!out.capture.transactions && !out.decoded.request.block);
    }
    src.fault = 0;
    CHECK(!snos_index_run(r,session,&s,&w,&out,&report,&stats));
    CHECK(out.capture.count == 4 && out.capture.nos == 98 && out.capture.nwrites == 26);
    CHECK(!out.decoded.request.read && !out.decoded.request.resolve && !out.decoded.request.context);
    size_t calls = src.calls;
    SnosInput wrong = s;
    wrong.old_root.limb[0] ^= 1;
    CHECK(snos_index_run(r,session,&wrong,&w,&out,&report,&stats));
    CHECK(!out.capture.transactions && calls == src.calls);
    wrong = s;
    wrong.height++;
    CHECK(snos_index_run(r,session,&wrong,&w,&out,&report,&stats));
    wrong = s;
    wrong.new_root.limb[0] ^= 1;
    CHECK(snos_index_run(r,session,&wrong,&w,&out,&report,&stats));
    CHECK(!out.capture.transactions && !stats.bytes && !stats.records);
    double start = ms();
    for (size_t i = 0; i < 10; ++i) {
        CHECK(!snos_index_run(r,session,&s,&w,&out,&report,&stats));
        CHECK(!stats.bytes && !stats.accounts && !stats.classes && calls == src.calls);
        CHECK(out.capture.count == 4 && out.capture.nos == 98 && out.capture.nwrites == 26);
    }
    printf("indexed_reexecutions=10 new_range_reads=0 mean_ms=%.3f\n",(ms()-start)/10);
    CHECK(!snos_index_stage(r,session,&s,&w,&report,&stats));
    check_pending(r,session,&s,&w);
    CHECK(calls == src.calls);
    /* The smaller projection has its own multiproof and different offsets.
     * Transfer exact class images only. No proof or storage may cross. */
    /* Same class hashes and compiled hashes with different row digests
     * (e.g. changed hint text) must never borrow an existing image. */
    Source altered = load(argv[2]);
    for (size_t i = 0; i < 75; ++i) {
        size_t at = INDEX_HEADER + ROW_BYTES + CLASS_ROW*i + 4;
        CHECK(at < altered.size);
        altered.bytes[at] ^= 1;
    }
    SnosIndex *miss;
    CHECK(snos_snapshot_sha(altered.bytes,altered.size,digest));
    CHECK(!snos_index_open(e,&s,altered.bytes,altered.size,digest,read_at,&src,4,&miss,NULL));
    free(altered.bytes);
    CHECK(!snos_index_share_classes(miss,r));
    CHECK(snos_index_stage(miss,session,&s,&w,&report,&stats) && !snos_index_pending(miss));
    snos_index_free(miss);
    Source packed = load(argv[5]);
    unsigned char directory[32];
    CHECK(strlen(argv[6]) == 64);
    for (size_t i = 0; i < 32; ++i) CHECK(sscanf(argv[6]+2*i,"%2hhx",directory+i) == 1);
    SnosBundle *b;
    double opened = ms();
    CHECK(!snos_bundle_open(e,&s,packed.size,directory,read_at,&packed,4,&b));
    SnosIndex *dst = snos_bundle_index(b);
    CHECK(packed.calls == 4 && snos_index_share_classes(dst,r) == 7);
    CHECK(!snos_index_share_classes(dst,r));
    double open_ms = ms()-opened;
    snos_index_free(r);
    start = ms();
    CHECK(!snos_index_stage(dst,session,&s,&w,&report,&stats));
    double elapsed = ms()-start;
    CHECK(!stats.classes && stats.accounts == 10 && stats.records == 10 && packed.calls == 14);
    check_pending(dst,session,&s,&w);
    CHECK(packed.calls == 14);
    printf("shared_classes=7 packed_reads=14 packed_bytes=%zu open_share_ms=%.3f stage_ms=%.3f\n",
           snos_bundle_bytes(b),open_ms,elapsed);
    snos_bundle_free(b);
    free(packed.bytes);
    bf_session_destroy(session);
    free(w.decode);
    free(w.capture);
    snos_input_close(&s);
    free(src.bytes);
    free(batch.bytes);
}

int main(int argc, char **argv) {
    CvmEngine *engine;
    CHECK((argc == 1 || argc == 7) && !cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine));
    malformed(engine);
    if (argc == 7) qualify(engine,argv);
    cvm_engine_destroy(engine);
    return 0;
}
