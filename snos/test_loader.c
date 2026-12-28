/* Exercise only the public loading and registry interfaces. */
#include "loader.h"
#include <json-c/json.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"test_loader:%d: %s\n",__LINE__,#x); exit(1); \
} } while (0)

static const char casm[] =
    "{\"prime\":\"0x800000000000011000000000000000000000000000000000000000000000001\","
    "\"bytecode\":[\"0x208b7fff7fff7ffe\"],\"hints\":[],"
    "\"entry_points_by_type\":{\"EXTERNAL\":[{\"selector\":\"0x1\",\"offset\":0,"
    "\"builtins\":[]}],\"CONSTRUCTOR\":[],\"L1_HANDLER\":[]}}";

enum Fault { GOOD, IO, MISSING, INVALID, FLAG, HASH, DUPLICATE, DESCENDING, MULTIPLE };
typedef struct {
    enum Fault fault;
    size_t count, workers;
    pthread_t caller;
    atomic_size_t opened, closed, live;
    atomic_int seen[SNOS_MAX_KEYS];
} Source;

static _Thread_local int outstanding;
static const char bad_read[] = "fixture read failed";

static void release(struct json_object *tree, void *ctx) {
    Source *s = ctx;
    CHECK(tree && outstanding == 1);
    outstanding = 0;
    CHECK(atomic_fetch_sub(&s->live,1));
    atomic_fetch_add(&s->closed,1);
}

static const char *read_class(void *ctx, size_t index, SnosClassSource *out) {
    Source *s = ctx;
    CHECK(index < s->count && !atomic_exchange(&s->seen[index],1));
    CHECK(!outstanding && !out->casm && !out->sierra_gas);
    if (s->workers == 1) CHECK(pthread_equal(pthread_self(),s->caller));
    out->hash = (Felt){{index+1}};
    out->sierra_gas = index%2;
    if (index == 2 && s->fault == MISSING) return NULL;

    out->casm = json_tokener_parse(index == 2 && s->fault == INVALID ? "{}" : casm);
    CHECK(out->casm);
    outstanding = 1;
    size_t n = atomic_fetch_add(&s->live,1)+1;
    CHECK(n <= s->workers && n <= 6);
    atomic_fetch_add(&s->opened,1);
    json_object_set_userdata(out->casm,s,release);

    if (index == 2) {
        switch (s->fault) {
        case IO: return bad_read; /* The callback already transferred its tree. */
        case FLAG: out->sierra_gas = 2; break;
        case HASH: out->hash.limb[3] = 1UL<<59; break;
        case DUPLICATE:
        case MULTIPLE: out->hash.limb[0] = 2; break;
        case DESCENDING: out->hash.limb[0] = 1; break;
        default: break;
        }
    }
    /* A later read error must never mask an earlier order error. */
    if (s->fault == MULTIPLE && index == 4) return bad_read;
    return NULL;
}

static void exercise(const CvmEngine *engine, size_t count, size_t workers, enum Fault fault) {
    Source s = {.count=count,.workers=workers,.fault=fault,.caller=pthread_self()};
    SnosRegistry *r = NULL;
    size_t failed = 0;
    const char *err = snos_registry_load(engine,workers == 1 ? BF_PUBLIC_OS : BF_CHAINED_OS,
                                         count,workers,read_class,&s,&r,&failed);
    CHECK(!outstanding && !atomic_load(&s.live) && atomic_load(&s.opened) == atomic_load(&s.closed));
    if (fault != GOOD) {
        CHECK(err && *err && !r && failed == 2);
        for (size_t i = 0; i <= failed; ++i) CHECK(atomic_load(&s.seen[i]));
        if (fault == IO) CHECK(err == bad_read);
        if (fault == MULTIPLE) CHECK(err != bad_read && atomic_load(&s.seen[4]));
        return;
    }
    if (err) fprintf(stderr,"class %zu: %s\n",failed,err);
    CHECK(!err && r && failed == SIZE_MAX && atomic_load(&s.opened) == count);
    CHECK(!snos_registry_clone(r)); /* Successful loading does not confer membership. */
    struct json_object *j = json_tokener_parse(casm);
    Felt hash = {{count}};
    CHECK(j && snos_registry_add(r,&hash,j,0)); /* No duplicate final key. */
    ++hash.limb[0];
    CHECK((snos_registry_add(r,&hash,j,1) != NULL) == (count == SNOS_MAX_KEYS));
    json_object_put(j);
    snos_registry_free(r);
}

static void arguments(const CvmEngine *engine) {
    Source s = {0};
    SnosRegistry *r = NULL;
    size_t failed;
#define BAD(e,p,c,w,fn) do { \
    failed = 0; r = (SnosRegistry *)&s; \
    CHECK(snos_registry_load(e,p,c,w,fn,&s,&r,&failed)); \
    CHECK(!r && failed == SIZE_MAX); \
} while (0)
    BAD(NULL,BF_CHAINED_OS,1,1,read_class);
    BAD(engine,(BfPricing)99,1,1,read_class);
    BAD(engine,BF_CHAINED_OS,0,1,read_class);
    BAD(engine,BF_CHAINED_OS,SNOS_MAX_KEYS+1,1,read_class);
    BAD(engine,BF_CHAINED_OS,1,0,read_class);
    BAD(engine,BF_CHAINED_OS,1,BF_MAX_WORKERS+1,read_class);
    BAD(engine,BF_CHAINED_OS,1,1,NULL);
#undef BAD
    CHECK(snos_registry_load(engine,BF_CHAINED_OS,1,1,read_class,&s,NULL,NULL));
}

int main(void) {
    CvmEngine *engine;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,&engine));
    arguments(engine);
    exercise(engine,1,1,GOOD);
    exercise(engine,9,1,GOOD);
    exercise(engine,3,6,GOOD);
    for (int fault = IO; fault <= MULTIPLE; ++fault) exercise(engine,11,4,fault);
    exercise(engine,SNOS_MAX_KEYS,BF_MAX_WORKERS,GOOD);
    cvm_engine_destroy(engine);
    puts("SNOS class loader bounds, ownership, ordering and rollback passed");
    return 0;
}
