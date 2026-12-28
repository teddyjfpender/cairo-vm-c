#include "loader.h"
#include "registry_internal.h"
#include <json-c/json.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

enum { MAX_ACTIVE = 6 };

typedef struct {
    Felt hash;
    SnosImage *image;
    const char *error;
} Staged;

typedef struct {
    const SnosRegistry *registry;
    SnosClassRead read;
    void *ctx;
    Staged *staged;
    size_t count;
    atomic_size_t next, finished;
    atomic_int stop;
} Queue;

static void *compile(void *ctx) {
    Queue *q = ctx;
    while (!atomic_load_explicit(&q->stop,memory_order_relaxed)) {
        size_t i = atomic_fetch_add_explicit(&q->next,1,memory_order_relaxed);
        if (i >= q->count) break;
        /* No cancellation between claiming i and recording its result.
         * Thus all indices preceding a failure are always available. */
        Staged *s = q->staged+i;
        SnosClassSource source = {0};
        s->error = q->read(q->ctx,i,&source);
        if (!s->error) {
            s->hash = source.hash;
            s->error = snos_registry_stage(q->registry,&s->hash,source.casm,
                                            source.sierra_gas,&s->image);
        }
        if (s->error) atomic_store_explicit(&q->stop,1,memory_order_relaxed);
        if (source.casm) json_object_put(source.casm);
    }
    atomic_fetch_add(&q->finished,1);
    return NULL;
}

const char *snos_registry_load(const CvmEngine *engine, BfPricing pricing,
                               size_t count, size_t workers, SnosClassRead read,
                               void *ctx, SnosRegistry **out, size_t *failed_index) {
    if (failed_index) *failed_index = SIZE_MAX;
    if (out) *out = NULL;
    if (!out || !engine || !read || !count || count > SNOS_MAX_KEYS ||
        !workers || workers > BF_MAX_WORKERS ||
        (pricing != BF_CHAINED_OS && pricing != BF_PUBLIC_OS))
        return "invalid class loader arguments";

    SnosRegistry *r = snos_registry_new(engine,pricing);
    if (!r) return "class registry allocation failed";
    Staged *staged = calloc(count,sizeof *staged);
    if (!staged) {
        snos_registry_free(r);
        return "class staging allocation failed";
    }
    Queue q = {.registry=r,.read=read,.ctx=ctx,.staged=staged,.count=count};
    if (workers > MAX_ACTIVE) workers = MAX_ACTIVE;
    if (workers > count) workers = count;
    pthread_t threads[MAX_ACTIVE-1];
    size_t started = 0;
    while (started+1 < workers && !atomic_load(&q.stop)) {
        if (pthread_create(threads+started,NULL,compile,&q)) break;
        ++started;
    }
    compile(&q);
    const char *error = NULL;
    for (size_t i = 0; i < started; ++i)
        if (pthread_join(threads[i],NULL)) error = "class loader worker join failed";
    /* Even on join failure, never release memory a worker still uses. */
    while (atomic_load(&q.finished) < started+1) {}

    /* Only the coordinator mutates the private registry. Ordered attachment
     * also resolves competing diagnostics deterministically by input index. */
    for (size_t i = 0; i < count; ++i) {
        Staged *s = staged+i;
        if (!error) {
            error = s->error;
            if (!error) error = snos_registry_attach(r,&s->hash,s->image);
            if (!error) s->image = NULL;
            else if (failed_index) *failed_index = i;
        }
        if (s->image) snos_image_drop(s->image);
    }
    free(staged);
    if (error) snos_registry_free(r);
    else *out = r;
    return error;
}
