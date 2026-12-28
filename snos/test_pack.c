/* Test the byte transport independently of the Cairo cell encoder. In
 * particular the lengths here need not be multiples of a PIE cell. */
#define _GNU_SOURCE
#include "pack.h"
#include <fcntl.h>
#include <minizip/unzip.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"test_pack:%d: %s\n",__LINE__,#x); exit(1); \
} } while (0)

enum { BATCH = SNOS_PACK_CHUNK, MAX_BYTES = 7*BATCH+19 };
static const char *const names[] = {
    "version.json", "metadata.json", "additional_data.json",
    "execution_resources.json", "memory.bin"
};
static const char *const json[] = {
    "{\"cairo_pie\":\"1.1\"}", "{\"program\":{}}", "{}", "{\"n_steps\":9}"
};

static void metadata(SnosPack *p) {
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned char *s = (const unsigned char *)json[i];
        CHECK(snos_pack_bytes(p,names[i],s,1) == CVM_OK);
        CHECK(snos_pack_bytes(p,names[i],s+1,strlen(json[i])-1) == CVM_OK);
        CHECK(snos_pack_bytes(p,names[i],NULL,0) == CVM_OK);
    }
}

static int pack(const unsigned char *data, size_t size, int store, unsigned workers) {
    static const size_t parts[] = {1,4093,16360,BATCH-3,2,7777,333333};
    int fd = snos_pack_fd();
    CHECK(fd >= 0);
    SnosPack *p = snos_pack_start(fd,store,workers);
    CHECK(p);
    metadata(p);
    for (size_t i = 0; size; ++i) {
        size_t n = workers == 1 ? size : parts[i % (sizeof parts/sizeof parts[0])];
        if (n > size) n = size;
        CHECK(snos_pack_bytes(p,names[4],data,n) == CVM_OK);
        data += n;
        size -= n;
    }
    CHECK(snos_pack_bytes(p,names[4],NULL,0) == CVM_OK);
    CHECK(snos_pack_end(p) == CVM_OK);
    return fd;
}

static int direct(const unsigned char *data, size_t size, int store) {
    int fd = snos_pack_fd();
    CHECK(fd >= 0);
    SnosPack *p = snos_pack_start(fd,store,2);
    CHECK(p);
    metadata(p);
    unsigned char fallback[16384];
    while (size) {
        unsigned char *out = fallback;
        size_t capacity = sizeof fallback;
        CHECK(!snos_pack_window(p,&out,&capacity));
        CHECK(store ? out == fallback && capacity == sizeof fallback :
                      out && capacity == BATCH && !(capacity%40));
        size_t n = size < capacity ? size : capacity;
        memcpy(out,data,n);
        CHECK(!snos_pack_bytes(p,names[4],out,n));
        size -= n;
        data += n;
    }
    CHECK(!snos_pack_bytes(p,names[4],NULL,0) && !snos_pack_end(p));
    return fd;
}

static void reject_window(const unsigned char *data) {
    unsigned char *out = NULL;
    size_t capacity = 0;
    CHECK(snos_pack_window(NULL,&out,&capacity) == CVM_OPERAND);
    enum { EARLY, NO_BUFFER, NO_SIZE, PARTIAL, TWICE, MISMATCH, ZERO, OVERRUN, CASES };
    for (unsigned test = 0; test < CASES; ++test) {
        int fd = snos_pack_fd();
        SnosPack *p = snos_pack_start(fd,0,1);
        CHECK(p);
        if (test != EARLY) metadata(p);
        if (test == PARTIAL) CHECK(!snos_pack_bytes(p,names[4],data,40));
        if (test >= TWICE) CHECK(!snos_pack_window(p,&out,&capacity));
        if (test == MISMATCH)
            CHECK(snos_pack_bytes(p,names[4],data,1) == CVM_OPERAND);
        else if (test == ZERO)
            CHECK(snos_pack_bytes(p,names[4],NULL,0) == CVM_OPERAND);
        else if (test == OVERRUN)
            CHECK(snos_pack_bytes(p,names[4],out,capacity+1) == CVM_LIMIT);
        else
            CHECK(snos_pack_window(p,test == NO_BUFFER ? NULL : &out,
                                   test == NO_SIZE ? NULL : &capacity) == CVM_OPERAND);
        CHECK(snos_pack_end(p) != CVM_OK && !close(fd));
    }
}

static unzFile open_zip(int fd) {
    char path[64];
    snprintf(path,sizeof path,"/proc/self/fd/%d",fd);
    unzFile z = unzOpen64(path);
    unz_global_info64 info;
    CHECK(z && unzGetGlobalInfo64(z,&info) == UNZ_OK);
    CHECK(info.number_entry == 5 && !info.size_comment);
    CHECK(unzGoToFirstFile(z) == UNZ_OK);
    return z;
}

/* The MiniZip reader uses zlib to inflate and recompute the CRC on close.
 * Require each complete member and exact EOF, including at batch ends. */
static void verify(int fd, const unsigned char *data, size_t size, int store) {
    unsigned char buf[16381];
    CHECK(snos_pack_seal(fd));
    CHECK(pwrite(fd,"x",1,0) == -1 && ftruncate(fd,0) == -1);
    unzFile z = open_zip(fd);
    for (unsigned i = 0; i < 5; ++i) {
        const unsigned char *src = i < 4 ? (const unsigned char *)json[i] : data;
        size_t n = i < 4 ? strlen(json[i]) : size;
        char name[48] = {0};
        unz_file_info64 info;
        CHECK(unzGetCurrentFileInfo64(z,&info,name,sizeof name,NULL,0,NULL,0) == UNZ_OK);
        CHECK(info.size_filename == strlen(names[i]) && !strcmp(name,names[i]));
        CHECK(info.uncompressed_size == n && info.compressed_size);
        CHECK(info.version_needed == 20 && !info.flag && !info.size_file_extra);
        CHECK(info.compression_method == (i < 4 || store ? 0 : Z_DEFLATED));
        CHECK(info.compression_method || info.compressed_size == n);
        CHECK(unzOpenCurrentFile(z) == UNZ_OK);
        while (n) {
            int got = unzReadCurrentFile(z,buf,sizeof buf);
            CHECK(got > 0 && (size_t)got <= n && !memcmp(src,buf,(size_t)got));
            src += got;
            n -= (size_t)got;
        }
        CHECK(unzReadCurrentFile(z,buf,sizeof buf) == 0);
        CHECK(unzCloseCurrentFile(z) == UNZ_OK);
        CHECK(unzGoToNextFile(z) == (i < 4 ? UNZ_OK : UNZ_END_OF_LIST_OF_FILE));
    }
    CHECK(unzClose(z) == UNZ_OK);
}

static void identical(int a, int b) {
    unsigned char x[16384], y[16384];
    for (off_t pos = 0;;) {
        ssize_t n = pread(a,x,sizeof x,pos);
        CHECK(n >= 0 && pread(b,y,sizeof y,pos) == n);
        if (!n) return;
        CHECK(!memcmp(x,y,(size_t)n));
        pos += n;
    }
}

static void exercise(const unsigned char *data) {
    static const size_t lengths[] = {
        1,39,40,41,16361,BATCH-1,BATCH,BATCH+1,2*BATCH-1,2*BATCH,2*BATCH+1,
        3*BATCH+97,6*BATCH-1,6*BATCH,6*BATCH+1,MAX_BYTES
    };
    for (size_t i = 0; i < sizeof lengths/sizeof lengths[0]; ++i) {
        size_t n = lengths[i];
        int serial = pack(data,n,0,1);
        int parallel = pack(data,n,0,i % 3 == 0 ? 0 : i % 3 == 1 ? 2 : 6);
        int stored = pack(data,n,1,0);
        verify(serial,data,n,0);
        verify(parallel,data,n,0);
        verify(stored,data,n,1);
        identical(serial,parallel);
        int slab = direct(data,n,0), fallback = direct(data,n,1);
        identical(serial,slab);
        identical(stored,fallback);
        CHECK(!close(slab) && !close(fallback));
        CHECK(!close(serial) && !close(parallel) && !close(stored));
    }
}

static void corrupt_crc(const unsigned char *data) {
    int fd = pack(data,40,1,0);
    /* Change a stored byte while leaving the two recorded CRCs intact. */
    CHECK(pwrite(fd,"!",1,30+strlen(names[0])) == 1);
    unzFile z = open_zip(fd);
    unsigned char bytes[64];
    CHECK(unzOpenCurrentFile(z) == UNZ_OK);
    CHECK(unzReadCurrentFile(z,bytes,sizeof bytes) == (int)strlen(json[0]));
    CHECK(unzCloseCurrentFile(z) == UNZ_CRCERROR);
    CHECK(unzClose(z) == UNZ_OK && !close(fd));
}

static void reject(const unsigned char *data) {
    int pipefd[2], fd = snos_pack_fd();
    CHECK(fd >= 0 && !pipe(pipefd));
    CHECK(!snos_pack_start(-1,0,1) && !snos_pack_start(fd,0,7));
    CHECK(!snos_pack_start(pipefd[1],1,0));
    int flags = fcntl(fd,F_GETFL);
    CHECK(flags >= 0 && !fcntl(fd,F_SETFL,flags|O_APPEND));
    CHECK(!snos_pack_start(fd,1,0) && !fcntl(fd,F_SETFL,flags));
    char path[64];
    snprintf(path,sizeof path,"/proc/self/fd/%d",fd);
    int ro = open(path,O_RDONLY);
    CHECK(ro >= 0 && !snos_pack_start(ro,0,1) && !close(ro));
    CHECK(!close(pipefd[0]) && !close(pipefd[1]));
    CHECK(write(fd,"x",1) == 1 && !snos_pack_start(fd,1,0) && !close(fd));
    CHECK(snos_pack_end(NULL) == CVM_OPERAND && !snos_pack_seal(-1));
    CHECK(snos_pack_bytes(NULL,names[0],data,1) == CVM_OPERAND);
    enum { BAD_NAME, NULL_INPUT, TOO_LONG, EMPTY, INTERRUPT, BAD_DRAIN,
           TRUNCATE, BAD_DIRECTORY, EXTRA, CASES };
    for (unsigned test = 0; test < CASES; ++test) {
        fd = snos_pack_fd();
        CHECK(fd >= 0);
        SnosPack *p = snos_pack_start(fd,0,3);
        CHECK(p);
        if (test >= EMPTY) metadata(p);
        /* Leave two queued chunks and a partial tail for abort checks. */
        if (test >= INTERRUPT)
            CHECK(snos_pack_bytes(p,names[4],data,2*BATCH+1) == CVM_OK);
        if (test >= BAD_DIRECTORY)
            CHECK(snos_pack_bytes(p,names[4],NULL,0) == CVM_OK);
        switch (test) {
        case BAD_NAME:
            CHECK(snos_pack_bytes(p,names[1],data,1) == CVM_OPERAND);
            break;
        case NULL_INPUT:
            CHECK(snos_pack_bytes(p,names[0],NULL,1) == CVM_OPERAND);
            break;
        case TOO_LONG:
            CHECK(snos_pack_bytes(p,names[0],data,SIZE_MAX) == CVM_LIMIT);
            break;
        case EMPTY:
            CHECK(snos_pack_bytes(p,names[4],NULL,0) == CVM_MISSING);
            break;
        case INTERRUPT:
            CHECK(snos_pack_bytes(p,names[0],data,1) == CVM_OPERAND);
            break;
        case BAD_DRAIN:
            CHECK(snos_pack_seal(fd));
            CHECK(snos_pack_bytes(p,names[4],NULL,0) == CVM_LIMIT);
            break;
        case TRUNCATE:
            break; /* End without a final memory.bin callback. */
        case BAD_DIRECTORY:
            CHECK(snos_pack_seal(fd));
            break;
        case EXTRA:
            CHECK(snos_pack_bytes(p,names[4],data,1) == CVM_OPERAND);
            break;
        }
        if (test != TRUNCATE && test != BAD_DIRECTORY)
            CHECK(snos_pack_bytes(p,names[4],data,1) == CVM_OPERAND);
        CHECK(snos_pack_end(p) != CVM_OK);
        CHECK(fcntl(fd,F_GETFD) >= 0 && !close(fd));
    }
}

int main(void) {
    unsigned char *data = malloc(MAX_BYTES);
    CHECK(data);
    uint32_t x = 0xbabb1e55u;
    for (size_t i = 0; i < MAX_BYTES; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        data[i] = (unsigned char)x;
    }
    reject(data);
    reject_window(data);
    corrupt_crc(data);
    exercise(data);
    for (size_t i = 0; i < MAX_BYTES; ++i) data[i] = (unsigned char)(i/BATCH);
    exercise(data);
    free(data);
    puts("SNOS ZIP32 boundaries, worker parity, CRC and abort checks passed");
    return 0;
}
