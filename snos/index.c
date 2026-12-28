/* Authenticated demand paging for single-block preparation. Only trusted
 * ingestion can issue an index. The range reader itself is untrusted. */
#include "snapshot_internal.h"
#include "json_internal.h"
#include "registry_internal.h"
#include "transition.h"
#include <json-c/json.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>

typedef struct SnosIndex {
    const CvmEngine *engine;
    uint32_t height;
    Felt parent, root;
    size_t retained;
    const SnosInput *input;
    size_t workers, classes, accounts;
    SnosReadAt read;
    void *ctx;
    unsigned char *index;
    size_t *offset;
    Felt keys[SNOS_MAX_KEYS], compiled[SNOS_MAX_KEYS];
    Felt *addresses;
    SnosImage *images[SNOS_MAX_KEYS];
    SnosClassIndex *opening;
    SnosParent *before, *after;
    size_t indexed;
    SnosPending pending;
    SnosReport report;
    SnosAccount **opened, *previous;
    CvmPedersenTable *table;
    SnosIndexStats stats;
    const char *error;
} Reader;

static size_t number(const unsigned char *p) {
    return (size_t)p[0]<<24 | (size_t)p[1]<<16 | (size_t)p[2]<<8 | p[3];
}

static Felt field(const unsigned char *p) {
    Felt x = {{0}};
    for (size_t i = 0; i < 32; ++i)
        x.limb[i/8] |= (unsigned long)p[31-i] << (8*(i%8));
    return x;
}

static int order(const Felt *a, const Felt *b) {
    for (int i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

static size_t find(const Felt *keys, size_t n, const Felt *key) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t m = lo+(hi-lo)/2;
        int c = order(key,keys+m);
        if (!c) return m;
        if (c < 0) hi = m;
        else lo = m+1;
    }
    return n;
}

/* Rows follow archive order. Derive the physical offsets from checked
 * lengths rather than accepting arbitrary ranges from the index. */
static const unsigned char *row(const Reader *r, size_t i) {
    const unsigned char *p = r->index+INDEX_HEADER;
    if (!i) return p;
    if (i <= r->classes+1) return p+ROW_BYTES+(i-1)*CLASS_ROW;
    return p+ROW_BYTES*2+r->classes*CLASS_ROW+(i-r->classes-2)*ACCOUNT_ROW;
}

static unsigned char *fetch(Reader *r, size_t i, size_t *size) {
    const unsigned char *meta = row(r,i);
    size_t n = number(meta);
    unsigned char hash[32], *bytes = malloc(n);
    if (!bytes) { r->error = "indexed record allocation failed"; return NULL; }
    if (r->read(r->ctx,r->offset[i],bytes,n) != 1) r->error = "indexed record read failed";
    else if (bytes[n-1] != '\n' || memchr(bytes,'\n',n-1) ||
             !snos_snapshot_sha(bytes,n,hash) || memcmp(hash,meta+4,32))
        r->error = "indexed record digest or framing mismatch";
    if (r->error) { free(bytes); return NULL; }
    r->stats.bytes += n;
    r->stats.records++;
    *size = n-1;
    return bytes;
}

static const char *open_index(Reader *r, size_t size, const unsigned char pin[32]) {
    const unsigned char *p = r->index;
    unsigned char digest[32];
    if (size < INDEX_HEADER || size > SNOS_INDEX_MAX ||
        !snos_snapshot_sha(p,size,digest) || memcmp(digest,pin,32))
        return "index digest or size mismatch";
    r->classes = number(p+8);
    r->accounts = number(p+12);
    if (memcmp(p,INDEX_TAG,8) || !r->classes || r->classes > SNOS_MAX_KEYS ||
        !r->accounts || r->accounts > 65536 || size != snos_index_size(r->classes,r->accounts))
        return "invalid index header";
    size_t total = r->classes+r->accounts+2, off = 0;
    r->offset = malloc(total*sizeof *r->offset);
    r->addresses = malloc(r->accounts*sizeof *r->addresses);
    r->opened = calloc(r->accounts,sizeof *r->opened);
    if (!r->offset || !r->addresses || !r->opened) return "index allocation failed";
    for (size_t i = 0; i < total; ++i) {
        const unsigned char *rec = row(r,i);
        size_t n = number(rec);
        if (n < 2 || n > SNOS_INPUT_MAX+1 || n > (1UL<<30)-off)
            return "invalid index record length";
        r->offset[i] = off;
        off += n;
        if (!i || i == r->classes+1) continue;
        int casm = i <= r->classes;
        size_t k = casm ? i-1 : i-r->classes-2;
        Felt *keys = casm ? r->keys : r->addresses;
        keys[k] = field(rec+ROW_BYTES);
        if ((keys[k].limb[3] >> 59) || (k && order(keys+k-1,keys+k) >= 0))
            return "invalid index keys";
        if (casm) r->compiled[k] = field(rec+ROW_BYTES+32);
    }
    size_t n, classes, accounts;
    unsigned char *bytes = fetch(r,0,&n);
    if (!bytes) return r->error;
    int ok = snos_snapshot_header((const char *)bytes,n,&classes,&accounts) &&
             classes == r->classes && accounts == r->accounts;
    free(bytes);
    if (!ok) return "index and snapshot disagree";
    bytes = fetch(r,r->classes+1,&n);
    if (!bytes) return r->error;
    struct json_object *proof = snos_json_parse((const char *)bytes,n);
    free(bytes);
    r->opening = snos_class_open_index(proof,&r->input->old_root,&r->input->parent_hash,
                                       r->keys,r->compiled,r->classes);
    json_object_put(proof);
    if (!r->opening) return "indexed class membership mismatch";
    r->table = cvm_pedersen_table_new();
    return r->table ? NULL : "indexed table allocation failed";
}

/* BfSession serializes read/resolve callbacks, including speculative calls.
 * A damaged fetched record fails the job even on a discarded attempt. */
static int resolve(void *ctx, const Felt *hash, BfClass *out) {
    Reader *r = ctx;
    if (r->error || !hash || !out) return 0;
    size_t k = find(r->keys,r->classes,hash);
    if (k == r->classes) return 0;
    if (!r->images[k]) {
        size_t n;
        unsigned char *bytes = fetch(r,k+1,&n);
        if (!bytes) return 0;
        SnosClassSource src = {0};
        r->error = snos_snapshot_class((const char *)bytes,n,&src);
        free(bytes);
        if (r->error) return 0;
        if (order(&src.hash,hash)) r->error = "indexed class key mismatch";
        else {
            r->error = snos_image_new(r->engine,BF_CHAINED_OS,src.casm,src.sierra_gas,r->images+k);
            const BfClass *v = snos_image_code(r->images[k]);
            if (!v || order(&v->compiled_hash,r->compiled+k)) r->error = "indexed V2 class mismatch";
        }
        json_object_put(src.casm);
        if (r->error) {
            snos_image_drop(r->images[k]);
            r->images[k] = NULL;
            return 0;
        }
        ++r->stats.classes;
    }
    *out = *snos_image_code(r->images[k]);
    return 1;
}

const BfClass *snos_index_code(const SnosIndex *r, const SnosClassIndex *opening, const Felt *hash) {
    if (!r || !opening || opening != r->opening || !r->after || !hash) return NULL;
    size_t k = find(r->keys,r->classes,hash);
    return k == r->classes ? NULL : snos_image_code(r->images[k]);
}

size_t snos_index_share_classes(SnosIndex *dst, const SnosIndex *src) {
    if (!dst || !src || src == dst || src->engine != dst->engine || dst->after) return 0;
    size_t shared = 0;
    for (size_t i = 0; i < src->classes; ++i) {
        if (!src->images[i]) continue;
        size_t k = find(dst->keys,dst->classes,src->keys+i);
        if (k == dst->classes || dst->images[k] ||
            memcmp(row(src,i+1),row(dst,k+1),CLASS_ROW)) continue;
        dst->images[k] = snos_image_retain(src->images[i]);
        ++shared;
    }
    return shared;
}

typedef struct {
    Reader *reader;
    pthread_mutex_t lock;
} Import;

/* Serialize user range callbacks and read accounting. Parsing, V2
 * validation and image construction use independent class workers. */
static const char *import_class(void *ctx, size_t i, SnosClassSource *out) {
    Import *job = ctx;
    Reader *r = job->reader;
    size_t size = 0;
    if (pthread_mutex_lock(&job->lock)) return "cannot lock indexed input";
    unsigned char *bytes = r->error ? NULL : fetch(r,i+1,&size);
    const char *err = r->error;
    if (pthread_mutex_unlock(&job->lock)) abort();
    if (err) return err;
    err = snos_snapshot_class((const char *)bytes,size,out);
    free(bytes);
    return err;
}

const char *snos_index_snapshot(SnosIndex *r, const SnosInput *input, SnosSnapshot **out,
                                SnosIndexStats *stats, size_t *failed_line) {
    if (out) *out = NULL;
    if (stats) *stats = (SnosIndexStats){0};
    if (failed_line) *failed_line = 0;
    if (!r || !input || !out || r->after || input->height != r->height ||
        order(&r->parent,&input->parent_hash) || order(&r->root,&input->old_root))
        return "invalid snapshot request or different parent";
    r->stats = (SnosIndexStats){0};
    r->error = NULL;
    SnosSnapshot *s = calloc(1,sizeof *s+r->accounts*sizeof *s->accounts);
    if (!s) return "indexed snapshot allocation failed";
    Import job = {.reader=r};
    size_t failed = SIZE_MAX, line = 0;
    const char *err = "cannot initialize indexed input";
    if (pthread_mutex_init(&job.lock,NULL)) goto done;
    err = snos_registry_load(r->engine,BF_CHAINED_OS,r->classes,r->workers,import_class,&job,
                             &s->registry,&failed);
    pthread_mutex_destroy(&job.lock);
    if (err) {
        if (failed != SIZE_MAX) line = failed+2;
        goto done;
    }
    r->stats.classes = r->classes;
    for (size_t i = 0; i < r->accounts; ++i) {
        line = r->classes+3+i;
        size_t size;
        unsigned char *bytes = fetch(r,r->classes+2+i,&size);
        if (!bytes) { err = r->error; goto done; }
        struct json_object *j = snos_json_parse((const char *)bytes,size);
        free(bytes);
        if (!json_object_is_type(j,json_type_object)) err = "invalid indexed account JSON";
        else err = snos_snapshot_account(j,input,i ? s->accounts[i-1] : NULL,1,
                                          r->table,r->workers,s->accounts+i);
        json_object_put(j);
        if (err) goto done;
        ++s->count;
        if (order(&snos_leaf(s->accounts[i])->address,r->addresses+i)) {
            err = "indexed snapshot account key mismatch";
            goto done;
        }
        ++r->stats.accounts;
    }
    line = 0;
    s->parent = snos_parent_create(input,s->accounts,s->count);
    if (!s->parent || !snos_registry_bind_opened(s->registry,input,s->parent,r->opening,
                                                 r->keys,r->compiled,r->classes))
        err = "indexed snapshot parent or class mismatch";
done:
    if (stats) *stats = r->stats;
    if (failed_line) *failed_line = line;
    if (err) snos_snapshot_free(s);
    else *out = s;
    return err;
}

static int read_value(void *ctx, BfSpace space, const Felt *addr, const Felt *key, Felt *out) {
    Reader *r = ctx;
    if (r->error || !addr || !out) return 0;
    if (space == BF_COMPILED_HASH || space == BF_DECLARED) {
        size_t k = find(r->keys,r->classes,addr);
        if (k == r->classes || key) return 0;
        *out = space == BF_DECLARED ? (Felt){{1}} : r->compiled[k];
        return 1;
    }
    size_t k = find(r->addresses,r->accounts,addr);
    if (k == r->accounts) return 0;
    if (!r->opened[k]) {
        size_t n;
        unsigned char *bytes = fetch(r,r->classes+2+k,&n);
        if (!bytes) return 0;
        struct json_object *j = snos_json_parse((const char *)bytes,n);
        free(bytes);
        if (!json_object_is_type(j,json_type_object)) r->error = "invalid indexed account JSON";
        else r->error = snos_snapshot_account(j,r->input,r->previous,0,r->table,r->workers,r->opened+k);
        json_object_put(j);
        if (r->error) return 0;
        if (order(&snos_leaf(r->opened[k])->address,addr)) {
            snos_account_free(r->opened[k]);
            r->opened[k] = NULL;
            r->error = "indexed account key mismatch";
            return 0;
        }
        r->previous = r->opened[k];
        ++r->stats.accounts;
        ++r->retained;
    }
    const SnosAccount *a = r->opened[k];
    if (space == BF_STORAGE) return key && snos_storage(a,key,out);
    if (key || (space != BF_NONCE && space != BF_CLASS_HASH)) return 0;
    *out = space == BF_NONCE ? snos_leaf(a)->nonce : snos_leaf(a)->class_hash;
    return 1;
}

static int check_class(void *ctx, const SnosInput *input, const Felt *key, const Felt *hash) {
    Reader *r = ctx;
    size_t k = find(r->keys,r->classes,key);
    return input == r->input && k < r->classes && !order(hash,r->compiled+k);
}

static const char *transition(void *ctx, const SnosInput *input, const SnosCapture *capture) {
    Reader *r = ctx;
    if (r->error) return r->error;
    /* Openings are append-only. Reuse the path index across retries
     * until another address is touched, including by speculation. */
    if (!r->before || r->indexed != r->retained) {
        SnosAccount **used = malloc(r->retained*sizeof *used);
        if (!used) return "indexed parent allocation failed";
        size_t n = 0;
        for (size_t i = 0; i < r->accounts; ++i)
            if (r->opened[i]) used[n++] = r->opened[i];
        SnosParent *parent = snos_parent_create(input,used,n);
        free(used);
        if (!parent) return "invalid indexed parent";
        snos_parent_free(r->before);
        r->before = parent;
        r->indexed = n;
    }
    SnosParent *parent = r->before;
    const char *err = snos_parent_check_reads(parent,input,capture,check_class,r,NULL);
    SnosChange *rows = NULL;
    if (err) goto done;
    rows = snos_changes(capture,1);
    if (!rows) { err = "unsupported indexed changes"; goto done; }
    for (size_t i = 0; i < capture->nwrites; ++i)
        if (rows[i].nonce == SNOS_DEPLOY &&
            find(r->keys,r->classes,&rows[i].after) == r->classes) {
            err = "missing indexed deployment class";
            goto done;
        }
    SnosParent *child = snos_parent_advance(parent,input,rows,capture->nwrites,r->table,r->workers);
    if (!child) err = "cannot authenticate indexed successor";
    r->after = child;
done:
    free(rows);
    return err;
}

void snos_index_free(SnosIndex *r) {
    if (!r) return;
    snos_index_discard(r);
    snos_parent_free(r->before);
    snos_class_index_free(r->opening);
    if (r->opened)
        for (size_t i = 0; i < r->accounts; ++i) snos_account_free(r->opened[i]);
    for (size_t i = 0; i < SNOS_MAX_KEYS; ++i)
        snos_image_drop(r->images[i]);
    cvm_pedersen_table_free(r->table);
    free(r->index);
    free(r->offset);
    free(r->opened);
    free(r->addresses);
    free(r);
}

const char *snos_index_open(const CvmEngine *engine, const SnosInput *input,
                            const unsigned char *index, size_t size, const unsigned char sha256[32],
                            SnosReadAt read, void *ctx, size_t workers, SnosIndex **out,
                            SnosIndexStats *stats) {
    if (stats) *stats = (SnosIndexStats){0};
    if (out) *out = NULL;
    if (!engine || !input || input->height < 10 || !index || !sha256 || !read || !workers ||
        workers > BF_MAX_WORKERS || !out || !size || size > SNOS_INDEX_MAX)
        return "invalid indexed parent";
    Reader *r = calloc(1,sizeof *r);
    if (!r) return "index reader allocation failed";
    r->index = malloc(size);
    if (!r->index) { free(r); return "index allocation failed"; }
    memcpy(r->index,index,size);
    r->ctx = ctx;
    r->read = read;
    r->input = input;
    r->parent = input->parent_hash;
    r->root = input->old_root;
    r->height = input->height;
    r->engine = engine;
    r->workers = workers;
    const char *err = open_index(r,size,sha256);
    if (stats) *stats = r->stats;
    r->input = NULL;
    if (err) snos_index_free(r);
    else *out = r;
    return err;
}

void snos_index_discard(SnosIndex *r) {
    if (!r) return;
    snos_parent_free(r->after);
    r->after = NULL;
    r->pending = (SnosPending){0};
}

const SnosPending *snos_index_pending(const SnosIndex *r) {
    return r && r->after ? &r->pending : NULL;
}

const char *snos_index_run_os(SnosIndex *r, const SnosProvider *provider,
                              SnosRun **out, SnosReport *report) {
    SnosReport local;
    if (!report) report = &local;
    *report = (SnosReport){0};
    if (out) *out = NULL;
    const SnosPending *p = snos_index_pending(r);
    if (!p || !out || !provider || !provider->prepare || !provider->finish)
        return "missing pending indexed job, output or OS provider";
    *report = r->report;
    return snos_run_prepared(&p->input,&p->job,provider,out,report);
}

const char *snos_index_stage(SnosIndex *r, BfSession *session, const SnosInput *input,
                             const SnosWorkspace *space, SnosReport *report, SnosIndexStats *stats) {
    if (report) *report = (SnosReport){0};
    if (stats) *stats = (SnosIndexStats){0};
    if (r && r->after) return "discard the indexed pending job first";
    if (!r || !session || !input || !input->count || !space ||
        input->height != r->height || order(&r->parent,&input->parent_hash) ||
        order(&r->root,&input->old_root)) return "invalid indexed job or different parent";
    r->stats = (SnosIndexStats){0};
    r->error = NULL;
    r->input = input;
    SnosState state = {.session=session,.read=read_value,.resolve=resolve,.workers=r->workers,
                       .context=r,.transition=transition,.keep_witness=1};
    SnosPrepared job;
    const char *err = snos_prepare(input,space,&state,&job,&r->report);
    r->input = NULL;
    if (report) *report = r->report;
    if (stats) *stats = r->stats;
    if (r->error) err = r->error;
    if (err || !r->after) {
        snos_index_discard(r);
        return err ? err : "missing indexed successor";
    }
    job.decoded.request.context = NULL;
    job.decoded.request.read = NULL;
    job.decoded.request.resolve = NULL;
    r->pending = (SnosPending){.input=*input,.job=job,.before=r->before,.after=r->after,
                               .classes=r->opening};
    return NULL;
}

const char *snos_index_run(SnosIndex *r, BfSession *session, const SnosInput *input,
                           const SnosWorkspace *space, SnosPrepared *out, SnosReport *report,
                           SnosIndexStats *stats) {
    if (!out) {
        if (report) *report = (SnosReport){0};
        if (stats) *stats = (SnosIndexStats){0};
        return "missing indexed output";
    }
    *out = (SnosPrepared){0};
    const char *err = snos_index_stage(r,session,input,space,report,stats);
    if (err) return err;
    *out = r->pending.job;
    snos_index_discard(r);
    return NULL;
}

const char *snos_index_prepare(const CvmEngine *engine, BfSession *session,
                               const SnosInput *input, const SnosWorkspace *space,
                               const unsigned char *index, size_t size,
                               const unsigned char sha256[32], SnosReadAt read, void *ctx,
                               size_t workers, SnosPrepared *out, SnosReport *report,
                               SnosIndexStats *stats) {
    if (out) *out = (SnosPrepared){0};
    if (report) *report = (SnosReport){0};
    if (stats) *stats = (SnosIndexStats){0};
    if (!out || !space || !session || !input || !input->count) return "invalid indexed job";
    SnosIndex *r = NULL;
    const char *err = snos_index_open(engine,input,index,size,sha256,read,ctx,workers,&r,stats);
    if (err) return err;
    SnosIndexStats usage;
    err = snos_index_run(r,session,input,space,out,report,&usage);
    if (stats) {
        stats->bytes += usage.bytes;
        stats->records += usage.records;
        stats->accounts += usage.accounts;
        stats->classes += usage.classes;
    }
    snos_index_free(r);
    return err;
}
