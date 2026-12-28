/* SHA-256 pinned archive test only. One JSON line per class or account.
 * With --live, replace the archived block by the full SN_MAIN RPC batch
 * while keeping the independently verified class and account openings. */
#define _POSIX_C_SOURCE 200809L
#include "loader.h"
#include <errno.h>
#include <unistd.h>
#include "access.h"
#include <openssl/evp.h>
#include <curl/curl.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"test_mainnet:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
typedef struct json_object Json;
static Json *get(Json *obj, const char *key) {
    Json *v = json_object_object_get(obj,key);
    CHECK(v);
    return v;
}
static Felt word(Json *j) {
    Felt f;
    CHECK(json_object_is_type(j,json_type_string) && felt_parse(&f,json_object_get_string(j)));
    return f;
}
static int equal(Felt a, Felt b) { return !memcmp(&a,&b,sizeof a); }

static Json *parse_row(const char *text, size_t n) {
    CHECK(n && n <= SNOS_INPUT_MAX);
    struct json_tokener *t = json_tokener_new_ex(128);
    CHECK(t);
    json_tokener_set_flags(t,JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    Json *r = json_tokener_parse_ex(t,text,(int)n);
    CHECK(json_object_is_type(r,json_type_object) && json_tokener_get_parse_end(t) == (size_t)n);
    json_tokener_free(t);
    return r;
}
static Json *row(void) {
    char *text = NULL;
    size_t cap = 0;
    ssize_t n = getline(&text,&cap,stdin);
    if (n < 0 && feof(stdin)) { free(text); return NULL; }
    CHECK(n > 0 && n <= SNOS_INPUT_MAX);
    Json *r = parse_row(text,(size_t)n);
    free(text);
    return r;
}

/* The pinned archive adapter writes a seekable TemporaryFile. Only
 * retain byte offsets, not an array of all source texts or parse trees. */
typedef struct { off_t offset[SNOS_MAX_KEYS+1]; Felt first; } Sources;

static const char *read_class(void *ctx, size_t index, SnosClassSource *out) {
    Sources *s = ctx;
    off_t start = s->offset[index];
    size_t size = (size_t)(s->offset[index+1]-start);
    char *buf = malloc(size);
    if (!buf) return "class text allocation";
    for (size_t i = 0; i < size;) {
        ssize_t got = pread(STDIN_FILENO,buf+i,size-i,start+(off_t)i);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { free(buf); return "short class record"; }
        i += (size_t)got;
    }
    Json *j = parse_row(buf,size);
    free(buf);
    out->hash = word(get(j,"hash"));
    if (!index) s->first = out->hash;
    out->sierra_gas = json_object_get_int(get(j,"sierra"));
    out->casm = json_object_get(get(j,"casm"));
    json_object_put(j);
    return NULL;
}

static SnosRegistry *load_classes(const CvmEngine *engine, int classes,
                                  size_t workers, Felt *first_key) {
    SnosRegistry *r = NULL;
    Sources src = {0};
    src.offset[0] = ftello(stdin);
    if (workers > 1) {
        CHECK(src.offset[0] >= 0);
        char *line = NULL;
        size_t cap = 0;
        for (int i = 0; i < classes; ++i) {
            ssize_t n = getline(&line,&cap,stdin);
            CHECK(n > 0 && n <= SNOS_INPUT_MAX);
            src.offset[i+1] = src.offset[i]+n;
        }
        free(line);
        size_t bad;
        const char *err = snos_registry_load(engine,BF_CHAINED_OS,(size_t)classes,workers,
                                              read_class,&src,&r,&bad);
        if (err) fprintf(stderr,"class %zu: %s\n",bad,err);
        CHECK(!err && r && bad == SIZE_MAX);
        *first_key = src.first;
    } else {
        r = snos_registry_new(engine,BF_CHAINED_OS);
        CHECK(r);
        for (int i = 0; i < classes; ++i) {
            Json *j = row();
            Felt h = word(get(j,"hash"));
            if (!i) *first_key = h;
            int gas = json_object_get_int(get(j,"sierra"));
            const char *why = snos_registry_add(r,&h,get(j,"casm"),gas);
            if (why) fprintf(stderr,"class %d: %s\n",i,why);
            CHECK(!why && snos_registry_add(r,&h,get(j,"casm"),gas));
            json_object_put(j);
        }
    }
    CHECK(!snos_registry_clone(r));
    return r;
}

static double ms(void) {
    struct timespec t;
    CHECK(!clock_gettime(CLOCK_MONOTONIC,&t));
    return 1e3*t.tv_sec+1e-6*t.tv_nsec;
}

/* ru_maxrss can include the fixture reader before exec. */
static long peak_kib(void) {
    FILE *fp = fopen("/proc/self/status","r");
    long value = -1;
    char line[256];
    if (fp) {
        while (fgets(line,sizeof line,fp))
            if (sscanf(line,"VmHWM: %ld",&value) == 1) break;
        fclose(fp);
    }
    return value;
}

static void print_word(Felt f) {
    char s[FELT_HEX_SIZE];
    felt_hex(s,&f);
    printf("\"%s\"",s);
}
static void print_words(const Felt *values, size_t n) {
    putchar('[');
    for (size_t i = 0; i < n; ++i) {
        if (i) putchar(',');
        print_word(values[i]);
    }
    putchar(']');
}
static void output_keys(const SnosCapture *c) {
    SnosAccessPlan *p = NULL;
    CHECK(!snos_access_plan(c,&p));
    printf("plan {\"classes\":");
    print_words(p->classes,p->nclasses);
    printf(",\"accounts\":[");
    for (size_t i = 0; i < p->count; ++i) {
        const SnosAccess *a = p->accounts+i;
        if (i) putchar(',');
        printf("[");
        print_word(a->address);
        printf(",");
        print_words(a->keys,a->count);
        printf(",");
        print_words(a->deletions,a->ndeleted);
        printf("]");
    }
    puts("]}");
    snos_access_free(p);
}

static void execute(SnosInput *s, SnosRegistry *registry, BfSession *session,
                    SnosWorkspace *w, size_t workers) {
    SnosPrepared job;
    SnosReport stats;
    SnosState state;
    CHECK(!snos_registry_state(registry,session,workers,&state));
    state.keep_raw_reads = 1;
    const size_t rounds = 5;
    for (size_t i = 0; i < rounds; ++i) {
        double start = ms();
        const char *why = snos_prepare(s,w,&state,&job,&stats);
        double end = ms();
        if (why) fprintf(stderr,"%s at tx=%zu host=%d engine=%d\n",why,
                         stats.tx_index,stats.host,stats.error.execution);
        CHECK(!why);
        SnosCapture *c = &job.capture;
        CHECK(c->count == 4 && c->nwrites == 26 && c->nos && c->nraw);
        if (i == 0 && workers == 1) output_keys(c);
        printf("height=%u workers=%zu sample=%zu txs=%zu raw=%zu reads=%zu writes=%zu "
               "decode_bytes=%zu capture_bytes=%zu prepare_ms=%.3f\n",
               s->height,workers,i,c->count,c->nraw,c->nos,c->nwrites,
               stats.decoded_bytes,stats.capture_bytes,end-start);
    }
    /* A valid journal and complete parent still cannot certify a changed root. */
    SnosInput bad = *s;
    bad.new_root.limb[0] ^= 1;
    CHECK(snos_prepare(&bad,w,&state,&job,&stats));
    CHECK(!job.capture.transactions && !job.decoded.request.block);
}

static SnosInput archived(Json *header, uint32_t height) {
    Json *b = get(header,"block"), *u = get(header,"update");
    SnosInput s = {.height=height,.batch=header,.block=b,
        .transactions=get(b,"transactions"),.state_diff=get(u,"state_diff"),
        .historical_hash=word(get(header,"historical_hash")),.block_hash=word(get(b,"block_hash")),
        .parent_hash=word(get(b,"parent_hash")),.old_root=word(get(u,"old_root")),
        .new_root=word(get(b,"new_root"))};
    s.count = json_object_array_length(s.transactions);
    CHECK(json_object_get_int64(get(b,"block_number")) == height &&
          json_object_get_int64(get(b,"transaction_count")) == (int64_t)s.count &&
          equal(s.block_hash,word(get(u,"block_hash"))) &&
          equal(s.new_root,word(get(u,"new_root"))));
    return s;
}

/* Parity fingerprint of ordered hint inputs. Feed explicit fields, never
 * pointers, struct padding or arena addresses. Test only, on the same ABI. */
static void fingerprint(EVP_MD_CTX *ctx, const SnosCapture *c) {
#define FIELD(x) CHECK(EVP_DigestUpdate(ctx,&(x),sizeof(x)))
    FIELD(c->count);
    for (size_t i = 0; i < c->count; ++i) {
        const BfReceipt *r = &c->transactions[i].receipt;
        FIELD(r->hash); FIELD(r->status); FIELD(r->bill.fee);
        FIELD(r->steps); FIELD(r->syscalls); FIELD(r->ncalls);
        for (size_t j = 0; j < r->ncalls; ++j) {
            const BfCall *v = r->calls+j;
            FIELD(v->caller); FIELD(v->contract); FIELD(v->selector); FIELD(v->class_hash);
            FIELD(v->kind); FIELD(v->gas); FIELD(v->gas_left); FIELD(v->parent);
            FIELD(v->steps); FIELD(v->count); FIELD(v->phase); FIELD(v->failed);
            FIELD(v->delegate); FIELD(v->sierra);
            for (size_t k = 0; k < v->count; ++k) FIELD(v->result[k]);
        }
    }
    FIELD(c->nos);
    for (size_t i = 0; i < c->nos; ++i) {
        const SnosRead *r = c->os_reads+i;
        FIELD(r->space); FIELD(r->address); FIELD(r->key); FIELD(r->value);
    }
    FIELD(c->nwrites);
    for (size_t i = 0; i < c->nwrites; ++i) {
        const SnosWrite *w = c->writes+i;
        FIELD(w->space); FIELD(w->address); FIELD(w->key); FIELD(w->before); FIELD(w->after);
        FIELD(w->compressed_address); FIELD(w->compressed_key);
    }
#undef FIELD
}

/* Independent RPC trace comparison. Use only the exposed call frames.
 * The RPC elides execution calls for paid reverts. The agreement check
 * above still covers those receipts, and the loop below their witnesses. */
static void u64(EVP_MD_CTX *ctx, uint64_t value) {
    unsigned char bytes[8];
    for (unsigned i = 0; i < 8; ++i) bytes[i] = (unsigned char)(value >> (8*i));
    CHECK(EVP_DigestUpdate(ctx,bytes,sizeof bytes));
}

static void felt(EVP_MD_CTX *ctx, const Felt *value) {
    for (unsigned i = 0; i < 4; ++i) u64(ctx,value->limb[i]);
}

typedef struct { size_t visible, calls, accesses, words, undone; } Coverage;

static void check_frames(EVP_MD_CTX *trace, EVP_MD_CTX *digest, const SnosCapture *c,
                         Coverage *counts) {
    CHECK(c->witnesses);
    for (size_t i = 0; i < c->count; ++i) {
        const BfReceipt *r = &c->transactions[i].receipt;
        const BfWitness *w = c->witnesses+i;
        CHECK(w->ncalls == r->ncalls);
        felt(trace,&r->hash);
        counts->calls += w->ncalls;
        counts->accesses += w->naccesses;
        for (size_t k = 0; k < w->ncalls; ++k) {
            const BfCall *v = r->calls+k;
            const BfCalldata *d = w->calldata+k;
            counts->words += d->count;
            u64(digest,d->count);
            for (size_t j = 0; j < d->count; ++j) felt(digest,d->args+j);
            if (r->status == BF_REVERTED && v->phase == BF_EXECUTE) continue;
            size_t depth = 0;
            for (size_t p = k; r->calls[p].parent != BF_ROOT; p = r->calls[p].parent) {
                CHECK(r->calls[p].parent < p);
                ++depth;
            }
            ++counts->visible;
            u64(trace,v->phase); u64(trace,depth); u64(trace,v->kind); u64(trace,v->delegate);
            felt(trace,&v->caller); felt(trace,&v->contract);
            felt(trace,&v->selector); felt(trace,&v->class_hash);
            u64(trace,d->count);
            for (size_t j = 0; j < d->count; ++j) felt(trace,d->args+j);
            u64(trace,v->count);
            for (size_t j = 0; j < v->count; ++j) felt(trace,v->result+j);
        }
        u64(digest,w->naccesses);
        for (size_t j = 0; j < w->naccesses; ++j) {
            const CvmAccess *a = w->accesses+j;
            CHECK(a->call < w->ncalls);
            counts->undone += a->undone != 0;
            if (r->status == BF_REVERTED && r->calls[a->call].phase == BF_EXECUTE)
                CHECK(a->undone && !a->apply);
            u64(digest,a->call); u64(digest,a->kind);
            felt(digest,&a->contract); felt(digest,&a->key); felt(digest,&a->value);
            u64(digest,a->undone); u64(digest,a->apply);
        }
    }
}

/* Record both fingerprints before reusing the workspace on another branch. */
static void checkpoint_digest(const SnosCapture *c, unsigned char out[64]) {
    Coverage counts = {0};
    EVP_MD_CTX *trace = EVP_MD_CTX_new(), *digest = EVP_MD_CTX_new();
    CHECK(trace && digest && EVP_DigestInit_ex(trace,EVP_sha256(),NULL) &&
          EVP_DigestInit_ex(digest,EVP_sha256(),NULL));
    fingerprint(digest,c);
    check_frames(trace,digest,c,&counts);
    CHECK(EVP_DigestFinal_ex(digest,out,NULL) && EVP_DigestFinal_ex(trace,out+32,NULL));
    EVP_MD_CTX_free(trace);
    EVP_MD_CTX_free(digest);
}

static const char stopped[] = "stop after authenticated execution";
static const char *stop_before_os(void *ctx, const SnosInput *s, const SnosDecoded *d,
                                  const SnosCapture *c, SnosPlan *p, SnosHints *h) {
    (void)ctx; (void)p; (void)h;
    CHECK(c->nwrites && c->count == s->count && d->request.count == s->count);
    return stopped;
}
static const char *unreachable(void *ctx, const SnosRun *r) {
    (void)ctx; (void)r;
    CHECK(0);
    return stopped;
}

#define REQUIRE CHECK
#include "test_walk.h"
#undef REQUIRE

typedef struct {
    size_t contracts, slots, classes;
    CvmPedersenTable *table;
} Paths;

static void audit_paths(Paths *paths, const SnosPending *p) {
    SnosAccessPlan *plan = NULL;
    const SnosCapture *c = &p->job.capture;
    CHECK(!snos_access_plan(c,&plan));
    const SnosParent *snapshots[] = {p->before,p->after};
    for (unsigned side = 0; side < 2; ++side) {
        const SnosParent *parent = snapshots[side];
        Felt contracts, classes;
        CHECK(snos_parent_roots(parent,&contracts,&classes) &&
              equal(classes,*snos_class_root(p->classes)));
        for (size_t i = 0; i < plan->count; ++i) {
            const SnosAccess *row = plan->accounts+i;
            const SnosAccount *a = snos_parent_get(parent,&row->address);
            CHECK(a && snos_leaf(a) && snos_leaf_hash(a));
            Felt leaf = walk(parent,NULL,NULL,contracts,row->address,paths->table);
            CHECK(equal(leaf,*snos_leaf_hash(a)));
            ++paths->contracts;
            for (size_t k = 0; k < row->count; ++k) {
                Felt value;
                CHECK(snos_storage(a,row->keys+k,&value));
                CHECK(equal(value,walk(NULL,a,NULL,snos_leaf(a)->storage_root,
                                       row->keys[k],paths->table)));
                ++paths->slots;
            }
        }
    }
    Felt tag;
    CHECK(felt_parse(&tag,"0x434f4e54524143545f434c4153535f4c4541465f5630"));
    for (size_t i = 0; i < c->nos; ++i) {
        const SnosRead *r = c->os_reads+i;
        if (r->space == BF_COMPILED_HASH) {
            Felt v[3] = {tag,r->value,{{2}}};
            CHECK(cvm_poseidon(v,v));
            CHECK(equal(v[0],walk(NULL,NULL,p->classes,*snos_class_root(p->classes),
                                  r->address,NULL)));
            ++paths->classes;
        }
    }
    snos_access_free(plan);
}

static void consecutive(SnosInput *s, SnosRegistry *r, BfSession *session,
                        SnosWorkspace *w, size_t workers, int witness) {
    SnosChain *chain = snos_chain_new(r,s);
    CHECK(chain);
    snos_chain_set_witness(chain,witness);
    EVP_MD_CTX *trace = EVP_MD_CTX_new();
    CHECK(trace && EVP_DigestInit_ex(trace,EVP_sha256(),NULL));
    Coverage counts = {0};
    Paths paths = {0};
    if (witness && getenv("SNOS_CHECK_PATHS")) {
        paths.table = cvm_pedersen_table_new();
        CHECK(paths.table && !snos_chain_fork(NULL));
        SnosChain *first = snos_chain_fork(chain);
        CHECK(first);
        snos_chain_free(chain);
        chain = first;
    }
    size_t txs = 0, reads = 0, writes = 0, reverts = 0, deploys = 0, peak_capture = 0;
    EVP_MD_CTX *digest = EVP_MD_CTX_new();
    CHECK(digest && EVP_DigestInit_ex(digest,EVP_sha256(),NULL));
    double total = 0;
    Felt past[10];
    for (uint32_t i = 0; i < 100; ++i) {
        SnosInput current = i ? archived(row(),s->height+i) : *s;
        if (i >= 10) CHECK(equal(current.historical_hash,past[i%10]));
        past[i%10] = current.block_hash;
        SnosPrepared job;
        SnosReport stats;
        if (i == 0 || i == 10) {
            SnosRun *run = NULL;
            SnosProvider stop = {NULL,stop_before_os,unreachable};
            CHECK(snos_chain_block(chain,&current,w,session,workers,&stop,&run,&stats) == stopped);
            CHECK(!run && !snos_chain_pending(chain));
            CHECK(!snos_chain_stage(chain,&current,w,session,workers,&stats));
            const SnosPending *pending = snos_chain_pending(chain);
            CHECK(pending && snos_parent_matches(pending->before,&current));
            CHECK(!snos_chain_fork(chain));
            CHECK(snos_chain_stage(chain,&current,w,session,workers,&stats));
            CHECK(snos_chain_prepare(chain,&current,w,session,workers,&job,&stats));
            CHECK(snos_chain_block(chain,&current,w,session,workers,&stop,&run,&stats));
            CHECK(snos_chain_pending(chain) == pending);
            CHECK(snos_chain_commit(chain,&current.parent_hash) == CVM_OPERAND);
            CHECK(snos_chain_run(chain,&stop,&run,&stats) == stopped && !run);
            CHECK(snos_chain_run(chain,&stop,&run,&stats) == stopped && !run);
            CHECK(stats.capture_bytes == pending->job.capture.bytes);
            CHECK(snos_chain_commit(chain,&current.block_hash) == CVM_OPERAND);
            snos_chain_discard(chain);
            CHECK(!snos_chain_pending(chain));
            CHECK(snos_chain_run(chain,&stop,&run,&stats) && !run);
            SnosInput bad = current;
            bad.new_root.limb[0] ^= 1;
            CHECK(snos_chain_prepare(chain,&bad,w,session,workers,&job,&stats));
            CHECK(!job.capture.transactions && !job.decoded.request.block);
            bad = current;
            bad.parent_hash.limb[1] ^= 1;
            CHECK(snos_chain_prepare(chain,&bad,w,session,workers,&job,&stats));
        }
        SnosChain *checkpoint = NULL;
        if (paths.table && i == 50) {
            checkpoint = snos_chain_fork(chain);
            CHECK(checkpoint);
            SnosChain *unused = snos_chain_fork(checkpoint);
            CHECK(unused);
            snos_chain_set_witness(unused,0);
            snos_chain_free(unused);
        }
        double audit_ms = 0, begin = ms();
        const char *why = witness ? snos_chain_stage(chain,&current,w,session,workers,&stats) :
                                    snos_chain_prepare(chain,&current,w,session,workers,&job,&stats);
        if (witness && !why) {
            const SnosPending *pending = snos_chain_pending(chain);
            CHECK(pending && equal(pending->input.block_hash,current.block_hash));
            if (paths.table) {
                double start = ms();
                audit_paths(&paths,pending);
                audit_ms = ms()-start;
            }
            const char *roots = getenv("SNOS_TEST_CHILD_ROOT");
            if (roots && (!i || !strcmp(roots,"all"))) {
                Felt contracts, classes;
                char hex[FELT_HEX_SIZE];
                CHECK(snos_parent_roots(pending->after,&contracts,&classes));
                felt_hex(hex,&contracts);
                printf("child_contracts=%s\n",hex);
            }
            job = pending->job;
            CHECK(!snos_chain_commit(chain,&current.block_hash));
            CHECK(!snos_chain_pending(chain) && snos_chain_commit(chain,&current.block_hash));
        }
        double elapsed = ms()-begin-audit_ms;
        if (why) fprintf(stderr,"block=%u %s tx=%zu host=%d engine=%d\n",current.height,
                         why,stats.tx_index,stats.host,stats.error.execution);
        CHECK(!why);
        total += elapsed;
        SnosCapture *c = &job.capture;
        CHECK(c->count == current.count && c->nwrites && c->nos && !c->nraw);
        CHECK(!job.decoded.request.context && !job.decoded.request.read && !job.decoded.request.resolve);
        fingerprint(digest,c);
        if (witness) check_frames(trace,digest,c,&counts);
        else CHECK(!c->witnesses);
        txs += c->count;
        reads += c->nos;
        writes += c->nwrites;
        for (size_t j = 0; j < c->count; ++j)
            reverts += c->transactions[j].receipt.status == BF_REVERTED;
        for (size_t j = 0; j < c->nwrites; ++j) deploys += c->writes[j].space == BF_CLASS_HASH;
        if (stats.capture_bytes > peak_capture) peak_capture = stats.capture_bytes;
        printf("height=%u workers=%zu txs=%zu reads=%zu writes=%zu capture_bytes=%zu prepare_ms=%.3f\n",
               current.height,workers,c->count,c->nos,c->nwrites,stats.capture_bytes,elapsed);
        if (checkpoint) {
            unsigned char expected[64], actual[64];
            checkpoint_digest(c,expected);
            snos_chain_free(chain);
            chain = checkpoint;
            CHECK(!snos_chain_prepare(chain,&current,w,session,workers,&job,&stats));
            checkpoint_digest(&job.capture,actual);
            CHECK(!memcmp(expected,actual,sizeof expected));
        }
        if (!i) CHECK(snos_chain_prepare(chain,&current,w,session,workers,&job,&stats));
        if (i) snos_input_close(&current);
    }
    CHECK(!row() && txs == 374 && reverts == 95 && reads == 12139 &&
          writes == 2104 && deploys == 4);
    printf("blocks=100 workers=%zu txs=%zu reverts=%zu deployments=%zu reads=%zu writes=%zu "
           "peak_capture_bytes=%zu peak_kib=%ld prepare_ms=%.3f\n",
           workers,txs,reverts,deploys,reads,writes,peak_capture,peak_kib(),total);
    unsigned char hash[32];
    CHECK(EVP_DigestFinal_ex(digest,hash,NULL));
    EVP_MD_CTX_free(digest);
    printf("agreement=");
    for (size_t i = 0; i < sizeof hash; ++i) printf("%02x",hash[i]);
    putchar('\n');
    if (witness) {
        CHECK(EVP_DigestFinal_ex(trace,hash,NULL));
        CHECK(counts.calls == 3837 && counts.visible == 3340 && counts.accesses == 20146 &&
              counts.words == 30392 && counts.undone == 1656);
        printf("calls=%zu visible=%zu accesses=%zu words=%zu undone=%zu\ntrace=",
               counts.calls,counts.visible,counts.accesses,counts.words,counts.undone);
        for (size_t i = 0; i < sizeof hash; ++i) printf("%02x",hash[i]);
        putchar('\n');
    }
    if (paths.table) {
        CHECK(paths.contracts && paths.slots && paths.classes && visited_nodes);
        printf("contracts=%zu slots=%zu classes=%zu nodes=%zu\n",
               paths.contracts,paths.slots,paths.classes,visited_nodes);
        cvm_pedersen_table_free(paths.table);
    }
    EVP_MD_CTX_free(trace);
    snos_chain_free(chain);
}

int main(int argc, char **argv) {
    int live = argc == 2 && !strcmp(argv[1],"--live");
    int witness = argc == 3 && !strcmp(argv[2],"--witness");
    size_t workers = (argc == 2 || witness) && !strcmp(argv[1],"--serial") ? 1 :
                     (argc == 2 || witness) && !strcmp(argv[1],"--parallel") ? 4 : 0;
    CHECK(argc == 1 || live || workers);
    Json *header = row();
    int classes = json_object_get_int(get(header,"count"));
    CHECK(classes > 0 && classes <= 75);
    Felt pin;
    CHECK(felt_parse(&pin,"0x2a23315e5583a61e3dff250f59c897f89e31984a2313f5a37cbffe60c1cd4f2"));
    /* Only this test can import the digest-pinned header and history
     * directly. All production network input must use snos_input_parse. */
    SnosInput s = archived(header,20061000);
    CHECK(s.count == 4 && equal(pin,s.block_hash));
    if (live) {
        CHECK(!curl_global_init(CURL_GLOBAL_DEFAULT));
        char *data = NULL;
        size_t len = 0;
        CHECK(!snos_input_fetch(s.height,&data,&len));
        SnosInput fresh;
        CHECK(!snos_input_parse(&fresh,s.height,&pin,data,len));
        CHECK(equal(s.old_root,fresh.old_root) && equal(s.new_root,fresh.new_root) &&
              equal(s.historical_hash,fresh.historical_hash) && equal(s.parent_hash,fresh.parent_hash));
        free(data);
        json_object_put(header);
        s = fresh;
    }

    double started = ms();
    CvmEngine *engine = NULL;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine));
    Felt first_key = {{0}};
    double begin_classes = ms();
    const char *parallel = getenv("SNOS_CLASS_THREADS");
    CHECK(!parallel || (parallel[0] >= '1' && parallel[0] <= '6' && !parallel[1]));
    size_t loaders = parallel ? (size_t)(parallel[0]-'0') : 1;
    SnosRegistry *registry = load_classes(engine,classes,loaders,&first_key);
    double loaded = ms();
    Json *proof = row();
    CvmPedersenTable *table = cvm_pedersen_table_new();
    CHECK(table);
    SnosAccount *accounts[512];
    size_t n = 0;
    Json *j;
    while ((j = row())) {
        if (workers && json_object_object_get(j,"end")) { json_object_put(j); break; }
        Json *slots = get(j,"keys");
        size_t m = json_object_array_length(slots);
        Felt a = word(get(j,"address")), keys[SNOS_MAX_OPEN_KEYS];
        CHECK(n < 512 && m && m <= SNOS_MAX_OPEN_KEYS);
        for (size_t i = 0; i < m; ++i) keys[i] = word(json_object_array_get_idx(slots,i));
        Json *opening = get(j,"proof");
        if (json_object_object_get(j,"absent")) {
            accounts[n] = snos_account_absent(opening,&s.old_root,&s.parent_hash,&a,keys,m,table);
            CHECK(accounts[n] && !snos_account_exists(accounts[n]));
            CHECK(!snos_account_open(opening,&s.old_root,&s.parent_hash,&a,keys,m,table));
        } else {
            accounts[n] = snos_account_open_parallel(n ? accounts[n-1] : NULL,opening,
                                    &s.old_root,&s.parent_hash,&a,keys,m,table,workers ? workers : 1);
            CHECK(snos_account_exists(accounts[n]));
        }
        if (!accounts[n]) fprintf(stderr,"invalid opening %zu, %zu keys\n",n,m);
        CHECK(accounts[n]);
        ++n;
        json_object_put(j);
    }
    SnosParent *parent;
    if (witness && getenv("SNOS_CHECK_PATHS")) {
        /* Simulate one additional authenticated opening. Require the
         * full window and OS walk to agree after releasing all original
         * account handles and the initial partial index. */
        CHECK(n == 299);
        SnosParent *partial = snos_parent_create(&s,accounts,n-1);
        const Felt *last = &snos_leaf(accounts[n-1])->address;
        CHECK(partial && !snos_parent_get(partial,last));
        double begin = ms();
        parent = snos_parent_extend(partial,accounts+n-1,1);
        double end = ms();
        CHECK(parent && snos_parent_get(parent,last) && !snos_parent_get(partial,last));
        if (getenv("SNOS_BENCH_EXTEND")) {
            /* Clock only construction and release. Both variants use
             * the same authenticated account objects. */
            enum { ROUNDS = 100 };
            double cpu[2] = {0};
            for (int trial = 0; trial < ROUNDS; ++trial) {
                for (int j = 0; j < 2; ++j) {
                    int add = (trial+j)%2;
                    clock_t start = clock();
                    SnosParent *candidate = add ? snos_parent_extend(partial,accounts+n-1,1) :
                                            snos_parent_create(&s,accounts,n);
                    CHECK(candidate && snos_parent_get(candidate,last) == accounts[n-1]);
                    snos_parent_free(candidate);
                    cpu[add] += clock() - start;
                }
            }
            double scale = 1e6/(ROUNDS*(double)CLOCKS_PER_SEC);
            printf("index_pairs=%d full_index_us=%.3f extend_index_us=%.3f\n",
                   ROUNDS,cpu[0]*scale,cpu[1]*scale);
        }
        snos_parent_free(partial);
        for (size_t i = 0; i < n; ++i) {
            snos_account_free(accounts[i]);
            accounts[i] = NULL;
        }
        printf("extend_ms=%.3f existing=%zu added=1\n",end-begin,n-1);
    } else parent = snos_parent_create(&s,accounts,n);
    BfSession *session = bf_session_create(engine);
    SnosState state;
    CHECK(parent && session && snos_registry_state(registry,session,1,&state) == CVM_OPERAND);
    CHECK(snos_registry_bind(registry,&s,parent,NULL));
    double bind = ms();
    const char *why = snos_registry_bind(registry,&s,parent,proof);
    if (why) fprintf(stderr,"%s\n",why);
    CHECK(!why && snos_registry_bind(registry,&s,parent,proof));
    double bound = ms();
    printf("classes=%d accounts=%zu class_ms=%.3f setup_ms=%.3f setup_peak_kib=%ld loaders=%zu\n",
           classes,n,loaded-started,bound-started,peak_kib(),loaders);

    /* A shared image grants no access until all classes are opened. Drop
     * the original owner before executing even the first instruction. */
    SnosRegistry *subset = snos_registry_new(engine,BF_CHAINED_OS);
    SnosRegistry *other = snos_registry_new(engine,BF_PUBLIC_OS);
    CHECK(subset && other && snos_registry_share(other,registry,&first_key));
    CHECK(snos_registry_share(subset,other,&first_key));
    CHECK(!snos_registry_share(subset,registry,&first_key));
    CHECK(snos_registry_share(subset,registry,&first_key));
    if (classes > 1) CHECK(snos_registry_bind(subset,&s,parent,proof));
    snos_registry_free(subset);
    snos_registry_free(other);

    double restart = ms();
    SnosRegistry *copy = snos_registry_clone(registry);
    double cloned = ms();
    CHECK(copy && snos_registry_state(copy,session,1,&state) == CVM_OPERAND);
    CHECK(snos_registry_bind(copy,&s,parent,NULL));
    CHECK(!snos_registry_bind(copy,&s,parent,proof));
    printf("cold_classes_ms=%.3f share_ms=%.3f rebind_ms=%.3f\n",
           loaded-begin_classes+bound-bind,cloned-restart,ms()-restart);
    SnosInput wrong = s;
    ++wrong.height;
    CHECK(!snos_registry_rebase(copy,&wrong,parent));
    wrong = s;
    wrong.old_root.limb[2] ^= 1;
    CHECK(!snos_registry_rebase(copy,&wrong,parent));
    wrong = s;
    wrong.parent_hash.limb[3] ^= 1;
    CHECK(!snos_registry_rebase(copy,&wrong,parent));
    SnosRegistry *rebased = NULL;
    /* Include freeing the previous handle on every iteration. */
    restart = ms();
    for (int i = 0; i < 100; ++i) {
        snos_registry_free(rebased);
        rebased = snos_registry_rebase(copy,&s,parent);
        CHECK(rebased);
    }
    printf("same_root_rebase_us=%.3f\n",(ms()-restart)*10);
    CHECK(snos_registry_bind(rebased,&s,parent,proof));
    snos_registry_free(copy);
    snos_registry_free(registry);
    registry = rebased;
    json_object_put(proof);
    SnosWorkspace w = {.decode_size=1<<20,.capture_size=32<<20};
    w.decode = malloc(w.decode_size);
    w.capture = malloc(w.capture_size);
    CHECK(w.decode && w.capture);
    if (workers) consecutive(&s,registry,session,&w,workers,witness);
    else {
        execute(&s,registry,session,&w,1);
        execute(&s,registry,session,&w,4);
    }
    free(w.capture);
    free(w.decode);
    bf_session_destroy(session);
    snos_registry_free(registry);
    cvm_engine_destroy(engine);
    snos_parent_free(parent);
    while (n) snos_account_free(accounts[--n]);
    cvm_pedersen_table_free(table);
    snos_input_close(&s);
    if (live) curl_global_cleanup();
    return 0;
}
