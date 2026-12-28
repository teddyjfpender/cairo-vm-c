/* Fixed-schema Cairo PIE transport. No paths from a caller enter the ZIP.
 * The producer owns framing, CRCs and publication. The workers own one
 * bounded input/output pair each and never access the VM or descriptor. */
#define _GNU_SOURCE
#include "pack.h"
#include <errno.h>
#include <fcntl.h>
#include <isa-l/crc.h>
#include <isa-l/igzip_lib.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef unsigned char Byte;
enum { NFILES = 5, MAX_WORKERS = 6, CHUNK = SNOS_PACK_CHUNK, LIMIT = 256*1024*1024 };
static const char *const names[NFILES] = {
    "version.json","metadata.json","additional_data.json",
    "execution_resources.json","memory.bin"
};
typedef struct {
    uint32_t at, crc, raw, packed;
    unsigned method;
} Entry;

typedef struct {
    pthread_t thread;
    pthread_cond_t event;
    pthread_mutex_t lock;
    int pending, stop, last;
    size_t in, out;
    struct isal_zstream stream;
    _Alignas(64) Byte scratch[ISAL_DEF_LVL1_MEDIUM];
    _Alignas(64) Byte input[CHUNK], output[CHUNK+4096];
} Worker;

struct SnosPack {
    int fd, opened, failed, store;
    size_t offset, sent, drained, used;
    unsigned index, count;
    Entry entries[NFILES];
    Worker *workers;
    Byte *borrowed;
};

static void put16(Byte *p, unsigned x) { p[0] = x; p[1] = x>>8; }
static void put32(Byte *p, uint32_t x) { put16(p,x); put16(p+2,x>>16); }

static int write_at(int fd, size_t pos, const Byte *bytes, size_t n) {
    while (n) {
        ssize_t r = pwrite(fd,bytes,n,(off_t)pos);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return 0;
        bytes += r;
        pos += r;
        n -= r;
    }
    return 1;
}

static int append(SnosPack *p, const Byte *bytes, size_t n) {
    if (n > LIMIT-p->offset || !write_at(p->fd,p->offset,bytes,n)) return 0;
    p->offset += n;
    return 1;
}

static void sizes(Byte *dst, const Entry *e) {
    put32(dst,e->crc);
    put32(dst+4,e->packed);
    put32(dst+8,e->raw);
}

static int begin(SnosPack *p) {
    Byte h[64] = {0};
    const char *name = names[p->index];
    size_t n = strlen(name);
    Entry *e = &p->entries[p->index];
    e->at = p->offset;
    e->method = p->index == NFILES-1 && !p->store ? 8 : 0;
    put32(h,0x04034b50);
    put16(h+4,20);
    put16(h+8,e->method);
    put16(h+12,33); /* January 1, 1980 */
    put16(h+26,n);
    memcpy(h+30,name,n);
    p->opened = 1;
    return append(p,h,30+n);
}

static int directory(SnosPack *p) {
    size_t start = p->offset;
    for (unsigned i = 0; i < NFILES; ++i) {
        Entry *e = p->entries+i;
        size_t n = strlen(names[i]);
        Byte h[80] = {0};
        put32(h,0x02014b50);
        put16(h+4,20);
        put16(h+6,20);
        put16(h+10,e->method);
        put16(h+14,33);
        sizes(h+16,e);
        put16(h+28,n);
        put32(h+42,e->at);
        memcpy(h+46,names[i],n);
        if (!append(p,h,46+n)) return 0;
    }
    Byte end[22] = {0};
    put32(end,0x06054b50);
    put16(end+8,NFILES);
    put16(end+10,NFILES);
    put32(end+12,p->offset-start);
    put32(end+16,start);
    return append(p,end,sizeof end);
}

/* FULL_FLUSH terminates a nonfinal raw block on a byte boundary. Every
 * subsequent block has empty history. Exactly one block sets BFINAL. */
static void *compress_one(void *ctx) {
    Worker *w = ctx;
    pthread_mutex_lock(&w->lock);
    for (;;) {
        while (!w->pending && !w->stop) pthread_cond_wait(&w->event,&w->lock);
        if (w->stop) break;
        pthread_mutex_unlock(&w->lock);
        struct isal_zstream *z = &w->stream;
        isal_deflate_stateless_init(z);
        z->level = 1;
        z->level_buf = w->scratch;
        z->level_buf_size = sizeof w->scratch;
        z->next_in = w->input;
        z->avail_in = w->in;
        z->next_out = w->output;
        z->avail_out = sizeof w->output;
        z->flush = w->last ? NO_FLUSH : FULL_FLUSH;
        z->end_of_stream = w->last;
        w->out = isal_deflate_stateless(z) == COMP_OK && !z->avail_in &&
                 z->total_in == w->in ? z->total_out : 0;
        pthread_mutex_lock(&w->lock);
        w->pending = 0;
        pthread_cond_signal(&w->event);
    }
    pthread_mutex_unlock(&w->lock);
    return NULL;
}

static int drain(SnosPack *p) {
    Worker *w = &p->workers[p->drained % p->count];
    pthread_mutex_lock(&w->lock);
    while (w->pending) pthread_cond_wait(&w->event,&w->lock);
    pthread_mutex_unlock(&w->lock);
    ++p->drained;
    return w->out && w->out <= sizeof w->output && append(p,w->output,w->out);
}

static void submit(SnosPack *p, int last) {
    Worker *w = &p->workers[p->sent % p->count];
    pthread_mutex_lock(&w->lock);
    w->in = p->used;
    w->last = last;
    w->pending = 1;
    pthread_cond_signal(&w->event);
    pthread_mutex_unlock(&w->lock);
    ++p->sent;
    p->used = 0;
}

/* Keep one full slab until more data arrives so an exact multiple of
 * CHUNK still terminates with BFINAL. Never reuse a worker until drained. */
static Byte *window(SnosPack *p) {
    if (p->used == CHUNK) submit(p,0);
    if (p->sent-p->drained == p->count && !drain(p)) return NULL;
    return p->workers[p->sent % p->count].input+p->used;
}

CvmError snos_pack_window(SnosPack *p, Byte **out, size_t *capacity) {
    if (!p || p->failed) return CVM_OPERAND;
    p->failed = 1;
    if (p->index != NFILES-1 || !out || !capacity || p->borrowed ||
        (p->used && p->used != CHUNK)) return CVM_OPERAND;
    if (!p->store) {
        p->borrowed = window(p);
        if (!p->borrowed) return CVM_LIMIT;
        *out = p->borrowed;
        *capacity = CHUNK;
    }
    p->failed = 0;
    return CVM_OK;
}

static int feed(SnosPack *p, const Byte *data, size_t n) {
    while (n) {
        Byte *dst = window(p);
        if (!dst) return 0;
        size_t take = n < CHUNK-p->used ? n : CHUNK-p->used;
        if (dst != data) memcpy(dst,data,take);
        data += take;
        p->used += take;
        n -= take;
    }
    return 1;
}

SnosPack *snos_pack_start(int fd, int store, unsigned workers) {
    struct stat st;
    /* Linux pwrite on an append descriptor ignores the requested offset.
     * Header backpatches must not turn into additional payload bytes. */
    int flags = fcntl(fd,F_GETFL);
    if (flags < 0 || (flags & O_APPEND) || (flags & O_ACCMODE) == O_RDONLY ||
        fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size ||
        workers > MAX_WORKERS) return NULL;
    SnosPack *p = calloc(1,sizeof *p);
    if (!p) return NULL;
    p->fd = fd;
    p->store = store;
    if (store) return p;
    if (!workers) {
        long cpus = sysconf(_SC_NPROCESSORS_ONLN);
        workers = cpus < 3 ? 1 : cpus <= 5 ? (unsigned)cpus-1 : 4;
    }
    p->workers = aligned_alloc(_Alignof(Worker),workers*sizeof(Worker));
    if (!p->workers) { free(p); return NULL; }
    for (; p->count < workers; ++p->count) {
        Worker *w = p->workers+p->count;
        /* ISA-L initializes its own state. Leave unused output pages cold. */
        w->pending = w->stop = 0;
        if (pthread_mutex_init(&w->lock,NULL)) break;
        if (pthread_cond_init(&w->event,NULL)) {
            pthread_mutex_destroy(&w->lock);
            break;
        }
        if (pthread_create(&w->thread,NULL,compress_one,w)) {
            pthread_cond_destroy(&w->event);
            pthread_mutex_destroy(&w->lock);
            break;
        }
    }
    if (!p->count) { free(p->workers); free(p); return NULL; }
    return p;
}

CvmError snos_pack_bytes(void *ctx, const char *name, const Byte *data, size_t n) {
    SnosPack *p = ctx;
    if (!p || p->failed) return CVM_OPERAND;
    p->failed = 1;
    if (p->index >= NFILES || !name || strcmp(name,names[p->index]) || (!data && n))
        return CVM_OPERAND;
    if (p->borrowed) {
        if (!n || data != p->borrowed) return CVM_OPERAND;
        if (n > CHUNK) return CVM_LIMIT;
        p->borrowed = NULL;
    }
    if (!p->opened && !begin(p)) return CVM_LIMIT;
    Entry *e = p->entries+p->index;
    size_t limit = p->index == NFILES-1 ? 1UL<<30 : 32UL<<20;
    if (n > limit-e->raw) return CVM_LIMIT;
    if (n) {
        e->crc = crc32_gzip_refl(e->crc,data,n);
        e->raw += n;
        if (!(e->method ? feed(p,data,n) : append(p,data,n))) return CVM_LIMIT;
    } else {
        if (!e->raw) return CVM_MISSING;
        if (e->method) {
            submit(p,1);
            while (p->drained < p->sent) if (!drain(p)) return CVM_LIMIT;
        }
        e->packed = p->offset-e->at-30-strlen(name);
        Byte record[12];
        sizes(record,e);
        if (!write_at(p->fd,e->at+14,record,sizeof record)) return CVM_LIMIT;
        p->opened = 0;
        ++p->index;
    }
    p->failed = 0;
    return CVM_OK;
}

CvmError snos_pack_end(SnosPack *p) {
    if (!p) return CVM_OPERAND;
    for (unsigned i = 0; i < p->count; ++i) {
        Worker *w = p->workers+i;
        pthread_mutex_lock(&w->lock);
        w->stop = 1;
        pthread_cond_signal(&w->event);
        pthread_mutex_unlock(&w->lock);
        pthread_join(w->thread,NULL);
        pthread_cond_destroy(&w->event);
        pthread_mutex_destroy(&w->lock);
    }
    int ok = !p->failed && p->index == NFILES && !p->opened && directory(p);
    free(p->workers);
    free(p);
    return ok ? CVM_OK : CVM_LIMIT;
}

int snos_pack_fd(void) {
    int fd = memfd_create("snos.pie",MFD_CLOEXEC|MFD_ALLOW_SEALING);
    if (fd >= 0 && fchmod(fd,0600)) { close(fd); return -1; }
    return fd;
}
int snos_pack_seal(int fd) {
    int flags = F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL;
    return !fcntl(fd,F_ADD_SEALS,flags) && fcntl(fd,F_GET_SEALS) == flags &&
           lseek(fd,0,SEEK_SET) == 0;
}
