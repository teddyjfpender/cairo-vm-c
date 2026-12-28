#include "registry.h"
#include "casm.h"
#include "load_class.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    SnosRegistry *registry;
    size_t workers;
} RegistryView;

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
        for (size_t i = 0; i < BF_MAX_WORKERS; ++i)
            r->views[i] = (RegistryView){r,i+1};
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
    const SnosRegistry *r = ((RegistryView *)ctx)->registry;
    if (!r || !r->parent || !out || !address) return 0;
    if (space != BF_COMPILED_HASH && space != BF_DECLARED)
        return snos_parent_read(r->parent,space,address,key,out);
    const BfClass *image = lookup(r,address);
    if (!image || key) return 0;
    *out = space == BF_DECLARED ? (Felt){{1}} : image->compiled_hash;
    return 1;
}

static int class_check(void *ctx, const SnosInput *input,
                       const Felt *hash, const Felt *expected) {
    const SnosRegistry *r = ctx;
    const BfClass *image = lookup(r,hash);
    return image && snos_parent_matches(r->parent,input) &&
           !cmp(&image->compiled_hash,expected);
}

static const char *verify(void *ctx, const SnosInput *input, const SnosCapture *capture) {
    const RegistryView *view = ctx;
    if (!view) return "missing registry";
    SnosRegistry *r = view->registry;
    const char *err = snos_parent_check_reads(r->parent,input,capture,class_check,r,NULL);
    return err ? err : snos_parent_check_parallel(r->parent,input,capture,r->table,view->workers);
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
