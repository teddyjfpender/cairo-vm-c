#include "snapshot.h"
#include "loader.h"
#include "registry_internal.h"
#include "json_internal.h"
#include <json-c/json.h>
#include <openssl/evp.h>
#include <stdlib.h>
#include <string.h>

typedef struct json_object Json;
typedef struct { const char *data; size_t size; } Line;

struct SnosSnapshot {
    SnosRegistry *registry;
    SnosParent *parent;
    size_t count;
    SnosAccount *accounts[];
};

SnosRegistry *snos_snapshot_registry(SnosSnapshot *s) {
    return s ? s->registry : NULL;
}

void snos_snapshot_free(SnosSnapshot *s) {
    if (!s) return;
    snos_registry_free(s->registry);
    snos_parent_free(s->parent);
    for (size_t i = 0; i < s->count; ++i) snos_account_free(s->accounts[i]);
    free(s);
}

/* Exclude the mandatory delimiter. No row needs a NUL-terminated copy. */
static int next(Line *input, Line *row) {
    size_t n = input->size;
    if (n > SNOS_INPUT_MAX+1) n = SNOS_INPUT_MAX+1;
    const char *lf = memchr(input->data,'\n',n);
    if (!lf || lf == input->data) return 0;
    *row = (Line){input->data,(size_t)(lf-input->data)};
    input->data = lf+1;
    input->size -= row->size+1;
    return 1;
}

static Json *object(Line line) {
    Json *j = snos_json_parse(line.data,line.size);
    if (json_object_is_type(j,json_type_object)) return j;
    json_object_put(j);
    return NULL;
}

static Json *get(Json *j, const char *key) {
    return json_object_object_get(j,key);
}

static const char *text(Json *v) {
    return json_object_is_type(v,json_type_string) ? json_object_get_string(v) : "";
}

static int key(Json *v, Felt *out) {
    const char *s = text(v);
    return !strncmp(s,"0x",2) && json_object_get_string_len(v) <= 66 &&
           felt_parse(out,s) && !(out->limb[3] >> 59);
}

static size_t count(Json *v, size_t limit) {
    if (!json_object_is_type(v,json_type_int)) return 0;
    int64_t n = json_object_get_int64(v);
    return n > 0 && (uint64_t)n <= limit ? (size_t)n : 0;
}

static int header(Line line, size_t *classes, size_t *accounts) {
    Json *j = object(line);
    if (!j) return 0;
    *classes = count(get(j,"classes"),SNOS_MAX_KEYS);
    *accounts = count(get(j,"accounts"),65536);
    int ok = *classes && *accounts && json_object_object_length(j) == 4 &&
             !strcmp(text(get(j,"format")),"snos-parent-v1") &&
             !strcmp(text(get(j,"pricing")),"chained");
    json_object_put(j);
    return ok;
}

static const char *read_class(void *ctx, size_t i, SnosClassSource *out) {
    Json *j = object(((const Line *)ctx)[i]);
    if (!j) return "invalid class record JSON";
    Json *gas = get(j,"sierra"), *casm = get(j,"casm");
    int ok = json_object_object_length(j) == 3 && key(get(j,"hash"),&out->hash) &&
             json_object_is_type(casm,json_type_object) &&
             json_object_is_type(gas,json_type_int) &&
             (json_object_get_int64(gas) == 0 || json_object_get_int64(gas) == 1);
    if (ok) {
        out->sierra_gas = json_object_get_int(gas);
        out->casm = json_object_get(casm);
    }
    json_object_put(j);
    return ok ? NULL : "invalid class metadata";
}

static int increasing(const Felt *a, const Felt *b) {
    for (int i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i];
    return 0;
}

static const char *account(SnosSnapshot *s, const SnosInput *input, Json *j, size_t workers) {
    if (!j) return "invalid account record JSON";
    Json *slots = get(j,"keys"), *proof = get(j,"proof"), *flag = NULL;
    int absent = json_object_object_get_ex(j,"absent",&flag);
    Felt address, keys[SNOS_MAX_OPEN_KEYS];
    if (json_object_object_length(j) != 3+absent ||
        (absent && (!json_object_is_type(flag,json_type_boolean) || !json_object_get_boolean(flag))) ||
        !key(get(j,"address"),&address) || !json_object_is_type(slots,json_type_array) ||
        !json_object_is_type(proof,json_type_object)) return "invalid account metadata";
    const SnosAccount *previous = s->count ? s->accounts[s->count-1] : NULL;
    if (previous && !increasing(&snos_leaf(previous)->address,&address))
        return "invalid account order";
    size_t n = json_object_array_length(slots);
    if (!n || n > SNOS_MAX_OPEN_KEYS) return "invalid account key count";
    for (size_t i = 0; i < n; ++i)
        if (!key(json_object_array_get_idx(slots,i),keys+i)) return "invalid account key";
    const CvmPedersenTable *table = snos_registry_table(s->registry);
    SnosAccount *a = absent ?
        snos_account_absent(proof,&input->old_root,&input->parent_hash,&address,keys,n,table) :
        snos_account_open_parallel(previous,proof,&input->old_root,&input->parent_hash,
                                   &address,keys,n,table,workers);
    if (!a) return "account opening mismatch";
    s->accounts[s->count++] = a;
    return NULL;
}

const char *snos_snapshot_open(const CvmEngine *engine, const SnosInput *input,
                               const void *bytes, size_t size, const unsigned char sha256[32],
                               size_t workers, SnosSnapshot **out, size_t *failed_line) {
    if (out) *out = NULL;
    if (failed_line) *failed_line = 0;
    if (!out || !engine || !input || input->height < 10 || !felt_valid(&input->parent_hash) ||
        !felt_valid(&input->old_root) || !bytes || !size || size > (1UL<<30) ||
        !sha256 || !workers || workers > BF_MAX_WORKERS) return "invalid snapshot arguments";
    unsigned char digest[32];
    unsigned length;
    if (EVP_Digest(bytes,size,digest,&length,EVP_sha256(),NULL) != 1 || length != sizeof digest ||
        memcmp(digest,sha256,sizeof digest)) return "snapshot digest mismatch";

    Line remaining = {bytes,size}, first;
    size_t classes, accounts;
    if (!next(&remaining,&first) || !header(first,&classes,&accounts)) {
        if (failed_line) *failed_line = 1;
        return "invalid snapshot header";
    }
    /* Bounds established by the header. Index before compilation so a
     * truncated or extended archive cannot schedule work on a prefix. */
    size_t rows = classes+1+accounts;
    Line *lines = malloc(rows*sizeof *lines);
    if (!lines) return "snapshot index allocation failed";
    SnosSnapshot *s = NULL;
    const char *error = "invalid or missing snapshot record";
    size_t line = 0;
    for (size_t i = 0; i < rows; ++i) {
        if (!next(&remaining,lines+i)) { line = i+2; goto done; }
    }
    if (remaining.size) {
        line = rows+2;
        error = "extra snapshot record";
        goto done;
    }

    s = calloc(1,sizeof *s+accounts*sizeof *s->accounts);
    if (!s) { error = "snapshot allocation failed"; goto done; }
    size_t failed;
    error = snos_registry_load(engine,BF_CHAINED_OS,classes,workers,read_class,lines,
                               &s->registry,&failed);
    if (error) {
        if (failed != SIZE_MAX) line = failed+2;
        goto done;
    }
    for (size_t i = 0; i < accounts; ++i) {
        Json *j = object(lines[classes+1+i]);
        error = account(s,input,j,workers);
        json_object_put(j);
        if (error) { line = classes+3+i; goto done; }
    }
    s->parent = snos_parent_create(input,s->accounts,accounts);
    if (!s->parent) { error = "snapshot parent creation failed"; goto done; }
    /* Open the class proof last so it never coexists with a CASM tree
     * or an account JSON tree. The registry borrows the verified parent. */
    Json *proof = object(lines[classes]);
    error = snos_registry_bind(s->registry,input,s->parent,proof);
    json_object_put(proof);
    if (error) line = classes+2;
done:
    free(lines);
    if (error) snos_snapshot_free(s);
    else *out = s;
    if (failed_line) *failed_line = line;
    return error;
}
