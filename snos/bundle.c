#define _POSIX_C_SOURCE 200809L
#include "bundle.h"
#include "snapshot_internal.h"
#include "publish_internal.h"
#include <errno.h>
#include <zstd.h>
#include <isa-l/igzip_lib.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#define BUNDLE_TAG "SNOSBND2"
#define LEGACY_TAG "SNOSBND1"
#define LIMIT (1UL << 30)

typedef struct {
    size_t source, packed;
    unsigned length, compressed;
    unsigned char digest[32];
} Entry;

struct SnosBundle {
    SnosReadAt read;
    void *ctx;
    SnosIndex *index;
    size_t bytes, count;
    int legacy;
    Entry entries[];
};

static size_t number(const unsigned char *p) {
    return (size_t)p[0]<<24 | (size_t)p[1]<<16 | (size_t)p[2]<<8 | p[3];
}

static size_t stride(size_t i, size_t classes) {
    if (!i || i == classes+1) return ROW_BYTES;
    return i <= classes ? CLASS_ROW : ACCOUNT_ROW;
}

static int write_all(int fd, const unsigned char *p, size_t n) {
    while (n) {
        ssize_t w = write(fd,p,n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return 0;
        p += w;
        n -= (size_t)w;
    }
    return 1;
}

/* Independent Zstandard frame per row. An equal stored length denotes
 * verbatim bytes. Never grow or split a record, even for small inputs. */
static int store(int fd, const unsigned char *bytes, size_t n,
                 unsigned char *index, size_t index_size, unsigned char digest[32]) {
    size_t classes = number(index+8), count = classes+number(index+12)+2;
    size_t total = index_size + ROW_BYTES*count;
    unsigned char *dir = malloc(total);
    ZSTD_CCtx *z = ZSTD_createCCtx();
    int ok = 0;
    if (!dir || !z || lseek(fd,(off_t)total,SEEK_SET) < 0) goto done;
    memcpy(dir,index,index_size);
    memcpy(dir,BUNDLE_TAG,8);
    const unsigned char *p = index+INDEX_HEADER;
    unsigned char *metadata = dir+index_size;
    for (size_t i = 0; i < count; ++i) {
        size_t len = number(p);
        if (len > n || !len || len > SNOS_INPUT_MAX+1) goto done;
        unsigned char *buf = malloc(len);
        if (!buf) goto done;
        size_t written = ZSTD_compressCCtx(z,buf,len,bytes,len,1);
        int compact = !ZSTD_isError(written) && written < len;
        const unsigned char *data = compact ? buf : bytes;
        size_t size = compact ? written : len;
        for (unsigned j = 0; j < 4; ++j) metadata[3-j] = (unsigned char)(size >> (8*j));
        int saved = snos_snapshot_sha(data,size,metadata+4) && write_all(fd,data,size);
        free(buf);
        if (!saved) goto done;
        p += stride(i,classes);
        metadata += ROW_BYTES;
        bytes += len;
        n -= len;
    }
    ok = !n && p == index+index_size && snos_snapshot_sha(dir,total,digest) &&
         !lseek(fd,0,SEEK_SET) && write_all(fd,dir,total) && !fsync(fd);
done:
    ZSTD_freeCCtx(z);
    free(dir);
    return ok;
}

const char *snos_bundle_save(const CvmEngine *engine, const SnosInput *input,
                             const void *archive, size_t bytes, const unsigned char archive_sha256[32],
                             size_t workers, const char *dest, unsigned char directory_sha256[32],
                             size_t *failed_line) {
    if (failed_line) *failed_line = 0;
    if (!dest || !*dest || strlen(dest) > 4096 || !directory_sha256)
        return "invalid bundle destination";
    struct stat st;
    if (!lstat(dest,&st) || errno != ENOENT) return "bundle destination must be new";
    size_t index_size;
    unsigned char *index, digest[32];
    const char *err = snos_index_build(engine,input,archive,bytes,archive_sha256,workers,
                                        &index,&index_size,failed_line);
    if (err) return err;
    char tmp[4128];
    snprintf(tmp,sizeof tmp,"%s.tmp.XXXXXX",dest);
    int fd = mkstemp(tmp);
    int ok = fd >= 0 && store(fd,archive,bytes,index,index_size,digest);
    free(index);
    if (fd < 0) return "cannot create bundle";
    if (close(fd) || !ok) { unlink(tmp); return "cannot store bundle"; }
    if (!snos_publish_synced(tmp,dest)) return "cannot publish or sync bundle";
    memcpy(directory_sha256,digest,32);
    return NULL;
}

SnosIndex *snos_bundle_index(SnosBundle *b) { return b ? b->index : NULL; }
size_t snos_bundle_bytes(const SnosBundle *b) { return b ? b->bytes : 0; }
void snos_bundle_free(SnosBundle *b) {
    if (!b) return;
    snos_index_free(b->index);
    free(b);
}

/* Validate the exact compressed record before inflation. The index
 * reader checks the expanded length, SHA-256, framing and proof. */
static int unpack(void *ctx, size_t offset, unsigned char *dst, size_t n) {
    SnosBundle *b = ctx;
    size_t lo = 0, hi = b->count;
    while (lo < hi) {
        size_t m = lo+(hi-lo)/2;
        if (b->entries[m].source < offset) lo = m+1;
        else hi = m;
    }
    if (lo == b->count) return 0;
    Entry *e = b->entries+lo;
    if (e->source != offset || e->length != n) return 0;
    unsigned char digest[32];
    size_t size = e->compressed;
    unsigned char *buf = size == n ? dst : malloc(size);
    int ok = 0;
    if (!buf || b->read(b->ctx,e->packed,buf,size) != 1) goto done;
    b->bytes += size;
    if (!snos_snapshot_sha(buf,size,digest) || memcmp(digest,e->digest,32)) goto done;
    if (buf == dst) return 1;
    if (!b->legacy) {
        /* Require exactly one sized frame, with no suffix or dictionary.
         * One-shot decoding uses the caller's bounded output as history. */
        ok = ZSTD_getFrameContentSize(buf,size) == n &&
             ZSTD_findFrameCompressedSize(buf,size) == size &&
             !ZSTD_getDictID_fromFrame(buf,size) &&
             ZSTD_decompress(dst,n,buf,size) == n;
        goto done;
    }
    struct inflate_state *z = malloc(sizeof *z);
    if (!z) goto done;
    isal_inflate_init(z);
    z->next_in = buf;
    z->avail_in = e->compressed;
    z->next_out = dst;
    z->avail_out = e->length;
    ok = isal_inflate_stateless(z) == ISAL_DECOMP_OK && !z->avail_in &&
         !z->avail_out && z->total_out == n && z->block_state == ISAL_BLOCK_FINISH;
    free(z);
done:
    if (buf != dst) free(buf);
    return ok;
}

const char *snos_bundle_open(const CvmEngine *engine, const SnosInput *input,
                             size_t size, const unsigned char directory_sha256[32],
                             SnosReadAt read, void *ctx, size_t workers, SnosBundle **out) {
    if (out) *out = NULL;
    unsigned char head[16], hash[32];
    if (!engine || !input || !out || !directory_sha256 || !read || !workers ||
        workers > BF_MAX_WORKERS || size < INDEX_HEADER || size > LIMIT+(8UL<<20) ||
        read(ctx,0,head,sizeof head) != 1 ||
        (memcmp(head,BUNDLE_TAG,8) && memcmp(head,LEGACY_TAG,8)))
        return "invalid bundle";
    size_t classes = number(head+8), accounts = number(head+12);
    if (!classes || classes > SNOS_MAX_KEYS || !accounts || accounts > 65536)
        return "invalid bundle counts";
    size_t count = classes+accounts+2, index_size = snos_index_size(classes,accounts);
    size_t total = index_size+count*ROW_BYTES;
    if (size <= total) return "truncated bundle";
    unsigned char *dir = malloc(total);
    if (!dir) return "bundle directory allocation failed";
    memcpy(dir,head,sizeof head);
    const char *err = "bundle directory digest mismatch";
    SnosBundle *b = NULL;
    if (read(ctx,sizeof head,dir+sizeof head,total-sizeof head) != 1 ||
        !snos_snapshot_sha(dir,total,hash) || memcmp(directory_sha256,hash,32)) goto done;
    err = "bundle directory allocation failed";
    b = calloc(1,sizeof *b+count*sizeof *b->entries);
    if (!b) goto done;
    b->legacy = !memcmp(head,LEGACY_TAG,8);
    b->ctx = ctx;
    b->read = read;
    b->count = count;
    b->bytes = total;
    size_t source = 0, packed = total;
    const unsigned char *p = dir+INDEX_HEADER, *meta = dir+index_size;
    err = "inconsistent bundle directory";
    for (size_t i = 0; i < count; ++i) {
        size_t raw = number(p), len = number(meta);
        if (raw < 2 || raw > SNOS_INPUT_MAX+1 || raw > LIMIT-source ||
            !len || len > raw || len > size-packed) goto done;
        Entry *e = b->entries+i;
        e->source = source;
        e->packed = packed;
        e->length = (unsigned)raw;
        e->compressed = (unsigned)len;
        memcpy(e->digest,meta+4,32);
        source += raw;
        packed += len;
        p += stride(i,classes);
        meta += ROW_BYTES;
    }
    if (packed != size) goto done;
    memcpy(dir,INDEX_TAG,8);
    if (!snos_snapshot_sha(dir,index_size,hash)) goto done;
    err = snos_index_open(engine,input,dir,index_size,hash,unpack,b,workers,&b->index,NULL);
    if (!err) { *out = b; b = NULL; }
done:
    snos_bundle_free(b);
    free(dir);
    return err;
}
