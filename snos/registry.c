#include "registry.h"
#include "transition.h"
#include "casm.h"
#include "load_class.h"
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

struct SnosRegistry {
    RegistryView views[BF_MAX_WORKERS];
    const CvmEngine *engine;
    BfPricing pricing;
    CvmPedersenTable *table;
    SnosParent *parent;
    size_t count;
    Felt keys[SNOS_MAX_KEYS], hashes[SNOS_MAX_KEYS];
    CvmClass *owned[SNOS_MAX_KEYS];
    BfClass classes[SNOS_MAX_KEYS];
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
        r->table = cvm_pedersen_table_new();
    }
    return r;
}

void snos_registry_free(SnosRegistry *r) {
    if (!r) return;
    for (size_t i = 0; i < r->count; ++i) cvm_class_destroy(r->owned[i]);
    cvm_pedersen_table_free(r->table);
    free(r);
}

const char *snos_registry_add(SnosRegistry *r, const Felt *hash,
                              struct json_object *casm, int sierra_gas) {
    if (!r || !hash || !casm || r->parent || hash->limb[3] >> 59 ||
        r->count >= SNOS_MAX_KEYS || (sierra_gas != 0 && sierra_gas != 1) ||
        (r->count && cmp(hash,r->keys+r->count-1) <= 0))
        return "invalid, unsorted or already bound class";
    Felt compiled;
    if (!snos_casm_hash_v2(casm,&compiled)) return "invalid CASM for V2 hashing";
    const char *why = NULL;
    BfClass image = {0};
    CvmClass *owned = snos_load_costed(r->engine,casm,r->pricing,&image,&why);
    if (!owned) return why ? why : "class compilation failed";
    image.image = owned;
    image.sierra = sierra_gas;
    image.compiled_hash = image.compiled_hash_v2 = compiled;
    size_t i = r->count++;
    r->keys[i] = *hash;
    r->hashes[i] = compiled;
    r->owned[i] = owned;
    r->classes[i] = image;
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

static const BfClass *lookup(const SnosRegistry *r, const Felt *hash) {
    if (!hash || !r || !r->parent) return NULL;
    size_t lo = 0, hi = r->count;
    while (lo < hi) {
        size_t mid = lo+(hi-lo)/2;
        int c = cmp(hash,r->keys+mid);
        if (!c) return r->classes+mid;
        if (c < 0) hi = mid;
        else lo = mid+1;
    }
    return NULL;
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
        *view->advance = snos_parent_advance(view->parent,input,rows,n,r->table,view->workers);
        if (!*view->advance) err = "cannot authenticate successor state";
    } else {
        Felt root;
        if (!snos_parent_root_parallel(view->parent,rows,n,r->table,view->workers,&root))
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
