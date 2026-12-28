#include "registry_internal.h"
#include "transition.h"
#include "load_class.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    SnosRegistry *registry;
    size_t workers;
    SnosParent *parent;
    SnosParent **advance;
} RegistryView;

struct SnosChain {
    SnosRegistry *registry;
    SnosParent *current;
    uint32_t height;
    int keep_witness, os_failed;
    SnosParent *next;
    SnosPending pending;
    SnosReport report;
};

/* Images can outlive their original parent, registry and class proof.
 * Only bound (immutable) registries can lend an image. */
struct SnosImage {
    atomic_size_t refs;
    CvmClass *owned;
    BfClass value;
};

void snos_image_drop(SnosImage *image) {
    if (!image) return;
    if (atomic_fetch_sub_explicit(&image->refs,1,memory_order_acq_rel) == 1) {
        cvm_class_destroy(image->owned);
        free(image);
    }
}

typedef struct {
    atomic_size_t refs;
    CvmPedersenTable *value;
} Table;

struct SnosRegistry {
    RegistryView views[BF_MAX_WORKERS];
    const CvmEngine *engine;
    BfPricing pricing;
    Table *table;
    SnosClassIndex *index;
    SnosParent *parent;
    size_t count;
    Felt keys[SNOS_MAX_KEYS], hashes[SNOS_MAX_KEYS];
    SnosImage *images[SNOS_MAX_KEYS];
};

int snos_registry_compiled_at(const SnosRegistry *r, size_t i, Felt *key, Felt *compiled) {
    if (!r || !r->parent || i >= r->count || !key || !compiled) return 0;
    *key = r->keys[i];
    *compiled = r->hashes[i];
    return 1;
}

const CvmPedersenTable *snos_registry_table(const SnosRegistry *r) {
    return r ? r->table->value : NULL;
}

static int cmp(const Felt *a, const Felt *b) {
    for (int i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

SnosRegistry *snos_registry_new(const CvmEngine *engine, BfPricing pricing) {
    if (!engine || (pricing != BF_CHAINED_OS && pricing != BF_PUBLIC_OS)) return NULL;
    SnosRegistry *r = calloc(1,sizeof *r);
    if (r) {
        r->engine = engine;
        r->pricing = pricing;
        r->table = malloc(sizeof *r->table);
        if (!r->table) { free(r); return NULL; }
        atomic_init(&r->table->refs,1);
        r->table->value = cvm_pedersen_table_new();
    }
    return r;
}

void snos_registry_free(SnosRegistry *r) {
    if (!r) return;
    for (size_t i = 0; i < r->count; ++i) snos_image_drop(r->images[i]);
    snos_class_index_free(r->index);
    if (atomic_fetch_sub_explicit(&r->table->refs,1,memory_order_acq_rel) == 1) {
        cvm_pedersen_table_free(r->table->value);
        free(r->table);
    }
    free(r);
}

static int accepts(const SnosRegistry *r, const Felt *hash) {
    return r && !r->parent && hash && !(hash->limb[3] >> 59) && r->count < SNOS_MAX_KEYS &&
           (!r->count || cmp(hash,r->keys+r->count-1) > 0);
}

static void attach(SnosRegistry *r, const Felt *hash, SnosImage *image) {
    size_t i = r->count++;
    r->keys[i] = *hash;
    r->hashes[i] = image->value.compiled_hash;
    r->images[i] = image;
}

const char *snos_registry_stage(const SnosRegistry *r, const Felt *hash,
                                struct json_object *casm, int sierra_gas, SnosImage **out) {
    *out = NULL;
    if (!accepts(r,hash) || !casm || (sierra_gas != 0 && sierra_gas != 1))
        return "invalid, unsorted or already bound class";
    return snos_image_new(r->engine,r->pricing,casm,sierra_gas,out);
}

const BfClass *snos_image_code(const SnosImage *image) {
    return image ? &image->value : NULL;
}

SnosImage *snos_image_retain(SnosImage *image) {
    if (image) atomic_fetch_add_explicit(&image->refs,1,memory_order_relaxed);
    return image;
}

const char *snos_image_new(const CvmEngine *engine, BfPricing pricing, struct json_object *casm,
                           int sierra_gas, SnosImage **out) {
    *out = NULL;
    SnosImage *image = calloc(1,sizeof *image);
    if (!image) return "class image allocation failed";
    const char *why = NULL;
    image->owned = snos_load_v2(engine,casm,pricing,&image->value,&why);
    if (!image->owned) {
        free(image);
        return why ? why : "class compilation failed";
    }
    atomic_init(&image->refs,1);
    image->value.sierra = sierra_gas;
    *out = image;
    return NULL;
}

const char *snos_registry_attach(SnosRegistry *r, const Felt *hash, SnosImage *image) {
    if (!image || !accepts(r,hash)) return "invalid or unsorted class";
    attach(r,hash,image);
    return NULL;
}

const char *snos_registry_add(SnosRegistry *r, const Felt *hash,
                              struct json_object *casm, int sierra_gas) {
    SnosImage *image;
    const char *err = snos_registry_stage(r,hash,casm,sierra_gas,&image);
    if (err) return err;
    attach(r,hash,image);
    return NULL;
}

static void bind_views(SnosRegistry *r, SnosParent *parent) {
    for (size_t i = 0; i < BF_MAX_WORKERS; ++i)
        r->views[i] = (RegistryView){r,i+1,parent,NULL};
    r->parent = parent;
}

SnosRegistry *snos_registry_rebase(const SnosRegistry *src, const SnosInput *input,
                                   SnosParent *parent) {
    Felt contracts, classes;
    if (!src || !src->parent || !snos_parent_matches(parent,input) ||
        !snos_parent_roots(parent,&contracts,&classes) ||
        cmp(&classes,snos_class_root(src->index))) return NULL;
    SnosRegistry *r = snos_registry_clone(src);
    if (!r) return NULL;
    r->index = snos_class_index_retain(src->index);
    bind_views(r,parent);
    return r;
}

const char *snos_registry_bind(SnosRegistry *r, const SnosInput *input,
                               SnosParent *parent, const struct json_object *proof) {
    if (!r || r->parent || !r->count || !snos_parent_matches(parent,input))
        return "missing or mismatched registry parent";
    r->index = snos_class_open_index(proof,&input->old_root,&input->parent_hash,r->keys,r->hashes,r->count);
    if (!r->index) return "class opening mismatch";
    bind_views(r,parent);
    return NULL;
}

int snos_registry_bind_opened(SnosRegistry *r, const SnosInput *input, SnosParent *parent,
                              SnosClassIndex *opening, const Felt *keys, const Felt *hashes,
                              size_t count) {
    Felt contracts, classes;
    if (!r || !opening || !keys || !hashes || r->parent || !count || r->count != count ||
        !snos_parent_matches(parent,input) || !snos_parent_roots(parent,&contracts,&classes) ||
        cmp(&classes,snos_class_root(opening)) ||
        memcmp(r->keys,keys,count*sizeof *keys) || memcmp(r->hashes,hashes,count*sizeof *hashes))
        return 0;
    r->index = snos_class_index_retain(opening);
    bind_views(r,parent);
    return 1;
}

static SnosImage *find_image(const SnosRegistry *r, const Felt *hash) {
    if (!hash || !r || !r->parent) return NULL;
    size_t lo = 0, hi = r->count;
    while (lo < hi) {
        size_t mid = lo+(hi-lo)/2;
        int c = cmp(hash,r->keys+mid);
        if (!c) return r->images[mid];
        if (c < 0) hi = mid;
        else lo = mid+1;
    }
    return NULL;
}

static const BfClass *lookup(const SnosRegistry *r, const Felt *hash) {
    SnosImage *image = find_image(r,hash);
    return image ? &image->value : NULL;
}

const SnosClassIndex *snos_registry_opening(const SnosRegistry *r) {
    return r && r->parent ? r->index : NULL;
}

const BfClass *snos_registry_code(const SnosRegistry *r, const SnosClassIndex *opening,
                                  const Felt *hash) {
    return opening && snos_registry_opening(r) == opening ? lookup(r,hash) : NULL;
}

const char *snos_registry_share(SnosRegistry *dst, const SnosRegistry *src, const Felt *hash) {
    if (!accepts(dst,hash) || !src || dst->engine != src->engine || dst->pricing != src->pricing)
        return "invalid class order or incompatible registry";
    SnosImage *image = find_image(src,hash);
    if (!image) return "class not authenticated in source registry";
    /* Each reference owns a live registry entry. Allocation limits the
     * reference count to much less than SIZE_MAX. */
    attach(dst,hash,snos_image_retain(image));
    return NULL;
}

SnosRegistry *snos_registry_clone(const SnosRegistry *src) {
    if (!src || !src->parent) return NULL;
    SnosRegistry *dst = calloc(1,sizeof *dst);
    if (!dst) return NULL;
    dst->engine = src->engine;
    dst->pricing = src->pricing;
    dst->table = src->table;
    atomic_fetch_add_explicit(&dst->table->refs,1,memory_order_relaxed);
    for (size_t i = 0; i < src->count; ++i) {
        if (snos_registry_share(dst,src,src->keys+i)) {
            snos_registry_free(dst);
            return NULL;
        }
    }
    return dst;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out) {
    const BfClass *image = lookup(((RegistryView *)ctx)->registry,hash);
    if (!image || !out) return 0;
    *out = *image;
    return 1;
}

static int parent_read(void *ctx, BfSpace space, const Felt *address,
                       const Felt *key, Felt *out) {
    const RegistryView *view = ctx;
    const SnosRegistry *r = view->registry;
    if (!r || !r->parent || !out || !address) return 0;
    if (space != BF_COMPILED_HASH && space != BF_DECLARED)
        return snos_parent_read(view->parent,space,address,key,out);
    const BfClass *image = lookup(r,address);
    if (!image || key) return 0;
    *out = space == BF_DECLARED ? (Felt){{1}} : image->compiled_hash;
    return 1;
}

static int class_check(void *ctx, const SnosInput *input,
                       const Felt *hash, const Felt *expected) {
    const RegistryView *view = ctx;
    const BfClass *image = lookup(view->registry,hash);
    return image && snos_parent_matches(view->parent,input) &&
           !cmp(&image->compiled_hash,expected);
}

static const char *verify(void *ctx, const SnosInput *input, const SnosCapture *capture) {
    const RegistryView *view = ctx;
    if (!view) return "missing registry";
    SnosRegistry *r = view->registry;
    const char *err = snos_parent_check_reads(view->parent,input,capture,class_check,ctx,NULL);
    if (err) return err;
    SnosChange *rows = snos_changes(capture,1);
    if (!rows) return "invalid or unsupported registry transition";
    size_t n = capture->nwrites;
    for (size_t i = 0; i < n; ++i) {
        if (rows[i].nonce == SNOS_DEPLOY && !lookup(r,&rows[i].after)) {
            err = "deployment class is not authenticated";
            goto done;
        }
    }
    if (view->advance) {
        *view->advance = snos_parent_advance(view->parent,input,rows,n,r->table->value,view->workers);
        if (!*view->advance) err = "cannot authenticate successor state";
    } else {
        Felt root;
        if (!snos_parent_root_parallel(view->parent,rows,n,r->table->value,view->workers,&root))
            err = "cannot derive child root";
        else if (cmp(&root,&input->new_root)) err = "incorrect child commitment";
    }
done:
    free(rows);
    return err;
}

CvmError snos_registry_state(SnosRegistry *r, BfSession *session,
                             size_t workers, SnosState *out) {
    if (!out) return CVM_OPERAND;
    *out = (SnosState){0};
    if (!r || !r->parent || !session || !workers || workers > BF_MAX_WORKERS)
        return CVM_OPERAND;
    *out = (SnosState){.session=session,.read=parent_read,.resolve=resolve,
        .workers=workers,.context=r->views+(workers-1),.transition=verify};
    return CVM_OK;
}

SnosChain *snos_chain_new(SnosRegistry *r, const SnosInput *first) {
    if (!r || !snos_parent_matches(r->parent,first) || first->height < 10) return NULL;
    SnosChain *c = malloc(sizeof *c);
    if (c) *c = (SnosChain){.registry=r,.height=first->height-1};
    return c;
}

SnosChain *snos_chain_fork(const SnosChain *source) {
    if (!source || source->next) return NULL;
    SnosChain *c = malloc(sizeof *c);
    if (!c) return NULL;
    /* A NULL current means the initial parent borrowed via the registry. */
    SnosParent *current = snos_parent_retain(source->current);
    if (source->current && !current) {
        free(c);
        return NULL;
    }
    *c = (SnosChain){.registry=source->registry,.current=current,.height=source->height,
                     .keep_witness=source->keep_witness};
    return c;
}

void snos_chain_set_witness(SnosChain *c, int enabled) {
    if (c) c->keep_witness = enabled != 0;
}

void snos_chain_free(SnosChain *c) {
    if (!c) return;
    snos_chain_discard(c);
    snos_parent_free(c->current);
    free(c);
}

const SnosPending *snos_chain_pending(const SnosChain *c) {
    return c && c->next ? &c->pending : NULL;
}

void snos_chain_discard(SnosChain *c) {
    if (!c) return;
    snos_parent_free(c->next);
    c->next = NULL;
    c->pending = (SnosPending){0};
    c->os_failed = 0;
}

CvmError snos_chain_commit(SnosChain *c, const Felt *hash) {
    if (!c || !c->next || !hash || c->os_failed || cmp(hash,&c->pending.input.block_hash))
        return CVM_OPERAND;
    snos_parent_free(c->current);
    c->current = c->next;
    c->height = c->pending.input.height;
    c->next = NULL;
    c->pending = (SnosPending){0};
    return CVM_OK;
}

const char *snos_chain_stage(SnosChain *c, const SnosInput *input, const SnosWorkspace *space,
                             BfSession *session, size_t workers, SnosReport *report) {
    if (report) *report = (SnosReport){0};
    if (c && c->next) return "commit or discard the pending block first";
    if (!c || !input || !input->count || c->height == UINT32_MAX ||
        c->height+1 != input->height) return "expected consecutive nonempty block";
    SnosState state;
    if (snos_registry_state(c->registry,session,workers,&state)) return "invalid chain session";
    SnosParent *parent = c->current ? c->current : c->registry->parent;
    if (!snos_parent_matches(parent,input)) return "wrong chain parent";
    SnosParent *next = NULL;
    RegistryView view = {c->registry,workers,parent,&next};
    state.context = &view;
    state.keep_witness = c->keep_witness;
    SnosPrepared job;
    const char *err = snos_prepare(input,space,&state,&job,&c->report);
    if (report) *report = c->report;
    if (err || !next) {
        snos_parent_free(next);
        return err ? err : "no successor state";
    }
    /* Export data only. No callbacks into a stack frame or retired parent. */
    job.decoded.request.context = NULL;
    job.decoded.request.read = NULL;
    job.decoded.request.resolve = NULL;
    c->pending = (SnosPending){.input=*input,.job=job,.before=parent,.after=next,
                               .classes=c->registry->index};
    c->next = next;
    return NULL;
}

const char *snos_chain_run(SnosChain *c, const SnosProvider *provider,
                           SnosRun **out, SnosReport *report) {
    SnosReport local;
    if (!report) report = &local;
    *report = (SnosReport){0};
    if (out) *out = NULL;
    const SnosPending *p = snos_chain_pending(c);
    if (!p) return "no pending block";
    c->os_failed = 1;
    *report = c->report;
    if (!out || !provider || !provider->prepare || !provider->finish)
        return "missing output or OS provider";
    const char *err = snos_run_prepared(&p->input,&p->job,provider,out,report);
    if (!err) c->os_failed = 0;
    return err;
}

const char *snos_chain_prepare(SnosChain *c, const SnosInput *input, const SnosWorkspace *space,
                               BfSession *session, size_t workers, SnosPrepared *out,
                               SnosReport *report) {
    if (report) *report = (SnosReport){0};
    if (!out) return "missing output";
    *out = (SnosPrepared){0};
    const char *err = snos_chain_stage(c,input,space,session,workers,report);
    if (err) return err;
    *out = c->pending.job;
    if (snos_chain_commit(c,&input->block_hash)) {
        *out = (SnosPrepared){0};
        snos_chain_discard(c);
        return "failed to advance chain";
    }
    return NULL;
}

const char *snos_chain_block(SnosChain *c, const SnosInput *input, const SnosWorkspace *space,
                             BfSession *session, size_t workers, const SnosProvider *provider,
                             SnosRun **out, SnosReport *report) {
    if (report) *report = (SnosReport){0};
    if (out) *out = NULL;
    if (!out || !provider || !provider->prepare || !provider->finish)
        return "missing output or OS provider";
    const char *err = snos_chain_stage(c,input,space,session,workers,report);
    if (err) return err;
    err = snos_chain_run(c,provider,out,report);
    if (!err && snos_chain_commit(c,&input->block_hash)) {
        snos_free(*out);
        *out = NULL;
        err = "failed to advance chain";
    }
    if (err) snos_chain_discard(c);
    return err;
}
