/* Native nonempty block preparation. Emit diagnostics only after all
 * execution, receipt, read and transition checks. No pointer serialization. */
#define _POSIX_C_SOURCE 200809L
#include "snapshot.h"
#include "index.h"
#include "bundle.h"
#include "access.h"
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

static const char usage[] =
    "usage: snos-prepare HEIGHT 0xBLOCK_HASH BATCH.json|mainnet PARENT.ndjson SHA256 [WORKERS] [--witness|--plan]\n"
    "       snos-prepare HEIGHT 0xBLOCK_HASH BATCH.json PARENT.ndjson SHA256 [WORKERS] --make-index\n"
    "       snos-prepare --bundle DEST HEIGHT 0xBLOCK_HASH BATCH.json PARENT.ndjson SHA256 [WORKERS]\n"
    "       snos-prepare --packed HEIGHT 0xBLOCK_HASH BATCH.json|mainnet BUNDLE DIRECTORY_SHA256 [WORKERS] [--witness|--plan]\n"
    "       --bundle creates a compressed file and prints its directory pin, --packed verifies fetched ranges\n"
    "       snos-prepare --indexed INDEX HEIGHT 0xBLOCK_HASH BATCH.json|mainnet PARENT.ndjson INDEX_SHA256 [WORKERS] [--witness|--plan]\n"
    "       --make-index writes binary index on stdout, --indexed pins the index instead of the full parent\n"
    "       snos-prepare [--packed|--indexed INDEX] --stream HEIGHT COUNT PARENT SHA256 [WORKERS] [--witness|--plan]\n"
    "       stream COUNT lines of 0xBLOCK_HASH, a space, and a single-line RPC batch on stdin\n"
    "       verify a nonempty SN_MAIN 0.14.4 block using a pinned chained parent snapshot\n"
    "       WORKERS defaults to 1 (max 6), --witness includes ordered calls, accesses and effects\n"
    "       --plan emits prefetch keys and deletion candidates for this block\n"
    "       SNOS_STATS=1 writes stage timings and peak resident KiB to stderr\n"
    "       emits checked JSON, not an OS PIE. Trust the RPC headers and pin class artifacts independently.\n";

/* Linux VmHWM excludes the fixture reader's memory inherited across exec. */
static long peak_kib(void) {
    FILE *f = fopen("/proc/self/status","r");
    long value = -1;
    if (f) {
        char line[128];
        while (fgets(line,sizeof line,f))
            if (sscanf(line,"VmHWM: %ld",&value) == 1) break;
        fclose(f);
    }
    return value;
}

static double ms(clockid_t id) {
    struct timespec t;
    if (clock_gettime(id,&t)) return 0;
    return t.tv_sec*1e3+t.tv_nsec*1e-6;
}

static unsigned bounded(const char *s, unsigned max) {
    if (!s || !*s || strspn(s,"0123456789") != strlen(s)) return 0;
    errno = 0;
    unsigned long x = strtoul(s,NULL,10);
    return !errno && x <= max ? (unsigned)x : 0;
}

static int pin(const char *s, unsigned char digest[32]) {
    const char *digits = "0123456789abcdef";
    if (strlen(s) != 64) return 0;
    for (size_t i = 0; i < 32; ++i) {
        const char *a = strchr(digits,s[2*i]), *b = strchr(digits,s[2*i+1]);
        if (!a || !b) return 0;
        digest[i] = (unsigned char)((a-digits)*16+(b-digits));
    }
    return 1;
}

/* Keep a private copy through digest verification and import, so a file
 * edit cannot change a class between the two. Release before execution. */
static int load(const char *path, size_t max, char **bytes, size_t *size) {
    int fd = open(path,O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    struct stat st;
    int ok = !fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size > 0 &&
             (uintmax_t)st.st_size <= max;
    if (ok) {
        *size = (size_t)st.st_size;
        *bytes = malloc(*size);
        ok = *bytes != NULL;
        for (size_t i = 0; ok && i < *size;) {
            ssize_t n = read(fd,*bytes+i,*size-i);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) ok = 0;
            else i += (size_t)n;
        }
    }
    return !close(fd) && ok;
}

static int read_at(void *ctx, size_t offset, unsigned char *dst, size_t length) {
    int fd = *(int *)ctx;
    while (length) {
        ssize_t n = pread(fd,dst,length,(off_t)offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        offset += (size_t)n;
        dst += n;
        length -= (size_t)n;
    }
    return 1;
}

static void word(Felt f) {
    char s[FELT_HEX_SIZE];
    felt_hex(s,&f);
    printf("\"%s\"",s);
}

static void words(const Felt *a, size_t n) {
    putchar('[');
    for (size_t i = 0; i < n; ++i) {
        if (i) putchar(',');
        word(a[i]);
    }
    putchar(']');
}

static void transaction(const BfReceipt *r, const BfWitness *w) {
    printf("{\"hash\":"); word(r->hash);
    printf(",\"fee\":"); word(r->bill.fee);
    printf(",\"reverted\":%s,\"steps\":%zu,\"syscalls\":%zu,\"calls\":[",
           r->status == BF_REVERTED ? "true" : "false",r->steps,r->syscalls);
    for (size_t i = 0; i < r->ncalls; ++i) {
        const BfCall *v = r->calls+i;
        printf("%s{\"parent\":",i ? "," : "");
        if (v->parent == BF_ROOT) printf("null"); else printf("%zu",v->parent);
        printf(",\"phase\":%d,\"kind\":%lu,\"gas\":\"%lu\",\"gas_left\":\"%lu\","
               "\"failed\":%d,\"delegate\":%d,\"sierra\":%d,\"steps\":%zu,\"caller\":",
               v->phase,v->kind,v->gas,v->gas_left,v->failed,v->delegate,v->sierra,v->steps);
        word(v->caller);
        printf(",\"contract\":"); word(v->contract);
        printf(",\"selector\":"); word(v->selector);
        printf(",\"class_hash\":"); word(v->class_hash);
        printf(",\"calldata\":"); words(w->calldata[i].args,w->calldata[i].count);
        printf(",\"result\":"); words(v->result,v->count);
        putchar('}');
    }
    printf("],\"accesses\":[");
    for (size_t i = 0; i < w->naccesses; ++i) {
        const CvmAccess *v = w->accesses+i;
        printf("%s{\"call\":%zu,\"kind\":%lu,\"undone\":%d,\"apply\":%d,\"contract\":",
               i ? "," : "",v->call,v->kind,v->undone,v->apply);
        word(v->contract);
        printf(",\"key\":"); word(v->key);
        printf(",\"value\":"); word(v->value);
        putchar('}');
    }
    printf("],\"events\":[");
    for (size_t i = 0; i < r->nevents; ++i) {
        const BfEvent *e = r->events+i;
        printf("%s{\"call\":%zu,\"contract\":",i ? "," : "",e->call);
        word(e->contract);
        printf(",\"keys\":"); words(e->keys,e->nkeys);
        printf(",\"data\":"); words(e->data,e->ndata);
        putchar('}');
    }
    printf("],\"messages\":[");
    for (size_t i = 0; i < r->nmessages; ++i) {
        const BfMessage *m = r->messages+i;
        printf("%s{\"call\":%zu,\"from\":",i ? "," : "",m->call); word(m->from);
        printf(",\"to\":"); word(m->to);
        printf(",\"payload\":"); words(m->payload,m->count);
        putchar('}');
    }
    printf("]}");
}

static void prefetch(const SnosAccessPlan *p) {
    printf(",\"plan\":{\"classes\":");
    words(p->classes,p->nclasses);
    printf(",\"accounts\":[");
    for (size_t i = 0; i < p->count; ++i) {
        const SnosAccess *a = p->accounts+i;
        if (i) putchar(',');
        putchar('[');
        word(a->address);
        putchar(',');
        words(a->keys,a->count);
        putchar(',');
        words(a->deletions,a->ndeleted);
        putchar(']');
    }
    printf("]}");
}

static int emit(const SnosPending *p, int details, int plan) {
    const SnosCapture *c = &p->job.capture;
    size_t calls = 0, accesses = 0;
    if (!c->witnesses) return 0;
    for (size_t i = 0; i < c->count; ++i) {
        if (c->witnesses[i].ncalls != c->transactions[i].receipt.ncalls) return 0;
        calls += c->witnesses[i].ncalls;
        accesses += c->witnesses[i].naccesses;
    }
    SnosAccessPlan *keys = NULL;
    if (plan && snos_access_plan(c,&keys)) return 0;
    printf("{\"format\":\"snos-capture-v1\",\"height\":%u,\"block_hash\":",p->input.height);
    word(p->input.block_hash);
    printf(",\"parent_hash\":"); word(p->input.parent_hash);
    printf(",\"old_root\":"); word(p->input.old_root);
    printf(",\"new_root\":"); word(p->input.new_root);
    printf(",\"transactions\":%zu,\"calls\":%zu,\"accesses\":%zu,\"reads\":%zu,\"writes\":%zu",
           c->count,calls,accesses,c->nos,c->nwrites);
    if (keys) { prefetch(keys); snos_access_free(keys); }
    if (details) {
        printf(",\"receipts\":[");
        for (size_t i = 0; i < c->count; ++i) {
            if (i) putchar(',');
            transaction(&c->transactions[i].receipt,c->witnesses+i);
        }
        printf("],\"os_reads\":[");
        for (size_t i = 0; i < c->nos; ++i) {
            const SnosRead *r = c->os_reads+i;
            printf("%s{\"space\":%d,\"address\":",i ? "," : "",r->space);
            word(r->address);
            printf(",\"key\":"); word(r->key);
            printf(",\"value\":"); word(r->value);
            putchar('}');
        }
        printf("],\"journal\":[");
        for (size_t i = 0; i < c->nwrites; ++i) {
            const SnosWrite *w = c->writes+i;
            printf("%s{\"space\":%d,\"address\":",i ? "," : "",w->space);
            word(w->address);
            printf(",\"key\":"); word(w->key);
            printf(",\"before\":"); word(w->before);
            printf(",\"after\":"); word(w->after);
            printf(",\"compressed_address\":"); word(w->compressed_address);
            printf(",\"compressed_key\":"); word(w->compressed_key);
            putchar('}');
        }
        putchar(']');
    }
    puts(",\"verified\":true,\"pie\":false}");
    return !fflush(stdout) && !ferror(stdout);
}

static int parse_hash(const char *s, Felt *hash) {
    return !strncmp(s,"0x",2) && strlen(s) <= 66 && felt_parse(hash,s);
}

/* A bounded line, including a maximal pin, delimiter, LF and terminator.
 * No getline growth, path interpretation, or implicit network access.
 * An embedded NUL hides the required newline and fails the whole record. */
enum { RECORD_CAP = 66+1+SNOS_INPUT_MAX+2 };
static const char *record(char *row, unsigned h, Felt *hash, SnosInput *input) {
    if (!fgets(row,RECORD_CAP,stdin)) return "missing stream record";
    char *end = strchr(row,'\n');
    if (!end) return "oversized, binary or unterminated stream record";
    char *sep = strchr(row,' ');
    if (!sep) return "missing stream pin";
    *sep++ = '\0';
    if (!parse_hash(row,hash)) return "invalid stream pin";
    return snos_input_parse(input,h,hash,sep,(size_t)(end-sep));
}

static void timing(const SnosReport *r, size_t bytes, double start, double cpu, double batch,
                   double read, double opened, double prepared, size_t index_size, SnosIndexStats stats) {
    double end = ms(CLOCK_MONOTONIC);
    fprintf(stderr,"{\"batch_ms\":%.3f,\"parent_read_ms\":%.3f,\"open_ms\":%.3f,"
            "\"prepare_ms\":%.3f,\"emit_ms\":%.3f,\"elapsed_ms\":%.3f,\"cpu_ms\":%.3f,"
            "\"parent_bytes\":%zu,\"decode_bytes\":%zu,\"capture_bytes\":%zu,\"peak_kib\":%ld,"
            "\"index_bytes\":%zu,\"range_reads\":%zu,\"indexed_classes\":%zu,\"indexed_accounts\":%zu}\n",
            batch-start,read-batch,opened-read,prepared-opened,end-prepared,end-start,
            ms(CLOCK_PROCESS_CPUTIME_ID)-cpu,bytes,r->decoded_bytes,r->capture_bytes,peak_kib(),
            index_size,stats.records,stats.classes,stats.accounts);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1],"--help")) { fputs(usage,stdout); return 0; }
    const char *index_path = NULL, *destination = NULL;
    int packed = argc >= 2 && !strcmp(argv[1],"--packed");
    if (packed) { --argc; ++argv; }
    else if (argc >= 3 && !strcmp(argv[1],"--bundle")) {
        destination = argv[2];
        argc -= 2;
        argv += 2;
    } else if (argc >= 3 && !strcmp(argv[1],"--indexed")) {
        index_path = argv[2];
        argc -= 2;
        argv += 2;
    }
    int demand = packed || index_path;
    int build = argc > 1 && !strcmp(argv[argc-1],"--make-index");
    int details = argc > 1 && !strcmp(argv[argc-1],"--witness");
    int plan = argc > 1 && !strcmp(argv[argc-1],"--plan");
    argc -= details || plan || build;
    unsigned workers = argc == 7 ? bounded(argv[6],6) : 1;
    int stream = argc >= 2 && !strcmp(argv[1],"--stream");
    unsigned h = argc >= 3 ? bounded(argv[1+stream],UINT32_MAX-1) : 0;
    unsigned count = stream && argc >= 4 ? bounded(argv[3],UINT32_MAX-h) : 1;
    Felt hash;
    unsigned char digest[32];
    if ((argc != 6 && argc != 7) || (demand && build) ||
        (destination && (build || plan || details)) ||
        ((destination || build) && (stream || !strcmp(argv[3],"mainnet"))) || !workers || h < 10 || !count ||
        (!stream && !parse_hash(argv[2],&hash)) || !pin(argv[5],digest)) {
        fputs(usage,stderr);
        return 2;
    }

    const char *stats = getenv("SNOS_STATS");
    double start = ms(CLOCK_MONOTONIC), cpu = ms(CLOCK_PROCESS_CPUTIME_ID);
    int network = !stream && !strcmp(argv[3],"mainnet");
    if (network && curl_global_init(CURL_GLOBAL_DEFAULT)) return 1;
    char *buf = NULL, *row = NULL;
    size_t n = 0, line = 0, index_size = 0;
    SnosIndexStats ranges = {0};
    int parent_fd = -1;
    unsigned char *created = NULL;
    SnosBundle *bundle = NULL;
    SnosIndex *reader = NULL;
    SnosInput input = {0};
    CvmEngine *engine = NULL;
    SnosSnapshot *snapshot = NULL;
    SnosChain *chain = NULL;
    BfSession *session = NULL;
    SnosReport report = {0};
    SnosWorkspace space = {.decode_size=8UL<<20,.capture_size=64UL<<20};
    Felt recent[10];
    const char *why = "cannot allocate stream reader";
    if (stream && !(row = malloc(RECORD_CAP))) goto done;
    for (unsigned i = 0; i < count; ++i, ++h) {
        if (i) {
            start = ms(CLOCK_MONOTONIC);
            cpu = ms(CLOCK_PROCESS_CPUTIME_ID);
            report = (SnosReport){0};
        }
        if (stream) {
            why = record(row,h,&hash,&input);
        } else {
            if (network) {
                why = snos_input_fetch(h,&buf,&n);
                if (why) goto done;
            } else if (!load(argv[3],SNOS_INPUT_MAX,&buf,&n)) {
                why = "cannot read RPC batch";
                goto done;
            }
            why = snos_input_parse(&input,h,&hash,buf,n);
            free(buf);
            buf = NULL;
        }
        if (why) goto done;
        if (!input.count) { why = "empty block, use snos-execute"; goto done; }
        if (i >= 10 && memcmp(recent[i%10].limb,input.historical_hash.limb,sizeof hash.limb)) {
            why = "history differs from committed stream";
            goto done;
        }
        double batch = ms(CLOCK_MONOTONIC), read = batch, opened = batch;
        if (!i) {
            if (demand) {
                why = "cannot read parent index";
                if (index_path && !load(index_path,SNOS_INDEX_MAX,&buf,&index_size)) goto done;
                why = "cannot open indexed parent";
                parent_fd = open(argv[4],O_RDONLY|O_NONBLOCK|O_CLOEXEC);
                struct stat st;
                if (parent_fd < 0 || fstat(parent_fd,&st) || !S_ISREG(st.st_mode) ||
                    st.st_size <= 0 || (uintmax_t)st.st_size > (1UL<<30)+(packed ? 8UL<<20 : 0)) goto done;
                n = (size_t)st.st_size;
            } else {
                why = "cannot read pinned parent";
                if (!load(argv[4],1UL<<30,&buf,&n)) goto done;
            }
            read = ms(CLOCK_MONOTONIC);
            why = "engine initialization failed";
            if (cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine)) goto done;
            if (destination) {
                unsigned char token[32];
                why = snos_bundle_save(engine,&input,buf,n,digest,workers,destination,token,&line);
                if (why) goto done;
                for (size_t j = 0; j < sizeof token; ++j) printf("%02x",(unsigned)token[j]);
                putchar('\n');
                if (fflush(stdout) || ferror(stdout)) why = "cannot write bundle pin";
                goto done;
            }
            if (build) {
                why = snos_index_build(engine,&input,buf,n,digest,workers,&created,&index_size,&line);
                if (why) goto done;
                if (fwrite(created,1,index_size,stdout) != index_size || fflush(stdout) || ferror(stdout))
                    why = "cannot write index";
                goto done;
            }
            if (packed) {
                why = snos_bundle_open(engine,&input,n,digest,read_at,&parent_fd,workers,&bundle);
                if (why) goto done;
            }
            if (stream && demand) {
                SnosIndexStats first = {0};
                if (!packed) {
                    why = snos_index_open(engine,&input,(unsigned char *)buf,index_size,digest,
                                          read_at,&parent_fd,workers,&reader,&first);
                    if (why) goto done;
                }
                why = snos_index_snapshot(packed ? snos_bundle_index(bundle) : reader,
                                          &input,&snapshot,&ranges,&line);
                if (why) goto done;
                ranges.records += packed ? 4 : first.records;
                size_t transferred = packed ? snos_bundle_bytes(bundle) : first.bytes+ranges.bytes;
                if (transferred != n) { why = "inconsistent stream parent size"; goto done; }
                snos_bundle_free(bundle);
                snos_index_free(reader);
                bundle = NULL;
                reader = NULL;
                close(parent_fd);
                parent_fd = -1;
            } else if (!demand) {
                why = snos_snapshot_open(engine,&input,buf,n,digest,workers,&snapshot,&line);
                if (why) goto done;
            }
            if (snapshot) {
                free(buf);
                buf = NULL;
                chain = snos_chain_new(snos_snapshot_registry(snapshot),&input);
                if (!chain) { why = "cannot allocate chain"; goto done; }
                snos_chain_set_witness(chain,1);
            }
            opened = ms(CLOCK_MONOTONIC);
            why = "cannot allocate session or workspace";
            session = bf_session_create(engine);
            space.decode = malloc(space.decode_size);
            space.capture = malloc(space.capture_size);
            if (!session || !space.decode || !space.capture) goto done;
        }
        SnosPending single = {0};
        if (demand && !stream) single.input = input;
        if (chain) why = snos_chain_stage(chain,&input,&space,session,workers,&report);
        else if (packed) {
            why = snos_index_run(snos_bundle_index(bundle),session,&input,&space,&single.job,&report,&ranges);
            n = snos_bundle_bytes(bundle);
            ranges.records += 4; /* Two directory reads plus header and class proof. */
        } else if (index_path) {
            why = snos_index_prepare(engine,session,&input,&space,(unsigned char *)buf,index_size,
                                     digest,read_at,&parent_fd,workers,&single.job,&report,&ranges);
            n = ranges.bytes;
        }
        if (why) goto done;
        double prepared = ms(CLOCK_MONOTONIC);
        if (!emit(chain ? snos_chain_pending(chain) : &single,details,plan))
            why = "cannot write capture";
        else if (chain && snos_chain_commit(chain,&hash)) why = "cannot acknowledge prepared block";
        if (why) goto done;
        recent[i%10] = hash;
        if (i) { ranges = (SnosIndexStats){0}; index_size = 0; }
        if (stats && !strcmp(stats,"1"))
            timing(&report,i ? 0 : n,start,cpu,batch,read,opened,prepared,index_size,ranges);
        snos_input_close(&input);
    }
done:
    if (why) {
        fprintf(stderr,"snos-prepare: height=%u %s",h,why);
        if (line) fprintf(stderr," parent_line=%zu",line);
        if (report.host || report.decoded_bytes)
            fprintf(stderr," tx=%zu host=%d engine=%d",report.tx_index,report.host,report.error.execution);
        fputc('\n',stderr);
    }
    snos_bundle_free(bundle);
    snos_chain_free(chain);
    if (session) bf_session_destroy(session);
    free(space.decode);
    free(space.capture);
    snos_snapshot_free(snapshot);
    if (engine) cvm_engine_destroy(engine);
    snos_input_close(&input);
    free(buf);
    free(row);
    free(created);
    if (parent_fd >= 0) close(parent_fd);
    if (network) curl_global_cleanup();
    return why != NULL;
}
