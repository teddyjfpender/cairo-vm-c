/* The test-only producer uses hint assignments derived from a recorded
 * witness. No PIE metadata or expected number of steps enters snos_execute. */
#define _GNU_SOURCE
#include <unistd.h>
#include <minizip/unzip.h>
#include <fcntl.h>
#include <errno.h>
#include "os.h"
#include "cell.h"
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASSERT(x) do { if (!(x)) { fprintf(stderr,"test_os:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
static unsigned long read64(const unsigned char *b) {
    unsigned long v = 0;
    for (int i = 7; i >= 0; --i) v = (v<<8) | b[i];
    return v;
}
/* Decode with an independent byte reader. Both pointer tags and all
 * four felt limbs must survive an unaligned destination without overruns. */
static void cell_encoding(void) {
    unsigned char buf[42];
    memset(buf,0xa5,sizeof buf);
    unsigned char *row = buf+1;
    unsigned long key = (1UL<<63) | (65535UL<<47) | 2345;
    CvmValue x = {.kind=CVM_FELT, .as.f={{0x123456789abcdef0UL,1,~0UL,3}}};
    ASSERT(!snos_put_cell(row,key,&x,65536) && read64(row) == key);
    for (int k = 0; k < 4; ++k) ASSERT(read64(row+8+8*k) == x.as.f.limb[k]);
    x.kind = CVM_PTR;
    x.as.p = (CvmAddr){65535,(1UL<<47)-1};
    ASSERT(!snos_put_cell(row,key,&x,65536) && read64(row) == key);
    ASSERT(read64(row+8) == (1UL<<63)-1 && !read64(row+16) && !read64(row+24));
    ASSERT(read64(row+32) == 1UL<<63);
    ASSERT(snos_put_cell(row,key,&x,65535) == CVM_ADDRESS);
    x.as.p.off++;
    ASSERT(snos_put_cell(row,key,&x,65536) == CVM_ADDRESS);
    x.as.p = (CvmAddr){-1,0};
    ASSERT(snos_put_cell(row,key,&x,65536) == CVM_ADDRESS);
    x.kind = CVM_EMPTY;
    ASSERT(snos_put_cell(row,key,&x,65536) == CVM_OPERAND);
    ASSERT(buf[0] == 0xa5 && buf[41] == 0xa5);
}

static CvmAddr addr(unsigned long k) {
    return (CvmAddr){(long)((k>>47)&65535),k&((1UL<<47)-1)};
}
static double millis(void);
typedef struct {
    FILE *file;
    size_t steps, calls, entry, words;
    uint64_t visits;
    int indexed;
    double seeded;
} Source;

static int selected(const Source *s, CvmAddr pc) {
    return pc.seg || pc.off >= s->words || pc.off == s->entry || pc.off % 257 == 0;
}
static CvmError feed(void *ctx, SnosRun *r, CvmRegs regs) {
    Source *s = ctx;
    if (regs.ap != 13 || regs.fp != 13) return CVM_ASSERT;
    if (s->indexed) {
        uint32_t *bounds = calloc(s->words+1,sizeof *bounds);
        ASSERT(bounds);
        ASSERT(snos_index_hints(r,NULL,s->words) == CVM_OPERAND);
        ASSERT(snos_index_hints(r,bounds,s->words-1) == CVM_OPERAND);
        bounds[1] = 2;
        ASSERT(snos_index_hints(r,bounds,s->words) == CVM_OPERAND);
        for (size_t i = 0; i < s->words; ++i)
            bounds[i+1] = bounds[i]+selected(s,(CvmAddr){0,i});
        ASSERT(!snos_index_hints(r,bounds,s->words));
        ASSERT(snos_index_hints(r,bounds,s->words) == CVM_OPERAND);
        free(bounds);
    }
    unsigned char bytes[40*1024];
    size_t offset = 0, n = 0;
    rewind(s->file);
    for (;;) {
        if (offset == n) {
            n = fread(bytes,1,sizeof bytes,s->file);
            if (!n && feof(s->file) && !ferror(s->file)) {
                s->seeded = millis();
                return CVM_OK;
            }
            if (!n || n%40) return CVM_OPERAND;
            offset = 0;
        }
        const unsigned char *buf = bytes+offset;
        offset += 40;
        CvmAddr a = addr(read64(buf));
        CvmValue x = {0};
        if (buf[39] & 128) {
            x.kind = CVM_PTR;
            x.as.p = addr(read64(buf+8));
        } else {
            x.kind = CVM_FELT;
            for (int i = 0; i < 4; ++i) x.as.f.limb[i] = read64(buf+8+8*i);
        }
        if ((a.seg == 1 && a.off < 13) || (a.seg == 15 && a.off < 4)) {
            CvmValue known = snos_read(r,a);
            ASSERT(known.kind == x.kind);
            if (x.kind == CVM_PTR) {
                ASSERT(known.as.p.seg == x.as.p.seg && known.as.p.off == x.as.p.off);
            } else ASSERT(!memcmp(&known.as.f,&x.as.f,sizeof(Felt)));
            continue;
        }
        CvmError e = snos_assign(r,a,x);
        if (e) return e;
    }
}

static CvmError step(void *ctx, SnosRun *r, CvmRegs regs) {
    Source *s = ctx;
    if (!s->steps) {
        CvmValue v = snos_read(r,regs.pc);
        ASSERT(snos_assign(r,(CvmAddr){2,0},v) == CVM_ADDRESS);
        ASSERT(snos_assign(r,(CvmAddr){1,0},v) == CVM_ADDRESS);
        ASSERT(snos_assign(r,regs.pc,v) == CVM_ADDRESS);
    }
    ++s->steps;
    if (selected(s,regs.pc)) {
        ++s->calls;
        s->visits = (s->visits*1000003u + regs.pc.off)*31u + regs.ap + regs.fp*17u;
    } else ASSERT(!s->indexed);
    return CVM_OK;
}
static CvmError fail_sink(void *ctx, const char *name, const unsigned char *p, size_t n) {
    (void)ctx; (void)name; (void)p; (void)n;
    return CVM_CONFLICT;
}

static double millis(void) {
    struct timespec t;
    ASSERT(!clock_gettime(CLOCK_MONOTONIC,&t));
    return t.tv_sec*1000.0 + t.tv_nsec/1e6;
}

typedef struct { size_t bytes, members; } SinkStats;
static CvmError count_member(void *ctx, const char *name, const unsigned char *data, size_t n) {
    SinkStats *s = ctx;
    ASSERT(name && s->members < 5);
    if (!n) {
        ASSERT(!data);
        ++s->members;
    } else {
        ASSERT(data);
        if (s->members == 4) ASSERT(!strcmp(name,"memory.bin") && n%40 == 0);
        s->bytes += n;
    }
    return CVM_OK;
}

/* A ZIP implementation may choose different DEFLATE encodings of the
 * same payload. Require identical names, order, lengths, all expanded
 * bytes and valid CRCs even when compressed byte counts differ. */
static void compare_members(int fd, const char *path) {
    char proc[64];
    snprintf(proc,sizeof proc,"/proc/self/fd/%d",fd);
    unzFile a = unzOpen64(proc), b = unzOpen64(path);
    ASSERT(a && b && !unzGoToFirstFile(a) && !unzGoToFirstFile(b));
    for (int i = 0; i < 5; ++i) {
        unz_file_info64 left, right;
        char x[64] = {0}, y[64] = {0};
        ASSERT(!unzGetCurrentFileInfo64(a,&left,x,sizeof x,NULL,0,NULL,0));
        ASSERT(!unzGetCurrentFileInfo64(b,&right,y,sizeof y,NULL,0,NULL,0));
        ASSERT(left.size_filename < sizeof x && left.size_filename == right.size_filename &&
               !memcmp(x,y,sizeof x) && left.uncompressed_size == right.uncompressed_size &&
               left.compression_method == right.compression_method && left.crc == right.crc);
        ASSERT(!unzOpenCurrentFile(a) && !unzOpenCurrentFile(b));
        unsigned char u[65536], v[65536];
        size_t total = 0;
        for (;;) {
            int n = unzReadCurrentFile(a,u,sizeof u);
            ASSERT(n >= 0 && n == unzReadCurrentFile(b,v,sizeof v));
            if (!n) break;
            ASSERT(!memcmp(u,v,(size_t)n));
            total += (size_t)n;
        }
        ASSERT(total == left.uncompressed_size && !unzCloseCurrentFile(a) &&
               !unzCloseCurrentFile(b));
        int next = i == 4 ? UNZ_END_OF_LIST_OF_FILE : UNZ_OK;
        ASSERT(unzGoToNextFile(a) == next && unzGoToNextFile(b) == next);
    }
    ASSERT(!unzClose(a) && !unzClose(b));
}

int main(int argc, char **argv) {
    cell_encoding();
    int timing = argc == 4 && !strcmp(argv[3],"--timing");
    ASSERT(argc == 6 || timing);
    FILE *f = fopen(argv[1],"rb");
    SnosPlan p = {0};
    ASSERT(f && fscanf(f,"%zu %zu %zu",&p.words,&p.main_pc,&p.segments) == 3);
    ASSERT(p.words <= 1048576 && p.segments <= 65536);
    Felt *code = calloc(p.words,sizeof *code);
    size_t *caps = calloc(p.segments,sizeof *caps);
    ASSERT(code && caps);
    for (size_t i = 0; i < p.segments; ++i) ASSERT(fscanf(f,"%zu",&caps[i]) == 1);
    for (size_t i = 0; i < p.words+6; ++i) {
        char val[80];
        ASSERT(fscanf(f,"%79s",val) == 1);
        ASSERT(felt_parse(i < p.words ? &code[i] : &p.expected[i-p.words],val));
    }
    fclose(f);
    p.code = code;
    p.capacity = caps;
    Source src = {.file=fopen(argv[2],"rb"), .entry=p.main_pc, .words=p.words};
    ASSERT(src.file);
    SnosHints h = {&src,feed,step};
    SnosRun *r = NULL;
    SnosStats stats;
    CvmProgram *compiled = cvm_program(code,p.words);
    CvmPedersenTable *table = cvm_pedersen_table_new();
    ASSERT(compiled && table);
    p.compiled = compiled;
    p.table = table;
    p.code = NULL;
    p.max_steps = 1;
    SnosFootprint footprint;
    size_t previous = caps[1];
    caps[1] = SIZE_MAX;
    ASSERT(snos_preflight(&p,&footprint) == CVM_LIMIT && !footprint.reserved_cells);
    ASSERT(snos_execute(&p,&h,&r,&stats) == CVM_LIMIT && !r && !src.steps);
    caps[1] = previous;
    ASSERT(!snos_preflight(&p,&footprint));
    ASSERT(snos_execute(&p,&h,&r,&stats) == CVM_LIMIT && !r && stats.steps == 1);
    p.max_steps = 100000000;
    src.calls = src.visits = src.steps = 0;
    double start_reference = millis();
    CvmError e = snos_execute(&p,&h,&r,&stats);
    fprintf(stderr,"os execution: %s, steps=%zu holes=%zu output=%zu pc=%ld:%lu\n",
            cvm_error(e),stats.steps,stats.holes,stats.output_words,
            stats.registers.pc.seg,stats.registers.pc.off);
    ASSERT(!e && r && stats.steps == src.steps);
    double complete = millis();
    size_t calls = src.calls;
    uint64_t visits = src.visits;
    SnosStats plain = stats;
    double seeded = src.seeded;
    snos_free(r);
    src.calls = src.visits = src.steps = 0;
    src.indexed = 1;
    double start_index = millis();
    ASSERT(!snos_execute(&p,&h,&r,&stats));
    double indexed = millis();
    ASSERT(src.calls == calls && calls == src.steps && calls > 0 && calls < plain.steps);
    ASSERT(src.visits == visits && stats.steps == plain.steps && stats.holes == plain.holes &&
           stats.output_words == plain.output_words);
    fprintf(stderr, "dispatch steps=%zu calls=%zu all_ms=%.3f indexed_ms=%.3f "
            "all_with_seed_ms=%.3f indexed_with_seed_ms=%.3f\n",stats.steps,calls,
            complete-seeded,indexed-src.seeded,complete-start_reference,indexed-start_index);
    if (timing) {
        snos_free(r);
        cvm_program_free(compiled);
        cvm_pedersen_table_free(table);
        fclose(src.file);
        free(caps);
        free(code);
        return 0;
    }
    ASSERT(footprint.reserved_cells == stats.reserved_cells &&
           footprint.cell_bytes == stats.reserved_cells*sizeof(CvmValue) &&
           footprint.memory_bin_bound == stats.reserved_cells*40 &&
           footprint.access_bytes == (stats.reserved_cells+7)/8 &&
           footprint.index_bytes == 2*p.words);
    ASSERT(snos_members(r,fail_sink,NULL) == CVM_CONFLICT);
    SinkStats sink = {0};
    double begin = millis();
    ASSERT(!snos_members(r,count_member,&sink) && sink.members == 5);
    double streamed = millis();
    ASSERT(snos_save(r,argv[3]) == CVM_OK);
    double published = millis();
    ASSERT(snos_save_as(r,argv[4],(SnosCompression)33) == CVM_OPERAND);
    ASSERT(!snos_save_as(r,argv[4],SNOS_COMPACT));
    fprintf(stderr,"producer members=%zu bytes=%zu count_sink_ms=%.3f sync_fast_ms=%.3f sync_compact_ms=%.3f\n",
            sink.members,sink.bytes,streamed-begin,published-streamed,millis()-published);
    ASSERT(snos_save(r,argv[3]) != CVM_OK);
    int fd = -1;
    ASSERT(snos_seal(NULL,0,&fd) == CVM_OPERAND && fd == -1);
    ASSERT(snos_seal(r,7,&fd) == CVM_OPERAND && fd == -1);
    double start = millis();
    ASSERT(!snos_seal(r,0,&fd));
    double ready = millis();
    int seals = F_SEAL_SEAL | F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK;
    ASSERT(fcntl(fd,F_GET_SEALS) == seals && (fcntl(fd,F_GETFD) & FD_CLOEXEC));
    ASSERT(pwrite(fd,"x",1,0) == -1 && errno == EPERM);
    ASSERT(ftruncate(fd,0) == -1 && errno == EPERM);
    FILE *copy = fopen(argv[5],"wbx");
    ASSERT(copy);
    unsigned char buf[65536];
    ssize_t n;
    size_t length = 0;
    while ((n=read(fd,buf,sizeof buf)) > 0) {
        ASSERT(fwrite(buf,1,(size_t)n,copy) == (size_t)n);
        length += (size_t)n;
    }
    ASSERT(!n && length && !fclose(copy) && !close(fd));
    fprintf(stderr,"sealed ms=%.3f bytes=%zu\n",ready-start,length);
    size_t released;
    ASSERT(snos_seal_take(&r,7,&fd,&released) == CVM_OPERAND && r && fd == -1 && !released);
    start = millis();
    ASSERT(!snos_seal_take(&r,0,&fd,&released) && !r && fd >= 0);
    fprintf(stderr,"consumed ms=%.3f discarded_mapping_bytes=%zu\n",millis()-start,released);
    ASSERT(fcntl(fd,F_GET_SEALS) == seals);
    compare_members(fd,argv[5]);
    ASSERT(!close(fd));
    cvm_program_free(compiled);
    cvm_pedersen_table_free(table);
    p.compiled = NULL;
    p.table = NULL;
    p.code = code;
    h.step = NULL;
    src.indexed = 0;
    p.expected[0].limb[0] ^= 1;
    ASSERT(snos_execute(&p,&h,&r,NULL) == CVM_IDENTITY && !r);
    fclose(src.file);
    free(caps);
    free(code);
    return 0;
}
