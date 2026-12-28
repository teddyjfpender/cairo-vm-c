#include "snapshot.h"
#include "snapshot_internal.h"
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

int snos_snapshot_header(const char *bytes, size_t n, size_t *classes, size_t *accounts) {
    Json *j = object((Line){bytes,n});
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
    Line line = ((const Line *)ctx)[i];
    return snos_snapshot_class(line.data,line.size,out);
}

const char *snos_snapshot_class(const char *bytes, size_t n, SnosClassSource *out) {
    Json *j = object((Line){bytes,n});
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

const char *snos_snapshot_account(Json *j, const SnosInput *input,
                                  const SnosAccount *previous, int ordered,
                                  const CvmPedersenTable *table, size_t workers, SnosAccount **out) {
    *out = NULL;
    if (!j) return "invalid account record JSON";
    Json *slots = get(j,"keys"), *proof = get(j,"proof"), *flag = NULL;
    int absent = json_object_object_get_ex(j,"absent",&flag);
    Felt address, keys[SNOS_MAX_OPEN_KEYS];
    if (json_object_object_length(j) != 3+absent ||
        (absent && (!json_object_is_type(flag,json_type_boolean) || !json_object_get_boolean(flag))) ||
        !key(get(j,"address"),&address) || !json_object_is_type(slots,json_type_array) ||
        !json_object_is_type(proof,json_type_object)) return "invalid account metadata";
    if (ordered && previous && !increasing(&snos_leaf(previous)->address,&address))
        return "invalid account order";
    size_t n = json_object_array_length(slots);
    if (!n || n > SNOS_MAX_OPEN_KEYS) return "invalid account key count";
    for (size_t i = 0; i < n; ++i)
        if (!key(json_object_array_get_idx(slots,i),keys+i)) return "invalid account key";
    SnosAccount *a = absent ?
        snos_account_absent(proof,&input->old_root,&input->parent_hash,&address,keys,n,table) :
        snos_account_open_parallel(previous,proof,&input->old_root,&input->parent_hash,
                                   &address,keys,n,table,workers);
    if (!a) return "account opening mismatch";
    *out = a;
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
    if (!snos_snapshot_sha(bytes,size,digest) ||
        memcmp(digest,sha256,sizeof digest)) return "snapshot digest mismatch";

    Line remaining = {bytes,size}, first;
    size_t classes, accounts;
    if (!next(&remaining,&first) || !snos_snapshot_header(first.data,first.size,&classes,&accounts)) {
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
        error = snos_snapshot_account(j,input,i ? s->accounts[i-1] : NULL,1,
                                      snos_registry_table(s->registry),workers,s->accounts+i);
        json_object_put(j);
        if (error) { line = classes+3+i; goto done; }
        ++s->count;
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

int snos_snapshot_sha(const void *bytes, size_t n, unsigned char out[32]) {
    unsigned length = 0;
    return EVP_Digest(bytes,n,out,&length,EVP_sha256(),NULL) == 1 && length == 32;
}

static void put32(unsigned char *p, size_t x) {
    for (unsigned i = 0; i < 4; ++i) p[3-i] = (unsigned char)(x >> (8*i));
}

static void put_felt(unsigned char *p, const Felt *x) {
    for (size_t i = 0; i < 32; ++i) p[31-i] = (unsigned char)(x->limb[i/8] >> (8*(i%8)));
}

const char *snos_index_build(const CvmEngine *engine, const SnosInput *input,
                             const void *archive, size_t bytes, const unsigned char sha256[32],
                             size_t workers, unsigned char **out, size_t *size, size_t *failed_line) {
    if (out) *out = NULL;
    if (size) *size = 0;
    if (failed_line) *failed_line = 0;
    if (!out || !size) return "missing index outputs";
    SnosSnapshot *s = NULL;
    const char *err = snos_snapshot_open(engine,input,archive,bytes,sha256,workers,&s,failed_line);
    if (err) return err;
    unsigned char *index = NULL;
    Line rest = {archive,bytes}, row;
    size_t classes, accounts;
    err = "cannot index snapshot";
    if (!next(&rest,&row) || !snos_snapshot_header(row.data,row.size,&classes,&accounts) ||
        accounts != s->count) goto done;
    size_t n = snos_index_size(classes,accounts);
    if (n > SNOS_INDEX_MAX || !(index = malloc(n))) goto done;
    memcpy(index,INDEX_TAG,8);
    put32(index+8,classes);
    put32(index+12,accounts);
    memcpy(index+16,sha256,32);
    unsigned char *p = index+INDEX_HEADER;
    for (size_t i = 0; i < classes+accounts+2; ++i) {
        if (i && !next(&rest,&row)) goto done;
        put32(p,row.size+1);
        if (!snos_snapshot_sha(row.data,row.size+1,p+4)) goto done;
        p += ROW_BYTES;
        if (i && i <= classes) {
            Felt hash, compiled;
            if (!snos_registry_compiled_at(s->registry,i-1,&hash,&compiled)) goto done;
            put_felt(p,&hash);
            put_felt(p+32,&compiled);
            p += 64;
        } else if (i > classes+1) {
            put_felt(p,&snos_leaf(s->accounts[i-classes-2])->address);
            p += 32;
        }
    }
    if (rest.size || p != index+n) goto done;
    *out = index;
    *size = n;
    index = NULL;
    err = NULL;
done:
    free(index);
    snos_snapshot_free(s);
    return err;
}
