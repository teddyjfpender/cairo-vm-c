/* Trusted local Starknet OS jobs, Cairo PIE 1.1 on LP64.
 * The capture pass discards cells implied by their first instruction.
 * The build pass knows no trace, complete stack, or OS output cells. */
#if defined(__linux__) && !defined(CVM_NO_MMAP) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#define _POSIX_C_SOURCE 200809L
#if defined(__linux__) && !defined(CVM_NO_MMAP)
#include <sys/mman.h>
#endif
#include <minizip/unzip.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <json-c/json.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <isa-l/igzip_lib.h>
#include <isa-l/crc.h>
#include <minizip/zip.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "encode.h"
#include "cell.h"
#include "pack.h"
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;

/* Only the private, single-use job uses the destructive decoder. */
#include "../src/internal.h"
#include "verify.h"
_Static_assert(sizeof(unsigned long) == 8 && sizeof(Felt) == 32, "LP64");

enum { WIDTH = 40, CHUNK = 4096, FRAME = 13, MAX_SEG = 65536, MAX_META = 32 << 20 };
typedef unsigned char Byte;
static const char *members[] = {"version.json", "metadata.json", "additional_data.json",
                                "execution_resources.json", "memory.bin"};
static const char *names[] = {"output", "pedersen", "range_check", "ecdsa", "bitwise",
                              "ec_op", "keccak", "poseidon", "range_check96", "add_mod", "mul_mod"};
static const CvmBuiltin kinds[] = {CVM_OUTPUT, CVM_PEDERSEN, CVM_RANGE128, CVM_ECDSA,
    CVM_BITWISE, CVM_EC_OP, CVM_KECCAK, CVM_POSEIDON, CVM_RANGE96, CVM_ADD_MOD, CVM_MUL_MOD};
extern int snos_headers(const Cvm *, const char *);
static const char *stage;
static char *temporary;

static void cleanup(void) {
    if (temporary) unlink(temporary);
}
static void fail(const char *what) {
    /* A malformed stream can fail in both threads. Only one runs atexit. */
    static pthread_mutex_t stopping = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&stopping);
    fprintf(stderr, "snos-c: %s: %s\n", stage, what);
    exit(EXIT_FAILURE);
}
#define CHECK(c, what) do { if (!(c)) fail(what); } while (0)
static void ok(CvmError e) {
    if (e) fail(cvm_error(e));
}
static double now(void) {
    struct timespec t;
    CHECK(!clock_gettime(CLOCK_MONOTONIC, &t), "clock");
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static unsigned long word(const Byte *p) {
    unsigned long v;
    memcpy(&v, p, 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    v = __builtin_bswap64(v);
#endif
    return v;
}
static void hash(const void *data, size_t n, Byte out[32]) {
    CHECK(EVP_Digest(data, n, out, NULL, EVP_sha256(), NULL) == 1, "sha256");
}
static void hex(const Byte *data, char out[65]) {
    for (unsigned i = 0; i < 32; ++i) sprintf(out + 2*i, "%02x", data[i]);
}

/* MiniZip owns the ZIP framing. ISA-L produces one raw DEFLATE stream
 * per member. Both uncompressed size and CRC are over the exact input.
 * A full staging buffer is held until we know if another byte follows. */
enum { SLOTS = 3, BATCH = 256 << 10 };
typedef struct {
    Byte data[BATCH];
    size_t n;
    int last;
} Slot;
typedef struct {
    Slot slots[SLOTS];
    size_t used, slot;
    EVP_MD_CTX *hash;
    sem_t hash_ready, hash_free;
    pthread_t hasher;
    sem_t available, ready;
    pthread_t worker;
    void (*consume)(void *, Slot *);
    void *context;
} Pipe;

typedef struct {
    zipFile file;
    struct isal_zstream stream;
    unsigned crc, count;
    Byte output[BATCH];
    Byte *level_buf;
    Pipe pipe;
} Writer;

static void begin(Writer *w, const char *name) {
    CHECK(zipOpenNewFileInZip2(w->file, name, NULL, NULL, 0, NULL, 0,
                               NULL, Z_DEFLATED, 1, 1) == ZIP_OK, "ZIP member");
    isal_deflate_init(&w->stream);
    if (w->level_buf) {
        w->stream.level = 1;
        w->stream.level_buf = w->level_buf;
        w->stream.level_buf_size = ISAL_DEF_LVL1_DEFAULT;
    } else w->stream.level = ISAL_DEF_MIN_LEVEL;
    w->crc = w->count = 0;
    w->pipe.used = 0;
}

static void compress_slot(void *ctx, Slot *slot) {
    Writer *w = ctx;
    int last = slot->last;
    struct isal_zstream *s = &w->stream;
    CHECK(slot->n && slot->n <= (1UL << 30)-w->count, "member bound");
    w->crc = crc32_gzip_refl(w->crc, slot->data, slot->n);
    w->count += (unsigned)slot->n;
    s->next_in = slot->data;
    s->avail_in = (unsigned)slot->n;
    s->end_of_stream = last;
    do {
        unsigned before = s->avail_in;
        s->next_out = w->output;
        s->avail_out = sizeof w->output;
        CHECK(isal_deflate(s) == COMP_OK, "deflate");
        unsigned n = sizeof w->output - s->avail_out;
        CHECK(n || s->avail_in < before || (last && s->internal_state.state == ZSTATE_END),
              "deflate progress");
        if (n) CHECK(zipWriteInFileInZip(w->file, w->output, n) == ZIP_OK, "ZIP data");
    } while (s->avail_in || (last && s->internal_state.state != ZSTATE_END));
    if (last) CHECK(s->total_in == w->count &&
                    zipCloseFileInZipRaw(w->file, w->count, w->crc) == ZIP_OK, "ZIP finish");
}

/* One FIFO shared across disjoint load and publish phases. The producer
 * owns one slot even before its first submission. A consumer releases it
 * only after use. Join before touching the consumer's VM or ZIP handle. */
static void acquire(sem_t *sem) {
    while (sem_wait(sem)) CHECK(errno == EINTR, "queue wait");
}

/* A digest reader and the cell loader may borrow a slot concurrently.
 * The producer takes a credit from BOTH before writing another slot. */
static void *hash_slots(void *ctx) {
    Pipe *p = ctx;
    for (size_t i = 0;; i = (i+1)%SLOTS) {
        acquire(&p->hash_ready);
        Slot *s = p->slots+i;
        int last = s->last;
        CHECK(EVP_DigestUpdate(p->hash,s->data,s->n), "hash memory");
        CHECK(!sem_post(&p->hash_free), "release hash slot");
        if (last) return NULL;
    }
}

static void start_hash(Pipe *p, EVP_MD_CTX *hash) {
    p->hash = hash;
    CHECK(!sem_init(&p->hash_ready,0,0) && !sem_init(&p->hash_free,0,SLOTS-1), "hash queue");
    CHECK(!pthread_create(&p->hasher,NULL,hash_slots,p), "hash worker");
}

static void *consume_slots(void *ctx) {
    Pipe *p = ctx;
    for (size_t i = 0;; i = (i+1)%SLOTS) {
        acquire(&p->ready);
        int last = p->slots[i].last;
        p->consume(p->context, &p->slots[i]);
        CHECK(!sem_post(&p->available), "release slot");
        if (last) return NULL;
    }
}

static void start_pipe(Pipe *p, void (*consume)(void *, Slot *), void *ctx) {
    CHECK(!sem_init(&p->ready, 0, 0) && !sem_init(&p->available, 0, SLOTS-1), "queue");
    p->consume = consume;
    p->context = ctx;
    CHECK(!pthread_create(&p->worker, NULL, consume_slots, p), "worker creation");
}

static void submit(Pipe *p, int last) {
    Slot *slot = &p->slots[p->slot];
    slot->last = last;
    slot->n = p->used;
    p->used = 0;
    if (!p->consume) {
        compress_slot(p->context, slot);
        return;
    }
    if (p->hash) CHECK(!sem_post(&p->hash_ready),"submit hash");
    CHECK(!sem_post(&p->ready), "submit slot");
    if (last) {
        CHECK(!pthread_join(p->worker, NULL), "worker join");
        CHECK(!sem_destroy(&p->ready) && !sem_destroy(&p->available), "queue cleanup");
        if (p->hash) {
            CHECK(!pthread_join(p->hasher,NULL) && !sem_destroy(&p->hash_free) &&
                  !sem_destroy(&p->hash_ready),"join hasher");
            p->hash = NULL;
        }
        p->slot = 0;
    } else {
        if (p->hash) acquire(&p->hash_free);
        acquire(&p->available);
        p->slot = (p->slot+1)%SLOTS;
    }
}

static void append(Pipe *p, const Byte *data, size_t n) {
    while (n) {
        if (p->used == BATCH) submit(p, 0);
        size_t room = BATCH - p->used;
        size_t take = n < room ? n : room;
        memcpy(p->slots[p->slot].data+p->used, data, take);
        p->used += take;
        data += take;
        n -= take;
    }
}

typedef struct {
    size_t count, entry, steps, sizes[MAX_SEG];
    CvmProgram *program;
    CvmPedersenTable *table;
    Cvm *vm;
    Byte *marks[3];
    size_t derived[3];
    Byte *json[4], digests[5][32];
    size_t lengths[4], records, emitted;
    Writer writer;
    Pipe *incoming;
    size_t next_seg, next_offset;
    SnosPack *pack_state;
    SnosChecks checks;
    int fd;
    EVP_MD_CTX *digest;
    int capture, sparse, check_chain, wide, pack, inspect, hugepages;
    size_t reserved, check_workers;
    const char *recording, *invalid;
    double header_ms, cpu_ms, validate_ms;
} Job;

static json_object *field(json_object *o, const char *key) {
    json_object *v = NULL;
    CHECK(json_object_object_get_ex(o, key, &v) && v, key);
    return v;
}
static size_t number(json_object *o, const char *key) {
    json_object *v = field(o, key);
    CHECK(json_object_is_type(v, json_type_int) && json_object_get_int64(v) >= 0 &&
          json_object_get_uint64(v) <= 100000000, key);
    return (size_t)json_object_get_uint64(v);
}
static void segment(Job *j, json_object *o, size_t index) {
    CHECK(number(o, "index") == index, "segment order");
    j->sizes[index] = number(o, "size");
}

/* json-c's integer representation is too narrow for Cairo program words.
 * Read the canonical decimal array directly and mask it only while parsing
 * the small metadata fields. The original bytes go back into the PIE. */
static Felt decimal(char **cursor) {
    Felt x = {{0}};
    char *s = *cursor;
    while (**cursor >= '0' && **cursor <= '9') {
        unsigned long carry = (unsigned long)(*(*cursor)++ - '0');
        for (int k = 0; k < 4; ++k) {
            __uint128_t n = (__uint128_t)x.limb[k] * 10 + carry;
            x.limb[k] = (unsigned long)n;
            carry = (unsigned long)(n >> 64);
        }
        CHECK(!carry && *cursor - s <= 76, "oversized word");
    }
    CHECK(*cursor > s && (*cursor == s+1 || *s != '0') && felt_valid(&x), "program word");
    return x;
}

/* Linux transparent huge pages are a best-effort hint. Restrict them
 * to recorded jobs declaring at least one input row per three mutable
 * cells, before CPU reconstruction. This density check is a heuristic,
 * not a memory budget. Plan for the full reservation even on sparse jobs.
 * Never advise the program image, padding, or adjacent allocations. */
static void advise_dense_segments(Job *j, size_t rows) {
#ifdef MADV_HUGEPAGE
    const uintptr_t align = 2UL << 20;
    if (3*rows < j->reserved - j->sizes[0]) return;
    for (size_t i = 1; i < j->count; ++i) {
        const Segment *s = j->vm->segments+i;
        if (!s->data || s->cap < align/sizeof *s->data) continue;
        uintptr_t start = ((uintptr_t)s->data + align-1) & ~(align-1);
        uintptr_t end = (uintptr_t)(s->data + s->cap) & ~(align-1);
        if (end > start) (void)madvise((void *)start, end-start, MADV_HUGEPAGE);
    }
#else
    (void)j;
    (void)rows;
#endif
}

static void prepare(Job *j, size_t bytes) {
    static const char prefix[] = "{\"program\":{\"data\":[";
    static const char prime[] = "\"prime\":3618502788666131213697322783095070105623107215331596699973092056135872020481}";
    char *meta = (char *)j->json[1];
    CHECK(!strcmp((char *)j->json[0], "{\"cairo_pie\":\"1.1\"}"), "version");
    CHECK(!strncmp(meta, prefix, sizeof prefix-1) && strstr(meta, prime), "program profile");
    char *start = meta + sizeof prefix-1, *end = strchr(start, ']');
    CHECK(end && end > start, "program words");
    size_t n = 1;
    for (char *p = start; p < end; ++p) n += *p == ',';
    CHECK(n <= 1048576, "program length");
    Felt *code = calloc(n, sizeof *code);
    CHECK(code, "word allocation");
    char *cursor = start;
    for (size_t i = 0; i < n; ++i) {
        code[i] = decimal(&cursor);
        CHECK(*cursor == (i+1 == n ? ']' : ','), "program syntax");
        ++cursor;
    }
    size_t tail = strlen(end);
    char *small = malloc(sizeof prefix + tail);
    CHECK(small, "metadata allocation");
    memcpy(small, prefix, sizeof prefix-1);
    memcpy(small + sizeof prefix-1, end, tail+1);
    char *prime_field = strstr(small, prime);
    CHECK(prime_field, "prime");
    memset(prime_field+8, ' ', sizeof prime-10);
    prime_field[8] = '0';
    json_object *m = json_tokener_parse(small);
    free(small);
    json_object *resources = json_tokener_parse((char *)j->json[3]);
    CHECK(m && resources, "metadata JSON");
    json_object *p = field(m, "program"), *declared = field(p, "builtins");
    json_object *builtins = field(m, "builtin_segments"), *extra = field(m, "extra_segments");
    CHECK(json_object_is_type(declared, json_type_array) && json_object_array_length(declared) == 11 &&
          json_object_is_type(extra, json_type_array) && json_object_array_length(extra) <= MAX_SEG-15,
          "layout");
    j->count = 15 + json_object_array_length(extra);
    j->entry = number(p, "main");
    j->steps = number(resources, "n_steps");
    segment(j, field(m,"program_segment"), 0);
    segment(j, field(m,"execution_segment"), 1);
    segment(j, field(m,"ret_fp_segment"), 13);
    segment(j, field(m,"ret_pc_segment"), 14);
    for (int i = 0; i < 11; ++i) {
        json_object *name = json_object_array_get_idx(declared, i);
        CHECK(json_object_is_type(name, json_type_string) &&
              !strcmp(json_object_get_string(name), names[i]), "builtin order");
        segment(j, field(builtins, names[i]), i+2);
    }
    for (size_t i = 15; i < j->count; ++i)
        segment(j, json_object_array_get_idx(extra, i-15), i);
    json_object_put(resources);
    json_object_put(m);
    size_t total = 0, ceiling = 32000000;
    const char *limit = getenv("SNOS_MAX_CELLS");
    if (limit) {
        CHECK(*limit && strspn(limit, "0123456789") == strlen(limit), "invalid SNOS_MAX_CELLS");
        ceiling = strtoul(limit, NULL, 10);
        CHECK(ceiling && ceiling <= 32000000, "invalid SNOS_MAX_CELLS");
    }
    for (size_t i = 0; i < j->count; ++i) {
        total += j->sizes[i];
        CHECK(total <= ceiling, "cell limit");
    }
    fprintf(stderr, "reserved_cells=%zu cell_bytes=%zu\n", total, total*sizeof(CvmValue));
    CHECK(j->sizes[0] == n && j->entry < n && j->steps && j->sizes[1] >= FRAME+11 &&
          j->sizes[2] >= 10 && !j->sizes[5] && !j->sizes[13] && !j->sizes[14], "profile");
    /* Strict address order allows at most one record per reserved cell.
     * Sparse jobs additionally exclude the program and output segments.
     * Check both limits before allocating the VM or opening any output. */
    CHECK(bytes && bytes % WIDTH == 0, "cell length");
    size_t omitted = j->sparse ? j->sizes[0] + j->sizes[2] : 0;
    CHECK(bytes/WIDTH <= total - omitted, "invalid record count");
    j->reserved = total;
    if (j->inspect) {
        free(code);
        return;
    }
    j->program = cvm_program(code, n);
    free(code);
    CHECK(j->program, "program");
    j->vm = cvm_new(j->program, j->sizes, j->count, CVM_BLAKE | CVM_BLAKE_FINAL | CVM_QM31);
    CHECK(j->vm, "VM allocation");
    if (j->hugepages) {
        size_t rows = bytes/WIDTH;
        if (!j->sparse) rows = rows > n ? rows-n : 0;
        advise_dense_segments(j, rows);
    }
    for (int i = 0; i < 11; ++i) ok(cvm_bind(j->vm, i+2, kinds[i]));
    /* One immutable window table per dense job, no witness cache. */
    if (j->sizes[3] >= 3*1024) {
        j->table = cvm_pedersen_table_new();
        if (j->table) cvm_use_table(j->vm, j->table);
    }
    if (j->capture) {
        for (int i = 1; i <= 2; ++i) {
            j->marks[i] = calloc((j->sizes[i]+3)/4, 1);
            CHECK(j->marks[i], "first access bitmap");
        }
        for (size_t i = 0; i < FRAME; ++i) j->marks[1][i/4] |= (Byte)(1u << (2*(i%4)));
    }
}

/* Fixed upper bounds on the expanded members. Only memory.bin uses raw
 * decompression. MiniZip handles ZIP64, offsets and the small JSON files. */
typedef struct {
    unzFile file;
    unz64_file_pos position;
    unz_file_info64 memory;
    struct inflate_state state;
    Byte input[256 << 10];
    size_t remaining;
    unsigned crc;
} Reader;

static void read_job(Job *j, Reader *r, const char *path) {
    r->file = unzOpen64(path);
    unz_global_info64 info;
    CHECK(r->file && unzGetGlobalInfo64(r->file, &info) == UNZ_OK &&
          info.number_entry == 5 && unzGoToFirstFile(r->file) == UNZ_OK, "open ZIP");
    unsigned mask = 0;
    for (int k = 0; k < 5; ++k) {
        char name[64] = {0};
        unz_file_info64 m;
        CHECK(unzGetCurrentFileInfo64(r->file, &m, name, sizeof name, NULL, 0, NULL, 0) == UNZ_OK
              && m.size_filename < sizeof name && strlen(name) == m.size_filename &&
              !(m.flag & 1) && (!m.compression_method || m.compression_method == Z_DEFLATED),
              "unsupported ZIP entry");
        if (j->inspect && !strcmp(name,"snos.cells")) j->sparse = 1;
        int i = 0;
        while (i < 5 && strcmp(name, i == 4 && j->sparse ? "snos.cells" : members[i])) ++i;
        CHECK(i < 5 && !(mask & (1u<<i)), "unknown or duplicate member");
        mask |= 1u<<i;
        CHECK(m.uncompressed_size && m.uncompressed_size <= (i == 4 ? 1UL<<30 : MAX_META)
              && m.compressed_size && m.compressed_size <= (1UL<<31), "member size");
        if (i == 4) {
            CHECK(unzGetFilePos64(r->file, &r->position) == UNZ_OK, "memory offset");
            r->memory = m;
        } else {
            size_t size = m.uncompressed_size;
            j->lengths[i] = size;
            j->json[i] = calloc(size+1, 1);
            CHECK(j->json[i] && unzOpenCurrentFile(r->file) == UNZ_OK, "JSON member");
            CHECK(unzReadCurrentFile(r->file, j->json[i], size) == (int)size &&
                  unzCloseCurrentFile(r->file) == UNZ_OK && !memchr(j->json[i], 0, size),
                  "JSON length or CRC");
            hash(j->json[i], size, j->digests[i]);
        }
        if (k < 4) CHECK(unzGoToNextFile(r->file) == UNZ_OK, "next member");
    }
    CHECK(mask == 31, "archive structure");
}

static void read_exact(Reader *r, Byte *buf, size_t n, int last) {
    if (!r->memory.compression_method) {
        CHECK(unzReadCurrentFile(r->file, buf, n) == (int)n, "stored memory length");
        r->remaining -= n;
    } else {
        struct inflate_state *s = &r->state;
        Byte excess;
        s->next_out = buf;
        s->avail_out = n;
        while (s->block_state != ISAL_BLOCK_FINISH && (s->avail_out || last)) {
            if (!s->avail_in && r->remaining) {
                size_t take = r->remaining < sizeof r->input ? r->remaining : sizeof r->input;
                CHECK(unzReadCurrentFile(r->file, r->input, take) == (int)take, "memory read");
                s->next_in = r->input;
                s->avail_in = take;
                r->remaining -= take;
            }
            /* Permit the end marker after the declared last byte but no data. */
            int full = !s->avail_out;
            if (full) { s->next_out = &excess; s->avail_out = 1; }
            unsigned in = s->avail_in, out = s->avail_out;
            CHECK(isal_inflate(s) == ISAL_DECOMP_OK && (!full || s->avail_out == 1),
                  "invalid DEFLATE or oversized memory");
            CHECK(s->block_state == ISAL_BLOCK_FINISH || s->avail_in < in || s->avail_out < out,
                  "truncated DEFLATE");
            if (full) s->avail_out = 0;
        }
        CHECK(!s->avail_out && (!last || (!s->avail_in && s->block_state == ISAL_BLOCK_FINISH)),
              "memory stream length");
    }
    r->crc = crc32_gzip_refl(r->crc, buf, n);
}

/* In contrast to cvm_load_pie, any malformed cell aborts this private
 * staging job. There is no caller-visible VM to roll back. The producer
 * checks ordering across slots before queuing each one. */
#define TAG (1UL<<63)
#define OFFSET_MASK ((1UL<<47)-1)
static CvmAddr unpack(unsigned long x) {
    return (CvmAddr){ (long)((x>>47)&65535), x & OFFSET_MASK };
}

static void encode_prefix(Job *j, size_t last);

static void install_cells(void *ctx, Slot *s) {
    Job *j = ctx;
    unsigned long prev = TAG-1;
    for (size_t k = 0; k < s->n; k += WIDTH) {
        const Byte *p = s->data+k;
        unsigned long key = word(p);
        CHECK(key > prev, "cell order");
        prev = key;
        CvmAddr a = unpack(key);
        CHECK(!j->sparse || (a.seg && a.seg != 2), "source contains program or output");
        unsigned long high = word(p+32);
        /* Only fresh ordinary cells may be decoded in place. Keep aliases,
         * builtin rules, large felts and invalid addresses on the VM path. */
        CvmValue tmp, *x = &tmp;
        Segment *seg = NULL;
        if (a.seg > 0 && (size_t)a.seg < j->count && ((high & TAG) || !(high >> 59))) {
            seg = j->vm->segments+a.seg;
            if (!seg->builtin && a.off >= seg->used && a.off < seg->cap)
                x = seg->data+a.off;
        }
        if (high & TAG) {
            unsigned long low = word(p+8);
            CHECK(high == TAG && !(low & TAG) && !word(p+16) && !word(p+24),
                  "noncanonical pointer");
            CvmAddr target = unpack(low);
            CHECK((size_t)target.seg < j->count && target.off <= j->sizes[target.seg],
                  "pointer outside reservation");
            *x = (CvmValue){.kind=CVM_PTR,.as.p=target};
        } else {
            x->kind = CVM_FELT;
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
            for (size_t i = 0; i < 4; ++i) x->as.f.limb[i] = word(p+8+8*i);
#else
            memcpy(x->as.f.limb,p+8,32);
#endif
        }
        if (x == &tmp) ok(cvm_write_ref(j->vm,a,x));
        else seg->used = a.off+1;
    }
    /* The loader is the only writer. Strict global address order freezes
     * every cell and hole through this slot. The replay CPU subsequently
     * runs assigned-only, so this exact prefix can already be encoded.
     * Never use this for mutable sparse reconstruction or capture. */
    if (j->incoming) {
        size_t last = (size_t)unpack(prev).seg;
        /* The first installed address beyond Pedersen seals that entire
         * segment. The workers only read it and their private scratch. */
        if (j->next_seg <= 3 && last > 3 && j->sizes[3] >= 3*1024)
            check_begin(&j->checks,j->vm,j->check_workers);
        encode_prefix(j,s->last ? j->count-1 : last);
    }
}

#ifdef SNOS_REFERENCE_CODEC
static void reference_load(void *ctx, Slot *s) {
    Job *j = ctx;
    if (j->sparse) {
        for (size_t k = 0; k < s->n; k += WIDTH) {
            unsigned long seg = (word(s->data+k) >> 47) & 65535;
            CHECK(seg && seg != 2, "source contains program or output");
        }
    }
    ok(cvm_load_pie(j->vm, s->data, s->n));
}

#endif
static void load_cells(Job *j, Reader *r) {
    Pipe *p = j->incoming ? j->incoming : &j->writer.pipe;
    EVP_MD_CTX *source = EVP_MD_CTX_new();
    CHECK(source, "source hash allocation");
    _Static_assert(WIDTH*CHUNK <= BATCH, "queue slot");
    unsigned long prev = (1UL << 63) - 1;
    size_t length = r->memory.uncompressed_size;
    int method;
    CHECK(unzGoToFilePos64(r->file, &r->position) == UNZ_OK &&
          unzOpenCurrentFile2(r->file, &method, NULL, 1) == UNZ_OK &&
          (unsigned)method == r->memory.compression_method, "open memory");
    r->remaining = r->memory.compressed_size;
    CHECK(method || length == r->remaining, "stored size");
    isal_inflate_init(&r->state);
    CHECK(EVP_DigestInit_ex(source, EVP_sha256(), NULL), "sha init");
    j->records = length/WIDTH;
    if (j->wide && !j->sparse) start_hash(p,source);
#ifdef SNOS_REFERENCE_CODEC
    (void)install_cells;
    start_pipe(p, reference_load, j);
#else
    start_pipe(p, install_cells, j);
#endif
    while (length) {
        Byte *buf = p->slots[p->slot].data;
        size_t n = length > WIDTH*CHUNK ? WIDTH*CHUNK : length;
        read_exact(r, buf, n, n == length);
        CHECK(word(buf) > prev, "cross-chunk cell order");
        if (!j->sparse && !p->hash) CHECK(EVP_DigestUpdate(source, buf, n), "memory hash");
        prev = word(buf+n-WIDTH);
        length -= n;
        p->used = n;
        submit(p, length == 0);
    }
    CHECK(!r->remaining && r->crc == r->memory.crc && unzCloseCurrentFile(r->file) == UNZ_OK &&
          unzClose(r->file) == UNZ_OK, "memory length or CRC");
    if (!j->sparse) CHECK(EVP_DigestFinal_ex(source, j->digests[4], NULL), "memory hash");
    EVP_MD_CTX_free(source);
}

static void touch(Job *j, CvmAddr a, int derive) {
    if (a.seg != 1 && a.seg != 2) return;
    CHECK(a.off < j->sizes[a.seg], "operand bounds");
    Byte *state = j->marks[a.seg]+a.off/4;
    unsigned shift = 2*(a.off%4);
    if (!(*state & (3u<<shift))) {
        *state |= (Byte)((derive ? 2u : 1u)<<shift);
        j->derived[a.seg] += derive;
    }
}

/* Inputs win over destinations on alias. Only omit a cell when its first
 * access fixes its value from operands that remain available at this step. */
static void classify(Job *j, CvmRegs r) {
    CvmInsn d;
    if (!r.pc.seg && r.pc.off < j->program->count) {
        const Plan *plan = j->program->plan+r.pc.off;
        CHECK(plan->valid, "decode");
        d = plan->insn;
    } else {
        CvmValue ins = cvm_read(j->vm, r.pc);
        CHECK(ins.kind == CVM_FELT && cvm_decode(&d, ins.as.f.limb[0], ins.as.f.limb[1]), "decode");
    }
    CvmAddr a[3];
    ok(cvm_operands_at(j->vm, &r, &d, a));
    touch(j, r.pc, 0);
    if (d.ext) {
        CHECK(d.ext <= 2, "unsupported extension");
        touch(j, (CvmAddr){1,r.ap}, 0);
        for (int i = 0; i < 3; ++i) {
            touch(j, a[i], 0);
            CvmValue x = cvm_read(j->vm, a[i]);
            CHECK(x.kind != CVM_PTR || x.as.p.seg > 2, "indirect Blake stack access");
        }
    } else if (d.opcode == 1 && d.source) {
        touch(j, a[1], 0);
        touch(j, a[0], 1);
        touch(j, a[2], 1);
    } else if (d.opcode == 4 && a[1].seg == 2 && !d.res) {
        touch(j, a[0], 0);
        touch(j, a[2], 0);
        touch(j, a[1], 1);
    } else {
        touch(j, a[0], 0);
        touch(j, a[1], 0);
        touch(j, a[2], d.opcode == 4);
    }
}

static int pointer(Job *j, size_t offset, long seg, size_t expected) {
    CvmValue x = cvm_read(j->vm, (CvmAddr){1,offset});
    return x.kind == CVM_PTR && x.as.p.seg == seg && x.as.p.off == expected;
}

static const char *execute(Job *j) {
    double start = now();
    CvmAddr stop = {14,0};
    for (int i = 0; i < FRAME; ++i)
        if (!pointer(j, i, i+2, 0)) return "frame pointer";
    cvm_start(j->vm, (CvmRegs){{0,j->entry}, FRAME, FRAME});
    cvm_assigned_only(j->vm, !j->sparse);
    CvmRegs rows[CHUNK];
    for (size_t left = j->steps; left;) {
        size_t n = j->capture && left > CHUNK ? CHUNK : left, done = 0;
        CvmError err = cvm_run(j->vm, n, &stop, j->capture ? rows : NULL, &done, 1);
        if (err || n != done)
            fprintf(stderr, "stopped at step %zu of %zu\n", j->steps-left+done, j->steps);
        if (err) return cvm_error(err);
        if (done != n) return "early stop";
        if (j->capture) for (size_t k = 0; k < done; ++k) classify(j, rows[k]);
        left -= n;
    }
    CvmRegs r = cvm_regs(j->vm);
    if (r.pc.seg != 14 || r.pc.off || r.fp || r.ap != j->sizes[1]) return "final state";
    if (j->capture && j->derived[2] != j->sizes[2]) return "output not fully derivable";
    j->cpu_ms = (now()-start)*1e3;
    return NULL;
}

/* When replaying a complete PIE, assigned_run (including its fallback)
 * cannot install cells, even for extended opcodes. Only that worker uses
 * the original VM scratch. Sparse reconstruction and capture finish all
 * writes before handing memory to the readers. */
static const char *validate(Job *j) {
    CvmAddr pedersen_end = {0};
    if (!j->checks.count && j->sizes[3] >= 3*1024)
        check_begin(&j->checks,j->vm,j->check_workers);
    const char *invalid = (!j->sparse && !j->capture) ? execute(j) : NULL;
    double start = now();
    CvmError pedersen_error = check_finish(&j->checks,&pedersen_end);
    if (invalid) return invalid;
    CvmRegs r = cvm_regs(j->vm);
    for (int i = 0; i < 11; ++i) {
        CvmAddr end;
        CvmError e;
        if (i == 1 && j->checks.count) {
            e = pedersen_error;
            end = pedersen_end;
        } else e = cvm_validate(j->vm, i+2, &end);
        if (e) return cvm_error(e);
        if (end.seg != i+2 || end.off != j->sizes[i+2]) return "builtin size";
        if (!pointer(j,r.ap-11+i,end.seg,end.off)) return "frame pointer";
    }
    for (size_t i = 0; i < j->sizes[2]; ++i) {
        CvmValue x = cvm_read(j->vm, (CvmAddr){2,i});
        if (x.kind != CVM_FELT) return "output gap";
        if ((i == 8 || i == 9) && (x.as.f.limb[0] != i-8 ||
            x.as.f.limb[1] || x.as.f.limb[2] || x.as.f.limb[3]))
            return "expected full output without KZG";
        if (i < 6) {
            fprintf(stderr, "output[%zu]=0x", i);
            for (int k = 3; k >= 0; --k) fprintf(stderr, "%016lx", x.as.f.limb[k]);
            fputc('\n', stderr);
        }
    }
    j->validate_ms = (now()-start)*1e3;
    return NULL;
}

/* Report errors to the owner. Never run process teardown from the
 * checker while OpenSSL and the ZIP workers are still active. */
static void *verify(void *arg) {
    Job *j = arg;
    j->invalid = validate(j);
    return NULL;
}

/* Serialize directly into the compression queue. Capture deliberately
 * keeps the VM encoder for an independent reconstruction check. In this
 * profile segment zero has no writable suffix.
 * Resume on the last segment because the next slot may extend it.
 * The immutable program is always encoded from the VM in full, even
 * if its source cells are missing. The two memory digests must agree. */
static void encode_prefix(Job *j, size_t last) {
    Pipe *p = &j->writer.pipe;
    const Cvm *vm = j->vm;
    CHECK(!vm->temp_count && vm->count == j->count &&
          vm->program->count == vm->segments[0].used, "unexpected segment profile");
    for (size_t seg = j->next_seg; seg <= last; ++seg) {
        const Segment *s = vm->segments+seg;
        const CvmValue *data = seg ? s->data : vm->program->image;
        CHECK(s->used <= j->sizes[seg], "segment overrun");
        unsigned long base = TAG | ((unsigned long)seg << 47);
        size_t first = seg == j->next_seg ? j->next_offset : 0;
        for (size_t i = first; i < s->used; ++i) {
            const CvmValue *x = data+i;
            if (!x->kind) continue;
            if (BATCH-p->used < WIDTH) {
                if (!p->hash) CHECK(EVP_DigestUpdate(j->digest, p->slots[p->slot].data, p->used), "memory hash");
                submit(p, 0);
            }
            ok(snos_put_cell(p->slots[p->slot].data+p->used,base | i,x,vm->count));
            p->used += WIDTH;
            ++j->emitted;
        }
    }
    j->next_seg = last;
    j->next_offset = vm->segments[last].used;
}

static CvmError emit(void *ctx, const Byte *buf, size_t n) {
    Job *j = ctx;
    Byte kept[7680];
    if (n % WIDTH || !EVP_DigestUpdate(j->digest, buf, n)) return CVM_OPERAND;
    if (j->capture) {
        size_t at = 0;
        for (size_t k = 0; k < n; k += WIDTH) {
            unsigned long key = word(buf+k), seg = (key>>47)&65535, off = key&((1UL<<47)-1);
            if (!seg || seg == 2 || (seg == 1 && ((j->marks[1][off/4] >> (2*(off%4))) & 3) == 2)) continue;
            if (at + WIDTH > sizeof kept) return CVM_LIMIT;
            memcpy(kept+at, buf+k, WIDTH);
            at += WIDTH;
        }
        n = at;
        buf = kept;
    }
    append(&j->writer.pipe, buf, n);
    j->emitted += n/WIDTH;
    return CVM_OK;
}

static void write_slot(void *ctx, Slot *slot) {
    ok(snos_pack_bytes(ctx,members[4],slot->data,slot->n));
    if (slot->last) ok(snos_pack_bytes(ctx,members[4],NULL,0));
}

static void begin_archive(Job *j, const char *path) {
    char *tmp = NULL;
    int fd;
    if (path) {
        struct stat before;
        CHECK(lstat(path,&before) && errno == ENOENT, "cannot publish (destination must be new)");
        size_t n = strlen(path)+16;
        tmp = malloc(n);
        CHECK(tmp, "temporary path");
        snprintf(tmp, n, "%s.tmp.XXXXXX", path);
        fd = mkstemp(tmp);
        CHECK(fd >= 0, "create temporary output");
        temporary = tmp;
    } else {
        fd = snos_pack_fd();
        CHECK(fd >= 0, "create memory file");
    }
    Writer *w = &j->writer;
    SnosPack *pack = NULL;
    if (j->pack && !j->capture) {
        size_t estimate = 1024;
        for (int i = 0; i < 4; ++i) estimate += j->lengths[i];
        for (size_t i = 0; i < j->count; ++i) estimate += WIDTH*j->sizes[i];
        int store = j->pack == 2 && estimate <= (96UL<<20);
        pack = snos_pack_start(fd,store,0);
        CHECK(pack,"prepare archive");
        for (int i = 0; i < 4; ++i) {
            ok(snos_pack_bytes(pack,members[i],j->json[i],j->lengths[i]));
            ok(snos_pack_bytes(pack,members[i],NULL,0));
        }
        start_pipe(&w->pipe,write_slot,pack);
    } else {
        char proc[64];
        snprintf(proc, sizeof proc, "/proc/self/fd/%d", fd);
        w->file = zipOpen64(proc, APPEND_STATUS_CREATE);
        CHECK(w->file, "ZIP output");
        for (int i = 0; i < 4; ++i) {
            begin(w, members[i]);
            w->pipe.context = w;
            w->pipe.consume = NULL;
            append(&w->pipe, j->json[i], j->lengths[i]);
            submit(&w->pipe, 1);
        }
        begin(w, j->capture ? "snos.cells" : members[4]);
        start_pipe(&w->pipe, compress_slot, w);
    }
    CHECK(EVP_DigestInit_ex(j->digest, EVP_sha256(), NULL), "sha init");
    j->pack_state = pack;
    j->fd = fd;
}

/* The receipt binds the four JSON members and the complete reconstructed
 * memory. Only a verified result may be linked or passed to a child. */
static int publish(Job *j, const char *path, const char *expected, char receipt[65]) {
    pthread_t checker;
    int overlap = j->wide && !j->capture;
    if (overlap) CHECK(!pthread_create(&checker,NULL,verify,j), "verification thread");
    else {
        verify(j);
        if (j->invalid) fail(j->invalid);
    }
    if (!j->incoming) begin_archive(j,path);
    int fd = j->fd;
    char *tmp = temporary;
    SnosPack *pack = j->pack_state;
    Writer *w = &j->writer;
    Byte result[32];
#ifdef SNOS_REFERENCE_CODEC
    ok(cvm_encode_pie(j->vm, emit, j));
#else
    if (j->capture) ok(cvm_encode_pie(j->vm, emit, j));
    else if (!j->incoming) {
        if (j->wide) start_hash(&w->pipe,j->digest);
        encode_prefix(j,j->count-1);
        if (!w->pipe.hash) CHECK(EVP_DigestUpdate(j->digest, w->pipe.slots[w->pipe.slot].data,
                                                  w->pipe.used), "memory hash");
    }
#endif
    submit(&w->pipe, 1);
    /* No digest, publication or consumer before the validation barrier. */
    if (overlap) CHECK(!pthread_join(checker,NULL), "verification join");
    if (j->invalid) {
        if (pack) snos_pack_end(pack);
        else zipClose(w->file,NULL);
        close(fd);
        fail(j->invalid);
    }
    CHECK(EVP_DigestFinal_ex(j->digest, result, NULL), "sha final");
    if (!j->sparse) CHECK(!memcmp(j->digests[4], result, 32), "source memory mismatch");
    else memcpy(j->digests[4], result, 32);
    hash(j->digests, sizeof j->digests, result);
    hex(result, receipt);
    if (j->sparse) CHECK(j->emitted >= j->records + j->sizes[0] + j->sizes[2], "cell accounting");
    if (!j->capture) CHECK(!strcmp(receipt, expected), "reconstructed PIE digest mismatch");
    if (pack) ok(snos_pack_end(pack));
    else CHECK(zipClose(w->file, NULL) == ZIP_OK, "finish archive");
    struct stat st;
    CHECK(!fstat(fd, &st) && st.st_size > 0, "output length");
    CHECK(j->capture || st.st_size <= (256L << 20), "PIE exceeds sidecar input limit");
    if (path) CHECK(!fsync(fd) && !close(fd), "sync archive");
    else CHECK(snos_pack_seal(fd), "seal handoff");
    fprintf(stderr, "zip_bytes=%ld\n", (long)st.st_size);
    if (j->check_chain) {
        stage = "header binding";
        double start = now();
        CHECK(snos_headers(j->vm, j->recording), "chain, height, root or hash mismatch");
        j->header_ms = (now()-start)*1e3;
        stage = "publication";
    }
    if (!path) return fd;
    /* The file fsync above makes data durable. Sync its directory too
     * after both namespace changes. On a late failure the checked file
     * can already exist, but no success receipt will be issued. */
    char *slash = strrchr(tmp,'/');
    if (slash) *slash = 0;
    int dir = open(!slash ? "." : slash == tmp ? "/" : tmp,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if (slash) *slash = '/';
    CHECK(dir >= 0, "open publication directory");
    CHECK(link(tmp, path) == 0, "cannot publish (destination must be new)");
    CHECK(unlink(tmp) == 0, "temporary cleanup after link");
    temporary = NULL;
    free(tmp);
    CHECK(!fsync(dir) && !close(dir), "directory sync after link");
    return -1;
}

/* Keep the descriptor in this process. The child and its adapter may
 * close inherited descriptors. No archive survives this parent process. */
static int handoff(int fd, char **args) {
    char path[80];
    snprintf(path,sizeof path,"/proc/%ld/fd/%d",(long)getpid(),fd);
    for (size_t i = 1; args[i]; ++i)
        if (!strcmp(args[i],"@PIE@")) args[i] = path;
    pid_t pid;
    int error = posix_spawnp(&pid,args[0],NULL,NULL,args,environ);
    if (error) {
        fprintf(stderr,"snos-c: cannot launch consumer: %s\n",strerror(error));
        close(fd);
        return 127;
    }
    int status = 0;
    pid_t waited;
    do waited = waitpid(pid,&status,0); while (waited < 0 && errno == EINTR);
    close(fd);
    if (waited != pid) return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128+WTERMSIG(status);
}

int main(int argc, char **argv) {
    stage = "usage";
    if (argc == 2 && !strcmp(argv[1],"--help")) {
        puts("Usage: snos-c COMMAND ...\n"
             "  inspect ARCHIVE.zip                      report metadata and budgets only\n"
             "  capture REFERENCE.zip JOB.zip            record a sparse job\n"
             "  build JOB.zip PIE.zip DIGEST             reconstruct and verify\n"
             "  replay SOURCE.zip PIE.zip DIGEST         check a complete assignment\n"
             "  mainnet JOB.zip PIE.zip DIGEST           also query live header boundaries\n"
             "  recorded JOB.zip PIE.zip DIGEST HEADERS  check saved header boundaries\n"
             "  handoff[-live] JOB.zip DIGEST -- CMD ... @PIE@ ...\n"
             "DIGEST must independently pin all five expanded members (64 lowercase hex digits).\n"
             "Output paths must be new.");
        return 0;
    }
    int inspect = argc == 3 && !strcmp(argv[1],"inspect");
    int capture = argc == 4 && !strcmp(argv[1], "capture");
    int chain = (argc == 5 && !strcmp(argv[1], "mainnet")) ||
                (argc == 6 && !strcmp(argv[1], "recorded"));
    int live = argc >= 7 && !strcmp(argv[1],"handoff-live");
    int direct = argc >= 7 && (live || !strcmp(argv[1],"handoff")) && !strcmp(argv[4],"--");
    if (direct) {
        int positions = 0;
        for (int i = 6; i < argc; ++i) positions += !strcmp(argv[i],"@PIE@");
        CHECK(positions == 1,"expected one @PIE@ argument");
    }
    int sparse = direct || chain || (argc == 5 && !strcmp(argv[1], "build"));
    int replay = argc == 5 && !strcmp(argv[1], "replay");
    CHECK(inspect || capture || sparse || replay,
          "capture REFERENCE.zip JOB.zip | build|mainnet JOB.zip PIE.zip DIGEST | recorded JOB.zip PIE.zip DIGEST HEADERS.json | replay SOURCE.zip PIE.zip DIGEST | handoff[-live] JOB.zip DIGEST -- COMMAND ... @PIE@ ...");
    if (sparse || replay) {
        const char *pin = argv[direct ? 3 : 4];
        CHECK(strlen(pin) == 64 && strspn(pin,"0123456789abcdef") == 64,
              "invalid digest (expected 64 lowercase hex digits)");
    }
    CHECK(!atexit(cleanup), "cleanup");
    double start = now();
    Job *j = calloc(1, sizeof *j);
    CHECK(j && (j->digest = EVP_MD_CTX_new()), "allocation");
    const char *threads = getenv("SNOS_IO_THREADS");
    CHECK(!threads || !strcmp(threads,"2") || !strcmp(threads,"3"), "SNOS_IO_THREADS must be 2 or 3");
    j->wide = threads ? *threads == '3' : sysconf(_SC_NPROCESSORS_ONLN) >= 3;
    const char *hugepages = getenv("SNOS_HUGEPAGES");
    CHECK(!hugepages || !strcmp(hugepages,"0") || !strcmp(hugepages,"1"),
          "SNOS_HUGEPAGES must be 0 or 1");
    j->hugepages = hugepages && *hugepages == '1';
    const char *checks = getenv("SNOS_CHECK_THREADS");
    CHECK(!checks || (checks[0] >= '1' && checks[0] <= '0'+SNOS_CHECK_LIMIT && !checks[1]),
          "SNOS_CHECK_THREADS must be 1 to 4");
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    j->check_workers = checks ? checks[0]-'0' : !j->wide ? 1 : cores >= 8 ? 3 : cores >= 4 ? 2 : 1;
    const char *pipeline = getenv("SNOS_REPLAY_OVERLAP");
    CHECK(!pipeline || !strcmp(pipeline,"0") || !strcmp(pipeline,"1"),
          "SNOS_REPLAY_OVERLAP must be 0 or 1");
    const char *level = getenv("SNOS_DEFLATE");
    if (level && !strcmp(level,"parallel")) j->pack = 1;
    else if (!level && direct) j->pack = 2;
    else CHECK(!level || !strcmp(level,"0") || !strcmp(level,"1"), "SNOS_DEFLATE must be 0, 1 or parallel");
    if (level && *level == '1') {
        j->writer.level_buf = malloc(ISAL_DEF_LVL1_DEFAULT);
        CHECK(j->writer.level_buf, "compression scratch");
    }
    j->inspect = inspect;
    j->capture = capture;
    j->sparse = sparse;
    j->check_chain = chain || live;
    j->recording = argc == 6 ? argv[5] : NULL;
    stage = "metadata";
    int fd = open(argv[2], O_RDONLY);
    struct stat s;
    CHECK(fd >= 0 && !fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_size <= (1L<<31), "input file");
    char input[64];
    snprintf(input, sizeof input, "/proc/self/fd/%d", fd);
    Reader *reader = calloc(1, sizeof *reader);
    CHECK(reader, "reader allocation");
    read_job(j, reader, input);
    size_t bytes = reader->memory.uncompressed_size;
    prepare(j, bytes);
    if (inspect) {
        CHECK(unzClose(reader->file) == UNZ_OK && !close(fd), "close input");
        printf("{\"kind\":\"%s\",\"verified\":false,\"steps\":%zu,\"segments\":%zu,"
               "\"program_words\":%zu,\"input_records\":%zu,\"reserved_cells\":%zu,"
               "\"cell_bytes\":%zu,\"memory_bin_bound\":%zu,\"archive_bytes\":%zu}\n",
               j->sparse ? "job" : "pie",j->steps,j->count,j->sizes[0],bytes/WIDTH,
               j->reserved,j->reserved*sizeof(CvmValue),j->reserved*WIDTH,(size_t)s.st_size);
        free(reader);
        EVP_MD_CTX_free(j->digest);
        for (int i = 0; i < 4; ++i) free(j->json[i]);
        free(j->writer.level_buf);
        free(j);
        return 0;
    }
    double ready = now();
    stage = "memory";
#ifndef SNOS_REFERENCE_CODEC
    /* Limited-core hosts can spend more time contending for CPU than
     * they save in overlap. Select the extra FIFO only when requested. */
    if (replay && j->wide && pipeline && *pipeline == '1') {
        stage = "replay";
        j->incoming = calloc(1,sizeof *j->incoming);
        CHECK(j->incoming,"input queue");
        begin_archive(j,argv[3]);
        start_hash(&j->writer.pipe,j->digest);
    }
#endif
    load_cells(j, reader);
    free(reader);
    CHECK(!close(fd), "close input");
    double loaded = now();
    if (!j->incoming) stage = "execution";
    if (j->sparse || j->capture) {
        const char *invalid = execute(j);
        if (invalid) fail(invalid);
    }
    double ran = now();
    char receipt[65];
    if (!j->incoming) stage = "publication";
    int sealed = publish(j, direct ? NULL : argv[3], capture ? NULL : argv[direct ? 3 : 4], receipt);
    double end = now();
    if (j->sparse) {
        j->derived[2] = j->sizes[2];
        j->derived[1] = j->emitted - j->records - j->sizes[0] - j->derived[2];
    }
    fprintf(stderr, "mode=%s steps=%zu cells_in=%zu cells_out=%zu derived_stack=%zu "
            "derived_output=%zu metadata_ms=%.3f read_ms=%.3f cpu_ms=%.3f validate_ms=%.3f "
            "verify_publish_ms=%.3f headers_ms=%.3f total_ms=%.3f pipelined=%d\n",
            argv[1], j->steps, j->records, j->emitted, j->derived[1], j->derived[2],
            (ready-start)*1e3, (loaded-ready)*1e3, j->cpu_ms, j->validate_ms, (end-ran)*1e3-j->header_ms, j->header_ms, (end-start)*1e3, j->incoming != NULL);
    cvm_free(j->vm);
    cvm_program_free(j->program);
    cvm_pedersen_table_free(j->table);
    EVP_MD_CTX_free(j->digest);
    for (int i = 0; i < 4; ++i) free(j->json[i]);
    free(j->writer.level_buf);
    free(j->incoming);
    free(j->marks[1]);
    free(j->marks[2]);
    free(j);
    if (direct) return handoff(sealed, argv+5);
    puts(receipt);
    return 0;
}
