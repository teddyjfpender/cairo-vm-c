#include "registry.h"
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
    int keep_witness;
};

/* Images can outlive their original parent, registry and class proof.
 * Only bound (immutable) registries can lend an image. */
typedef struct {
    atomic_size_t refs;
    CvmClass *owned;
    BfClass value;
} Image;

static void drop(Image *image) {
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
    SnosParent *parent;
    size_t count;
    Felt keys[SNOS_MAX_KEYS], hashes[SNOS_MAX_KEYS];
    Image *images[SNOS_MAX_KEYS];
};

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
    for (size_t i = 0; i < r->count; ++i) drop(r->images[i]);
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

static void attach(SnosRegistry *r, const Felt *hash, Image *image) {
    size_t i = r->count++;
    r->keys[i] = *hash;
    r->hashes[i] = image->value.compiled_hash;
    r->images[i] = image;
}

const char *snos_registry_add(SnosRegistry *r, const Felt *hash,
                              struct json_object *casm, int sierra_gas) {
    if (!accepts(r,hash) || !casm || (sierra_gas != 0 && sierra_gas != 1))
        return "invalid, unsorted or already bound class";
    Image *image = calloc(1,sizeof *image);
    if (!image) return "class image allocation failed";
    const char *why = NULL;
    image->owned = snos_load_v2(r->engine,casm,r->pricing,&image->value,&why);
    if (!image->owned) {
        free(image);
        return why ? why : "class compilation failed";
    }
    atomic_init(&image->refs,1);
    image->value.sierra = sierra_gas;
    attach(r,hash,image);
    return NULL;
}

const char *snos_registry_bind(SnosRegistry *r, const SnosInput *input,
                               SnosParent *parent, const struct json_object *proof) {
    if (!r || r->parent || !r->count || !snos_parent_matches(parent,input))
        return "missing or mismatched registry parent";
    if (!snos_class_open(proof,&input->old_root,&input->parent_hash,r->keys,r->hashes,r->count))
        return "class opening mismatch";
    for (size_t i = 0; i < BF_MAX_WORKERS; ++i)
        r->views[i] = (RegistryView){r,i+1,parent,NULL};
    r->parent = parent;
    return NULL;
}

static Image *find_image(const SnosRegistry *r, const Felt *hash) {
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
    Image *image = find_image(r,hash);
    return image ? &image->value : NULL;
}

const char *snos_registry_share(SnosRegistry *dst, const SnosRegistry *src, const Felt *hash) {
    if (!accepts(dst,hash) || !src || dst->engine != src->engine || dst->pricing != src->pricing)
        return "invalid class order or incompatible registry";
    Image *image = find_image(src,hash);
    if (!image) return "class not authenticated in source registry";
    /* Each reference owns a live registry entry. Allocation limits the
     * reference count to much less than SIZE_MAX. */
    atomic_fetch_add_explicit(&image->refs,1,memory_order_relaxed);
    attach(dst,hash,image);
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
    if (c) *c = (SnosChain){r,NULL,first->height-1,0};
    return c;
}

void snos_chain_set_witness(SnosChain *c, int enabled) {
    if (c) c->keep_witness = enabled != 0;
}

void snos_chain_free(SnosChain *c) {
    if (!c) return;
    snos_parent_free(c->current);
    free(c);
}

/* A successful transition stages a private child in next. Even at that
 * point the OS or its host may fail. Retire the parent only on success. */
static const char *step(SnosChain *c, const SnosInput *input, const SnosWorkspace *space,
                        BfSession *session, size_t workers, const SnosProvider *provider,
                        SnosPrepared *job, SnosRun **run, SnosReport *report) {
    if (report) *report = (SnosReport){0};
    if (job) *job = (SnosPrepared){0};
    if (run) *run = NULL;
    if (!job && (!run || !provider)) return "missing output or provider";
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
    const char *err = job ? snos_prepare(input,space,&state,job,report) :
                            snos_block(input,space,&state,provider,run,report);
    if (err || !next) {
        snos_parent_free(next);
        if (job) *job = (SnosPrepared){0};
        if (run && *run) { snos_free(*run); *run = NULL; }
        return err ? err : "no successor state";
    }
    if (job) {
        /* The decoded job is data only. Do not export a borrowed stack
         * context or leave callbacks pointing at a retired parent. */
        job->decoded.request.context = NULL;
        job->decoded.request.read = NULL;
        job->decoded.request.resolve = NULL;
    }
    snos_parent_free(c->current);
    c->current = next;
    c->height = input->height;
    return NULL;
}

const char *snos_chain_prepare(SnosChain *c, const SnosInput *input, const SnosWorkspace *space,
                               BfSession *session, size_t workers, SnosPrepared *out,
                               SnosReport *report) {
    return step(c,input,space,session,workers,NULL,out,NULL,report);
}

const char *snos_chain_block(SnosChain *c, const SnosInput *input, const SnosWorkspace *space,
                             BfSession *session, size_t workers, const SnosProvider *provider,
                             SnosRun **out, SnosReport *report) {
    return step(c,input,space,session,workers,provider,NULL,out,report);
}
