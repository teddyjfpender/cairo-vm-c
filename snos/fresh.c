/* Fresh SN_MAIN input collection for the block executor and OS hint host. */
#define _POSIX_C_SOURCE 200809L
#include "fresh.h"
#include "json_internal.h"
#include "poseidon.h"
#ifdef SNOS_PATRICIA
#include "patricia.h"
#include "account.h"
#endif

#include <curl/curl.h>
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct json_object Json;
enum { CHAIN, PARENT, HEADER, RECEIPTS, UPDATE, BEFORE, AFTER, HISTORY, CALLS = HISTORY + 9, ALIAS = CALLS, COUNTER, WITH_ALIAS };

static Json *get(Json *obj, const char *key) {
    if (!json_object_is_type(obj, json_type_object)) return NULL;
    return json_object_object_get(obj, key);
}

static const char *str(Json *value) {
    if (!json_object_is_type(value, json_type_string)) return "";
    const char *s = json_object_get_string(value);
    return s && strlen(s) == (size_t)json_object_get_string_len(value) ? s : "";
}

static int number(const char *s, Felt *out) {
    return !strncmp(s, "0x", 2) && strlen(s) <= 66 && felt_parse(out, s);
}

static int equal(const Felt *a, const Felt *b) {
    return !memcmp(a->limb, b->limb, sizeof a->limb);
}

static int matches(Json *value, const Felt *want) {
    Felt actual;
    return number(str(value), &actual) && equal(&actual, want);
}

/* A duplicate field can silently disappear during parsing. Count colons
 * outside strings on the wire and compare to the number of fields left.
 * Disallow NUL (including escaped NUL) and bound work before DOM allocation. */
static int scan(const char *p, size_t n, size_t *fields) {
    size_t tokens = 0;
    int quoted = 0;
    *fields = 0;
    for (size_t i = 0; i < n; ++i) {
        if (!p[i]) return 0;
        if (quoted && p[i] == '\\') {
            if (++i >= n || !p[i] || (n-i >= 5 && !memcmp(p+i, "u0000", 5))) return 0;
        } else if (p[i] == '"') {
            quoted = !quoted;
        } else if (!quoted) {
            if (p[i] == ':') ++*fields;
            if (strchr(":,[{", p[i]) && ++tokens > 524288) return 0;
        }
    }
    return !quoted;
}

static size_t count_fields(Json *v) {
    size_t total = 0;
    if (json_object_is_type(v, json_type_object)) {
        json_object_object_foreach(v, key, child) {
            (void)key;
            total += 1 + count_fields(child);
        }
    } else if (json_object_is_type(v, json_type_array)) {
        size_t n = json_object_array_length(v);
        for (size_t i = 0; i < n; ++i)
            total += count_fields(json_object_array_get_idx(v, i));
    }
    return total;
}

Json *snos_json_parse(const char *p, size_t n) {
    size_t fields;
    if (!p || !n || n > SNOS_INPUT_MAX || !scan(p, n, &fields)) return NULL;
    struct json_tokener *tok = json_tokener_new_ex(64);
    if (!tok) return NULL;
    json_tokener_set_flags(tok, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    Json *batch = json_tokener_parse_ex(tok, p, (int)n);
    int ok = json_tokener_get_error(tok) == json_tokener_success &&
             json_tokener_get_parse_end(tok) == n && count_fields(batch) == fields;
    json_tokener_free(tok);
    if (!ok) { json_object_put(batch); return NULL; }
    return batch;
}

static int unpack(Json *batch, Json **v) {
    if (!json_object_is_type(batch, json_type_array)) return 0;
    size_t count = json_object_array_length(batch);
    if (count != CALLS && count != WITH_ALIAS) return 0;
    for (size_t i = 0; i < count; ++i) {
        Json *item = json_object_array_get_idx(batch, i), *error;
        Json *id = get(item, "id");
        if (!json_object_is_type(id, json_type_int) ||
            strcmp(str(get(item, "jsonrpc")), "2.0") ||
            json_object_object_get_ex(item, "error", &error)) return 0;
        int64_t k = json_object_get_int64(id);
        if (k < 0 || (size_t)k >= count || v[k] || !(v[k] = get(item, "result"))) return 0;
    }
    return !strcmp(str(v[CHAIN]), "0x534e5f4d41494e");
}

static int accepted(Json *b, uint32_t height) {
    Json *n = get(b, "block_number");
    const char *s = str(get(b, "status"));
    return json_object_is_type(n, json_type_int) && json_object_get_int64(n) == height &&
           (!strcmp(s, "ACCEPTED_ON_L1") || !strcmp(s, "ACCEPTED_ON_L2"));
}

/* Modern SN_MAIN uses Poseidon hash_many([STARKNET_STATE_V0, contracts,
 * classes]). Absorb two words at a time, with a final one for padding. */
static int roots(Json *proof, const Felt *block_hash, const Felt *root) {
    Json *g = get(proof, "global_roots");
    Felt state[3] = {0}, classes, one = {{1,0,0,0}};
    if (!matches(get(g, "block_hash"), block_hash) ||
        !number(str(get(g, "contracts_tree_root")), state+1) ||
        !number(str(get(g, "classes_tree_root")), &classes) ||
        !felt_parse(state, "0x535441524b4e45545f53544154455f5630") ||
        !cvm_poseidon(state, state)) return 0;
    felt_add(state, state, &classes);
    felt_add(state+1, state+1, &one);
    return cvm_poseidon(state, state) && equal(state, root);
}

static int compare_felts(const void *a, const void *b) {
    const Felt *x = a, *y = b;
    return memcmp(x->limb, y->limb, sizeof x->limb);
}

static int transaction_order(Json *hashes, Json *pairs) {
    if (!json_object_is_type(hashes, json_type_array) ||
        !json_object_is_type(pairs, json_type_array)) return 0;
    size_t n = json_object_array_length(pairs);
    if (n != json_object_array_length(hashes) || n > 65536) return 0;
    if (!n) return 1;
    Felt *ids = malloc(n * sizeof *ids);
    if (!ids) return 0;
    int ok = 0;
    for (size_t i = 0; i < n; ++i) {
        Json *pair = json_object_array_get_idx(pairs, i);
        Json *tx = get(pair, "transaction"), *receipt = get(pair, "receipt"), *h;
        const char *type = str(get(tx, "type"));
        const char *status = str(get(receipt, "execution_status"));
        if (!*type || strcmp(type, str(get(receipt, "type"))) ||
            (strcmp(status, "SUCCEEDED") && strcmp(status, "REVERTED")) ||
            !number(str(json_object_array_get_idx(hashes, i)), ids+i) ||
            !matches(get(receipt, "transaction_hash"), ids+i) ||
            (json_object_object_get_ex(tx, "transaction_hash", &h) &&
             !matches(h, ids+i))) goto done;
    }
    qsort(ids, n, sizeof *ids, compare_felts);
    for (size_t i = 1; i < n; ++i)
        if (equal(ids+i-1, ids+i)) goto done;
    ok = 1;
done:
    free(ids);
    return ok;
}

static int diff_shape(Json *diff) {
    static const char *const arrays[] = {
        "storage_diffs", "deprecated_declared_classes", "declared_classes",
        "deployed_contracts", "replaced_classes", "nonces"
    };
    for (size_t i = 0; i < sizeof arrays / sizeof *arrays; ++i)
        if (!json_object_is_type(get(diff, arrays[i]), json_type_array)) return 0;
    Json *changes = get(diff, "storage_diffs");
    Felt f;
    for (size_t i = 0; i < json_object_array_length(changes); ++i) {
        Json *c = json_object_array_get_idx(changes, i);
        Json *entries = get(c, "storage_entries");
        if (!number(str(get(c, "address")), &f) ||
            !json_object_is_type(entries, json_type_array)) return 0;
        for (size_t j = 0; j < json_object_array_length(entries); ++j) {
            Json *entry = json_object_array_get_idx(entries, j);
            if (!number(str(get(entry, "key")), &f) ||
                !number(str(get(entry, "value")), &f)) return 0;
        }
    }
    return 1;
}

static const char *validate(SnosInput *s, const Felt *pin) {
    Json *v[WITH_ALIAS] = {0};
    if (!unpack(s->batch, v)) return "incomplete SN_MAIN RPC batch";
    s->parent = v[PARENT];
    s->block = v[RECEIPTS];
    s->transactions = get(s->block, "transactions");
    s->state_diff = get(v[UPDATE], "state_diff");
    s->alias_proof = v[ALIAS];
    if (s->alias_proof && !number(str(v[COUNTER]), &s->alias_counter))
        return "invalid alias counter response";
    s->before = v[BEFORE];
    s->after = v[AFTER];
    if (!accepted(s->parent, s->height-1) ||
        !number(str(get(s->parent, "block_hash")), &s->parent_hash) ||
        !number(str(get(s->parent, "new_root")), &s->old_root))
        return "invalid parent block";
    if (!accepted(s->block, s->height) || !accepted(v[HEADER], s->height) ||
        !number(str(get(s->block, "block_hash")), &s->block_hash) ||
        (pin && !equal(&s->block_hash, pin)) ||
        !number(str(get(s->block, "new_root")), &s->new_root) ||
        !matches(get(s->block, "parent_hash"), &s->parent_hash) ||
        !matches(get(v[HEADER], "parent_hash"), &s->parent_hash) ||
        !matches(get(v[HEADER], "block_hash"), &s->block_hash) ||
        !matches(get(v[HEADER], "new_root"), &s->new_root))
        return "block number, acceptance, parent link or block hash mismatch";
    if (!matches(get(v[UPDATE], "block_hash"), &s->block_hash) ||
        !matches(get(v[UPDATE], "old_root"), &s->old_root) ||
        !matches(get(v[UPDATE], "new_root"), &s->new_root) ||
        !diff_shape(s->state_diff)) return "invalid state update";
    if (!roots(s->before, &s->parent_hash, &s->old_root) ||
        !roots(s->after, &s->block_hash, &s->new_root))
        return "global roots fail block binding or Poseidon state commitment";
    if (!transaction_order(get(v[HEADER], "transactions"), s->transactions))
        return "transaction hashes and receipts disagree";
    s->count = json_object_array_length(s->transactions);
    Felt history;
    if (!number(str(get(s->parent, "parent_hash")), &history)) return "missing ancestor";
    for (unsigned i = HISTORY; i < CALLS; ++i) {
        if (!accepted(v[i], s->height - 2 - (i-HISTORY)) ||
            !matches(get(v[i], "block_hash"), &history) ||
            (i+1 < CALLS && !number(str(get(v[i], "parent_hash")), &history)))
            return "block hash history mismatch";
    }
    s->historical_hash = history;
    return NULL;
}

#ifdef SNOS_PATRICIA
const char *snos_input_empty(const SnosInput *s) {
    return snos_input_empty_with_table(s,NULL);
}

const char *snos_input_empty_with_table(const SnosInput *s, const CvmPedersenTable *table) {
    if (!s || !s->batch || s->height < 10 || s->count)
        return "expected a parsed block with zero transactions";
    /* Reject additional state changes, including extension fields. */
    Json *diff = s->state_diff;
    json_object_object_foreach(diff, name, changes) {
        if (!strcmp(name, "storage_diffs")) continue;
        if (!json_object_is_type(changes, json_type_array) || json_object_array_length(changes))
            return "unexpected state changes in empty block";
    }
    Json *writes = get(diff, "storage_diffs");
    if (json_object_array_length(writes) != 1) return "expected one changed contract";
    Json *contract = json_object_array_get_idx(writes, 0);
    Json *entries = get(contract, "storage_entries");
    Felt system = {{1,0,0,0}}, key = {{s->height-10,0,0,0}};
    if (json_object_object_length(contract) != 2 ||
        !matches(get(contract, "address"), &system) ||
        json_object_array_length(entries) != 1) return "expected one system storage write";
    Json *write = json_object_array_get_idx(entries, 0);
    if (json_object_object_length(write) != 2 ||
        !matches(get(write, "key"), &key) ||
        !matches(get(write, "value"), &s->historical_hash))
        return "buffered block hash differs from ancestor";
    if (!snos_empty_transition_with_table(s->before, &s->old_root, &s->new_root,
                                          s->height, &s->historical_hash, &s->parent_hash, table))
        return "could not derive child root from parent Patricia proof";
    return NULL;
}
#endif

void snos_input_close(SnosInput *input) {
    if (input) {
        json_object_put(input->batch);
        memset(input, 0, sizeof *input);
    }
}

const char *snos_input_parse(SnosInput *out, uint32_t height, const Felt *hash,
                             const char *bytes, size_t length) {
    if (!out) return "missing output";
    memset(out, 0, sizeof *out);
    if (height < 10) return "height must be at least ten";
    SnosInput tmp = { .height = height, .batch = snos_json_parse(bytes, length) };
    if (!tmp.batch) return "invalid, ambiguous or oversized RPC JSON";
    const char *error = validate(&tmp, hash);
    if (error) snos_input_close(&tmp);
    else *out = tmp;
    return error;
}

typedef struct { char *data; size_t size, capacity; } Buffer;

static size_t receive(char *p, size_t size, size_t count, void *ctx) {
    Buffer *b = ctx;
    if (!size || count > (SNOS_INPUT_MAX - b->size) / size) return 0;
    size_t n = size * count;
    if (!n) return 0;
    if (n + b->size > b->capacity) {
        size_t cap = b->capacity ? b->capacity : 65536;
        while (cap < b->size + n) cap *= 2;
        char *r = realloc(b->data, cap);
        if (!r) return 0;
        b->data = r;
        b->capacity = cap;
    }
    memcpy(b->data + b->size, p, n);
    b->size += n;
    return n;
}

static int request(char *q, size_t size, uint32_t height, int aliases) {
    static const char *const methods[CALLS] = {
        "chainId", "getBlockWithTxHashes", "getBlockWithTxHashes",
        "getBlockWithReceipts", "getStateUpdate", "getStorageProof", "getStorageProof"
    };
    char prior[192];
    int written = snprintf(prior, sizeof prior,
        ",\"class_hashes\":[],\"contract_addresses\":[\"0x1\"],"
        "\"contracts_storage_keys\":[{\"contract_address\":\"0x1\","
        "\"storage_keys\":[\"0x%lx\"]}]", (unsigned long)height - 10);
    if (written < 0 || (size_t)written >= sizeof prior) return 0;
    const char *probe = ",\"class_hashes\":[],\"contract_addresses\":[\"0x1\"],"
                        "\"contracts_storage_keys\":[]";
    size_t used = 0;
    for (unsigned i = 0; i < CALLS; ++i) {
        char params[256] = "[]";
        if (i != CHAIN) {
            unsigned long h = i >= HISTORY ? height - 2 - (i-HISTORY) :
                              height - (i == PARENT || i == BEFORE);
            int len = snprintf(params, sizeof params, "{\"block_id\":{\"block_number\":%lu}%s}",
                               h, i == BEFORE ? prior : i == AFTER ? probe : "");
            if (len < 0 || (size_t)len >= sizeof params) return 0;
        }
        int len = snprintf(q + used, size-used,
            "%c{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"starknet_%s\",\"params\":%s}%s",
            i ? ',' : '[', i, methods[i >= HISTORY ? HEADER : i], params, i == CALLS-1 && !aliases ? "]" : "");
        if (len < 0 || (size_t)len >= size-used) return 0;
        used += (size_t)len;
    }
    if (aliases) {
        int n = snprintf(q+used, size-used,
            ",{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"starknet_getStorageProof\","
            "\"params\":{\"block_id\":{\"block_number\":%u},\"class_hashes\":[],"
            "\"contract_addresses\":[\"0x2\"],\"contracts_storage_keys\":["
            "{\"contract_address\":\"0x2\",\"storage_keys\":[\"0x0\"]}]}},"
            "{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"starknet_getStorageAt\","
            "\"params\":{\"block_id\":{\"block_number\":%u},\"contract_address\":\"0x2\","
            "\"key\":\"0x0\"}}]", ALIAS, height-1, COUNTER, height-1);
        if (n < 0 || (size_t)n >= size-used) return 0;
    }
    return 1;
}

static const char *post_batch(CURL **connection, const char *q, char **bytes, size_t *length) {
    if (!*connection) *connection = curl_easy_init();
    CURL *curl = *connection;
    struct curl_slist *headers = curl_slist_append(NULL, "Content-Type: application/json");
    Buffer b = {0};
    long status = 0;
    const char *err = "SN_MAIN request setup failed";
    if (!curl || !headers ||
        curl_easy_setopt(curl, CURLOPT_URL, "https://mainnet.nodes.starknet.org/rpc/v0_10") ||
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, q) ||
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers) ||
        curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "") ||
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L) ||
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 90L) ||
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L) ||
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive) ||
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &b)) goto finish;
    CURLcode result = curl_easy_perform(curl);
    if (result != CURLE_OK) { err = curl_easy_strerror(result); goto finish; }
    if (curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status) || status != 200 || !b.size) {
        err = "SN_MAIN HTTP response failed or empty";
        goto finish;
    }
    *bytes = b.data;
    *length = b.size;
    b.data = NULL;
    err = NULL;
finish:
    free(b.data);
    /* Detach borrowed request, callback and header pointers. Keep the
     * connection and DNS cache for any follow-up batch of sibling paths. */
    if (curl) curl_easy_reset(curl);
    curl_slist_free_all(headers);
    return err;
}

static const char *post(const char *q, char **bytes, size_t *length) {
    CURL *curl = NULL;
    const char *err = post_batch(&curl,q,bytes,length);
    if (curl) curl_easy_cleanup(curl);
    return err;
}

static const char *fetch(uint32_t height, char **bytes, size_t *length, int aliases) {
    if (!bytes || !length) return "missing RPC output";
    *bytes = NULL;
    *length = 0;
    char q[8192];
    if (height < 10 || !request(q, sizeof q, height, aliases)) return "invalid request";
    return post(q,bytes,length);
}

#ifdef SNOS_PATRICIA
enum { QUERY_BYTES = 1024+SNOS_MAX_KEYS*(FELT_HEX_SIZE+3) };
#ifndef SNOS_ACCOUNT_BATCH
#define SNOS_ACCOUNT_BATCH 16
#endif
_Static_assert(SNOS_ACCOUNT_BATCH >= 1 && SNOS_ACCOUNT_BATCH <= 16, "account batch limit");
static const char *account_query(char *q, size_t limit, size_t id, const SnosInput *s,
                                 const Felt *address, const Felt *keys, size_t count) {
    if (!s || !s->batch || !address || address->limb[3] >> 59 ||
        !keys || !count || count > SNOS_MAX_KEYS) return "invalid account query";
    char addr[FELT_HEX_SIZE], parent[FELT_HEX_SIZE], key[FELT_HEX_SIZE];
    felt_hex(addr,address);
    felt_hex(parent,&s->parent_hash);
    int n = snprintf(q,limit,
        "{\"jsonrpc\":\"2.0\",\"id\":%zu,\"method\":\"starknet_getStorageProof\","
        "\"params\":{\"block_id\":{\"block_hash\":\"%s\"},\"class_hashes\":[],"
        "\"contract_addresses\":[\"%s\"],\"contracts_storage_keys\":["
        "{\"contract_address\":\"%s\",\"storage_keys\":[",id,parent,addr,addr);
    if (n < 0 || (size_t)n >= limit) return "invalid account request";
    size_t used = (size_t)n;
    for (size_t i = 0; i < count; ++i) {
        if (keys[i].limb[3] >> 59) return "key exceeds tree height";
        if (i) {
            int k = 3;
            while (k >= 0 && keys[i].limb[k] == keys[i-1].limb[k]) --k;
            if (k < 0 || keys[i].limb[k] < keys[i-1].limb[k]) return "keys must increase";
        }
        felt_hex(key,keys+i);
        n = snprintf(q+used,limit-used,"%s\"%s\"",i ? "," : "",key);
        if (n < 0 || (size_t)n >= limit-used) return "key list too long";
        used += (size_t)n;
    }
    if (limit-used < sizeof "]}]}}") return "request too long";
    memcpy(q+used,"]}]}}",sizeof "]}]}}");
    return NULL;
}

const char *snos_account_fetch(const SnosInput *s, const Felt *address, const Felt *keys,
                               size_t count, const CvmPedersenTable *table, SnosAccount **out) {
    if (!out) return "missing account output";
    *out = NULL;
    char q[QUERY_BYTES];
    const char *err = account_query(q,sizeof q,1,s,address,keys,count);
    if (err) return err;
    char *bytes = NULL;
    size_t length = 0;
    err = post(q,&bytes,&length);
    if (err) return err;
    Json *rpc = snos_json_parse(bytes,length), *id = get(rpc,"id"), *error;
    free(bytes);
    if (json_object_is_type(id,json_type_int) && json_object_get_int64(id)==1 &&
        !strcmp(str(get(rpc,"jsonrpc")),"2.0") &&
        !json_object_object_get_ex(rpc,"error",&error))
        *out = snos_account_open(get(rpc,"result"),&s->old_root,&s->parent_hash,
                                 address,keys,count,table);
    json_object_put(rpc);
    return *out ? NULL : "missing or invalid account multiproof";
}

/* Keep the RPC delta separate from Blockifier's independently computed
 * journal. This pass authenticates the advertised changes under the two
 * supplied headers. It cannot infer any additional contract reads. */
enum { MAX_ACCOUNTS = 256, MAX_CHANGES = 16384 };

static int order_field(Felt a, Felt b) {
    for (int i = 3; i >= 0; --i)
        if (a.limb[i] != b.limb[i]) return a.limb[i] < b.limb[i] ? -1 : 1;
    return 0;
}

static int delta_order(const void *a, const void *b) {
    const SnosChange *x = a, *y = b;
    int diff = order_field(x->address,y->address);
    if (diff) return diff;
    if (x->nonce != y->nonce) return x->nonce-y->nonce;
    return order_field(x->key,y->key);
}

void snos_delta_free(SnosDelta *d) {
    if (!d) return;
    snos_parent_free(d->parent);
    for (size_t i = 0; i < d->count; ++i) snos_account_free(d->accounts[i]);
    free(d->accounts);
    free(d->changes);
    free(d);
}

static const char *delta_rows(Json *diff, SnosDelta *d) {
    Json *groups = get(diff,"storage_diffs"), *nonces = get(diff,"nonces");
    if (!diff_shape(diff)) return "malformed state diff";
    json_object_object_foreach(diff,name,list) {
        if (!strcmp(name,"storage_diffs") || !strcmp(name,"nonces")) continue;
        if ((strcmp(name,"deployed_contracts") && strcmp(name,"replaced_classes") &&
             strcmp(name,"declared_classes") && strcmp(name,"deprecated_declared_classes") &&
             strcmp(name,"migrated_compiled_classes")) ||
            !json_object_is_type(list,json_type_array) || json_object_array_length(list))
            return "unsupported class or extension changes";
    }
    size_t ng = json_object_array_length(groups), nn = json_object_array_length(nonces);
    if (ng > MAX_ACCOUNTS || nn > MAX_ACCOUNTS) return "too many changed accounts";
    Felt seen[MAX_ACCOUNTS];
    size_t total = nn;
    for (size_t i = 0; i < ng; ++i) {
        Json *group = json_object_array_get_idx(groups,i);
        size_t len = json_object_array_length(get(group,"storage_entries"));
        if (!len || len > SNOS_MAX_KEYS || len > MAX_CHANGES-total ||
            json_object_object_length(group)!=2 ||
            !number(str(get(group,"address")),seen+i)) return "invalid storage group";
        for (size_t j = 0; j < i; ++j)
            if (equal(seen+i,seen+j)) return "duplicate storage group";
        total += len;
    }
    if (!total) return "missing state changes";
    d->changes = calloc(total,sizeof *d->changes);
    d->accounts = calloc(ng+nn < MAX_ACCOUNTS ? ng+nn : MAX_ACCOUNTS,sizeof *d->accounts);
    if (!d->changes || !d->accounts) return "cannot allocate state delta";
    for (size_t i = 0; i < ng; ++i) {
        Json *entries = get(json_object_array_get_idx(groups,i),"storage_entries");
        for (size_t j = 0; j < json_object_array_length(entries); ++j) {
            Json *e = json_object_array_get_idx(entries,j);
            SnosChange *c = d->changes+d->writes++;
            c->address = seen[i];
            if (json_object_object_length(e)!=2 || !number(str(get(e,"key")),&c->key) ||
                !number(str(get(e,"value")),&c->after)) return "invalid storage entry";
        }
    }
    for (size_t i = 0; i < nn; ++i) {
        Json *nonce = json_object_array_get_idx(nonces,i);
        SnosChange *c = d->changes+d->writes++;
        c->nonce = 1;
        if (!json_object_is_type(nonce,json_type_object) || json_object_object_length(nonce)!=2 ||
            !number(str(get(nonce,"contract_address")),&c->address) ||
            !number(str(get(nonce,"nonce")),&c->after)) return "invalid nonce entry";
    }
    qsort(d->changes,total,sizeof *d->changes,delta_order);
    for (size_t i = 1; i < total; ++i)
        if (!delta_order(d->changes+i-1,d->changes+i)) return "duplicate write";
    return NULL;
}

/* One bounded response at a time. Bind each response id to its requested
 * address, keys, parent hash and old root. Never rely on RPC order. */
typedef struct {
    size_t slot, n;
    Felt address, keys[SNOS_MAX_KEYS];
} Probe;

/* Embedded-only calls pass NULL. A non-NULL replay array selects the
 * offline path, including when the array is empty. A recording retains
 * the exact response arrays in request order, never trusted leaf values. */
typedef struct {
    CURL *connection;
    Buffer *capture;
    Json *replay;
    size_t next, width;
} ProofSource;

static const char *proof_batch(const SnosInput *s, SnosDelta *d, Probe *probes,
                               size_t n, ProofSource *src, Json **out) {
    if (src->replay) {
        if (src->next >= json_object_array_length(src->replay)) return "missing saved proof batch";
        *out = json_object_get(json_object_array_get_idx(src->replay,src->next++));
        return NULL;
    }
    size_t room = 2;
    for (size_t i = 0; i < n; ++i)
        room += 1025 + probes[i].n*(FELT_HEX_SIZE+3);
    char *q = malloc(room);
    if (!q) return "cannot allocate proof batch";
    size_t used = 0;
    for (size_t i = 0; i < n; ++i) {
        q[used++] = i ? ',' : '[';
        Probe *p = probes+i;
        const char *err = account_query(q+used,room-used-1,i+1,s,&p->address,p->keys,p->n);
        if (err) { free(q); return err; }
        used += strlen(q+used);
    }
    q[used++] = ']';
    q[used] = 0;
    char *bytes = NULL;
    size_t length = 0;
    const char *err = post_batch(&src->connection,q,&bytes,&length);
    free(q);
    if (err) return err;
    if (src->capture && ((d->batches && receive(",",1,1,src->capture) != 1) ||
                         receive(bytes,1,length,src->capture) != length)) {
        free(bytes);
        return "proof recording exceeds byte budget";
    }
    ++d->batches;
    d->requests += n;
    *out = snos_json_parse(bytes,length);
    free(bytes);
    return NULL;
}

static const char *query_batch(const SnosInput *s, SnosDelta *d, Probe *probes,
                               size_t n, const CvmPedersenTable *table, ProofSource *src) {
    Json *batch = NULL;
    Json *results[16] = {0};
    if (!src || !n || n > sizeof results / sizeof results[0]) return "invalid proof query count";
    const char *err = proof_batch(s,d,probes,n,src,&batch);
    if (err) return err;
    err = "missing or malformed proof batch";
    if (!json_object_is_type(batch,json_type_array) || json_object_array_length(batch) != n)
        goto done;
    for (size_t i = 0; i < n; ++i) {
        Json *r = json_object_array_get_idx(batch,i), *id = get(r,"id"), *error;
        if (!json_object_is_type(id,json_type_int) ||
            ((src->capture || src->replay) && json_object_object_length(r) != 3) ||
            strcmp(str(get(r,"jsonrpc")),"2.0") ||
            json_object_object_get_ex(r,"error",&error)) goto done;
        int64_t index = json_object_get_int64(id);
        if (index < 1 || (size_t)index > n || results[index-1] ||
            !(results[index-1] = get(r,"result"))) goto done;
    }
    /* Neighbouring addresses often share the same contract path prefix.
     * On a deletion repair the old opening also covers most storage nodes. */
    for (size_t i = 0; i < n; ++i) {
        const Probe *p = probes+i;
        const SnosAccount *previous = d->accounts[p->slot];
        if (!previous && p->slot) previous = d->accounts[p->slot-1];
        SnosAccount *a = snos_account_open_reusing(previous,results[i],&s->old_root,
                                      &s->parent_hash,&p->address,p->keys,p->n,table);
        if (!a) { err = "account proof failed"; goto done; }
        snos_account_free(d->accounts[p->slot]);
        d->accounts[p->slot] = a;
    }
    err = NULL;
done:
    json_object_put(batch);
    return err;
}

static const char *fetch_round(const SnosInput *s, SnosDelta *d, Probe *probes,
                               const CvmPedersenTable *table, int repair, ProofSource *src) {
    size_t pending = 0, account = 0;
    for (size_t i = 0; i < d->writes; ++account) {
        if (account == MAX_ACCOUNTS) return "account cap";
        Probe *p = probes + pending;
        p->address = d->changes[i].address;
        p->slot = account;
        p->n = 0;
        Felt deleted[SNOS_MAX_KEYS], zero = {{0}};
        size_t removed = 0;
        while (i < d->writes && equal(&d->changes[i].address,&p->address)) {
            const SnosChange *c = d->changes+i++;
            if (c->nonce) continue;
            if (p->n == SNOS_MAX_KEYS) return "key cap";
            p->keys[p->n++] = c->key;
            if (equal(&c->after,&zero)) deleted[removed++] = c->key;
        }
        if (repair) {
            if (!removed) continue;
            d->deletions += removed;
            size_t extra = snos_deletion_keys(d->accounts[account],deleted,removed,p->keys);
            if (extra < p->n) return "cannot open deleted slots";
            if (extra == p->n) continue;
            p->n = extra;
        } else {
            ++d->count;
            if (!p->n) p->keys[p->n++] = zero;
            /* The original batch already contains an opening for 1[n-10],
             * and optionally 2[0]. Authenticate the exact requested path
             * here. A failed embedded proof must not trigger a refetch. */
            Json *proof = NULL;
            if (p->n == 1 && s->height >= 10 && equal(&p->address,&(Felt){{1}}) &&
                equal(p->keys,&(Felt){{s->height-10}})) proof = s->before;
            if (p->n == 1 && equal(&p->address,&(Felt){{2}}) && equal(p->keys,&zero))
                proof = s->alias_proof;
            if (proof) {
                d->accounts[account] = snos_account_open_reusing(
                    account ? d->accounts[account-1] : NULL, proof, &s->old_root,
                    &s->parent_hash, &p->address, p->keys, 1, table);
                if (!d->accounts[account]) return "invalid embedded account proof";
                ++d->embedded;
                continue;
            }
        }
        if (!src) return "additional parent proof required";
        if (++pending == src->width) {
            const char *err = query_batch(s,d,probes,pending,table,src);
            if (err) return err;
            pending = 0;
        }
    }
    return pending ? query_batch(s,d,probes,pending,table,src) : NULL;
}

static const char *open_delta(const SnosInput *s, SnosDelta *d, const CvmPedersenTable *table,
                              ProofSource *src) {
    const char *err = delta_rows(s->state_diff,d);
    if (err) return err;
    size_t width = src ? src->width : 1;
    size_t cap = d->writes < width ? d->writes : width;
    Probe *probes = malloc(cap*sizeof *probes);
    if (!probes) return "cannot allocate proof requests";
    err = fetch_round(s,d,probes,table,0,src);
    if (!err) err = fetch_round(s,d,probes,table,1,src);
    if (src && src->connection) curl_easy_cleanup(src->connection);
    free(probes);
    if (err) return err;
    if (src && src->replay && src->next != json_object_array_length(src->replay))
        return "unused saved proof batch";
    d->parent = snos_parent_create(s,d->accounts,d->count);
    if (!d->parent) return "invalid parent index";
    for (size_t i = 0; i < d->writes; ++i) {
        SnosChange *c = d->changes+i;
        const SnosAccount *a = snos_parent_get(d->parent,&c->address);
        if (!a) return "missing account";
        if (c->nonce) c->before = snos_leaf(a)->nonce;
        else if (!snos_storage(a,&c->key,&c->before)) return "missing verified opening";
    }
    Felt root;
    if (!snos_parent_root(d->parent,d->changes,d->writes,table,&root))
        return "cannot apply authenticated changes";
    return equal(&root,&s->new_root) ? NULL : "derived child root differs from header";
}

static const char *delta(const SnosInput *s, const CvmPedersenTable *table, SnosDelta **out,
                         ProofSource *src) {
    if (!out) return "missing delta output";
    *out = NULL;
    if (!s || !s->batch || !s->state_diff) return "missing parsed block";
    SnosDelta *d = calloc(1,sizeof *d);
    if (!d) return "cannot allocate delta";
    const char *err = open_delta(s,d,table,src);
    if (err) snos_delta_free(d);
    else *out = d;
    return err;
}

const char *snos_delta_fetch(const SnosInput *s, const CvmPedersenTable *table, SnosDelta **out) {
    ProofSource src = {.width=SNOS_ACCOUNT_BATCH};
    return delta(s,table,out,&src);
}

const char *snos_delta_embedded(const SnosInput *s, const CvmPedersenTable *table, SnosDelta **out) {
    return delta(s,table,out,NULL);
}

const char *snos_delta_capture(const SnosInput *s, const CvmPedersenTable *table,
                               SnosDelta **out, char **bytes, size_t *length) {
    if (!out || !bytes || !length) return "missing recording output";
    *out = NULL;
    *bytes = NULL;
    *length = 0;
    if (!s || !s->batch) return "missing parsed block";
    char block[FELT_HEX_SIZE], parent[FELT_HEX_SIZE], old[FELT_HEX_SIZE], next[FELT_HEX_SIZE];
    felt_hex(block,&s->block_hash);
    felt_hex(parent,&s->parent_hash);
    felt_hex(old,&s->old_root);
    felt_hex(next,&s->new_root);
    char header[512];
    int n = snprintf(header,sizeof header,
        "{\"schema\":\"snos-parent-proofs-v1\",\"height\":%u,\"block_hash\":\"%s\","
        "\"parent_hash\":\"%s\",\"old_root\":\"%s\",\"new_root\":\"%s\","
        "\"batch_limit\":%u,\"batches\":[",s->height,block,parent,old,next,(unsigned)SNOS_ACCOUNT_BATCH);
    Buffer b = {0};
    if (n < 0 || (size_t)n >= sizeof header || receive(header,1,(size_t)n,&b) != (size_t)n)
        return "cannot start parent proof recording";
    ProofSource src = {.capture=&b,.width=SNOS_ACCOUNT_BATCH};
    SnosDelta *d = NULL;
    const char *err = delta(s,table,&d,&src);
    if (!err) {
        /* Apply the same aggregate depth, field and token limits as replay,
         * even when every individual response was below the limits. */
        Json *doc = receive("]}",1,2,&b) == 2 ? snos_json_parse(b.data,b.size) : NULL;
        if (!doc) err = "parent proof recording exceeds replay budget";
        json_object_put(doc);
    }
    if (err) { snos_delta_free(d); free(b.data); return err; }
    *out = d;
    *bytes = b.data;
    *length = b.size;
    return NULL;
}

const char *snos_delta_replay(const SnosInput *s, const CvmPedersenTable *table,
                              SnosDelta **out, const char *bytes, size_t length) {
    if (!out) return "missing delta output";
    *out = NULL;
    if (!s || !s->batch) return "missing parsed block";
    Json *doc = snos_json_parse(bytes,length);
    Json *height = get(doc,"height"), *width = get(doc,"batch_limit"), *batches = get(doc,"batches");
    const char *err = "invalid or mismatched parent proof recording";
    if (json_object_is_type(doc,json_type_object) && json_object_object_length(doc) == 8 &&
        !strcmp(str(get(doc,"schema")),"snos-parent-proofs-v1") &&
        json_object_is_type(height,json_type_int) && json_object_get_int64(height) == s->height &&
        matches(get(doc,"block_hash"),&s->block_hash) && matches(get(doc,"parent_hash"),&s->parent_hash) &&
        matches(get(doc,"old_root"),&s->old_root) && matches(get(doc,"new_root"),&s->new_root) &&
        json_object_is_type(width,json_type_int) && json_object_get_int64(width) >= 1 &&
        json_object_get_int64(width) <= 16 && json_object_is_type(batches,json_type_array) &&
        json_object_array_length(batches) <= 2*MAX_ACCOUNTS) {
        ProofSource src = {.replay=batches,.width=(size_t)json_object_get_int64(width)};
        err = delta(s,table,out,&src);
    }
    json_object_put(doc);
    return err;
}
#endif

const char *snos_input_fetch(uint32_t height, char **bytes, size_t *length) {
    return fetch(height,bytes,length,0);
}

const char *snos_input_fetch_system(uint32_t height, char **bytes, size_t *length) {
    return fetch(height,bytes,length,1);
}

#ifdef SNOS_FETCH_MAIN
#ifdef SNOS_EXECUTE
#include "empty.h"
#endif
#include <unistd.h>

static const char *load(const char *path, char **bytes, size_t *size) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return "cannot open input";
    Buffer b = {0};
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, fp)) != 0)
        if (receive(buf, 1, n, &b) != n) break;
    int ok = !n && !ferror(fp) && feof(fp);
    fclose(fp);
    if (!ok) { free(b.data); return "input read failed or too large"; }
    *bytes = b.data;
    *size = b.size;
    return NULL;
}

/* Publish a private, complete recording in a trusted directory, never replace. */
static int publish(const char *path, const char *bytes, size_t size) {
    char *tmp = malloc(strlen(path) + sizeof ".XXXXXX");
    if (!tmp) return 0;
    strcpy(tmp, path);
    strcat(tmp, ".XXXXXX");
    int ok = 0, fd = mkstemp(tmp);
    if (fd >= 0) {
        FILE *fp = fdopen(fd, "wb");
        if (fp) {
            ok = fwrite(bytes, 1, size, fp) == size && !fflush(fp) && !fsync(fd);
            if (fclose(fp)) ok = 0;
            if (ok) ok = !link(tmp, path);
        } else {
            close(fd);
        }
        unlink(tmp);
    }
    free(tmp);
    return ok;
}

int main(int argc, char **argv) {
    unsigned long h;
    Felt pin;
    int empty = 0, state = 0;
#ifdef SNOS_EXECUTE
    int execute = argc > 1 && (!strcmp(argv[1], "execute") || !strcmp(argv[1], "check-execute"));
    SnosCapture capture = {0};
    void *arena = NULL;
#else
    const int execute = 0;
#endif
#ifdef SNOS_PATRICIA
    state = argc > 1 && (!strcmp(argv[1],"state") || !strcmp(argv[1],"check-state"));
    empty = argc > 1 && (!strcmp(argv[1], "empty") || !strcmp(argv[1], "check-empty"));
#endif
    const char *sidecar = state && argc == 7 && !strcmp(argv[5],"--proofs") && *argv[6] &&
                          strcmp(argv[3],argv[6]) ? argv[6] : NULL;
    if ((!sidecar && argc != 4 && argc != 5) ||
        (state && !sidecar && argc != 5) ||
        (!empty && !state && !execute && strcmp(argv[1], "mainnet") && strcmp(argv[1], "check")) ||
        strspn(argv[2], "0123456789") != strlen(argv[2]) ||
        (h = strtoul(argv[2], NULL, 10)) < 10 || h > UINT32_MAX ||
        (argc >= 5 && !number(argv[4], &pin))) {
        fprintf(stderr, "usage: snos-fetch mainnet HEIGHT OUT.json [0xBLOCK_HASH]\n"
                        "       snos-fetch check HEIGHT IN.json [0xBLOCK_HASH]\n"
#ifdef SNOS_EXECUTE
                        "       snos-fetch execute HEIGHT OUT.json [0xBLOCK_HASH]\n"
                        "       snos-fetch check-execute HEIGHT IN.json [0xBLOCK_HASH]\n"
#endif
#ifdef SNOS_PATRICIA
                        "       snos-fetch state HEIGHT OUT.json 0xBLOCK_HASH [--proofs OUT.proofs.json]\n"
                        "       snos-fetch check-state HEIGHT IN.json 0xBLOCK_HASH [--proofs IN.proofs.json]\n"
                        "       snos-fetch empty HEIGHT OUT.json [0xBLOCK_HASH]\n"
                        "       snos-fetch check-empty HEIGHT IN.json [0xBLOCK_HASH]\n"
#endif
        );
        return 2;
    }
    int live = !strcmp(argv[1],"state") || !strcmp(argv[1], "execute") ||
               !strcmp(argv[1], "mainnet") || !strcmp(argv[1], "empty");
    if (live && curl_global_init(CURL_GLOBAL_DEFAULT)) return 1;
    char *body = NULL, *proofs = NULL;
    size_t len = 0, proof_len = 0;
    SnosInput s = {0};
    const char *err = live && execute ? snos_input_fetch_system((uint32_t)h, &body, &len) :
                      live ? snos_input_fetch((uint32_t)h, &body, &len) :
                             load(argv[3], &body, &len);
    if (!err) err = snos_input_parse(&s, (uint32_t)h, argc >= 5 ? &pin : NULL, body, len);
#ifdef SNOS_PATRICIA
    if (!err && empty) err = snos_input_empty(&s);
    if (!err && state) {
        CvmPedersenTable *table = (live || sidecar) && s.count ? cvm_pedersen_table_new() : NULL;
        SnosDelta *delta = NULL;
        if (!sidecar) {
            err = live ? snos_delta_fetch(&s,table,&delta) : snos_delta_embedded(&s,table,&delta);
        } else if (live) {
            err = snos_delta_capture(&s,table,&delta,&proofs,&proof_len);
        } else {
            err = load(sidecar,&proofs,&proof_len);
            if (!err) err = snos_delta_replay(&s,table,&delta,proofs,proof_len);
        }
        if (!err) fprintf(stderr,"Authenticated delta: %zu accounts, %zu writes, "
                "%zu deletions, %zu proof requests in %zu batches, %zu embedded\n",
                delta->count,delta->writes,delta->deletions,delta->requests,
                delta->batches,delta->embedded);
        snos_delta_free(delta);
        cvm_pedersen_table_free(table);
    }
#ifdef SNOS_EXECUTE
    if (!err && execute) {
        arena = malloc(65536);
        if (!arena) err = "out of memory";
        else err = snos_checked_empty(&s,arena,65536,&capture);
    }
    if (!err && execute)
        fprintf(stderr,"Blockifier: %zu transactions, %zu OS reads, %zu writes, %zu capture bytes\n",
                capture.count,capture.nos,capture.nwrites,capture.bytes);
    free(arena);
#endif
#endif
    if (!err && live && sidecar && !publish(sidecar, proofs, proof_len))
        err = "cannot publish new parent proof recording";
    if (!err && live && !publish(argv[3], body, len)) {
        /* The block is the completion marker. Roll back only the new
         * sidecar we just linked in the trusted output directory. */
        if (sidecar) unlink(sidecar);
        err = "cannot publish new RPC batch";
    }
    if (!err) {
        char block[FELT_HEX_SIZE], before[FELT_HEX_SIZE], after[FELT_HEX_SIZE];
        felt_hex(block, &s.block_hash);
        felt_hex(before, &s.old_root);
        felt_hex(after, &s.new_root);
        printf("{\"height\":%lu,\"block_hash\":\"%s\",\"old_root\":\"%s\","
               "\"new_root\":\"%s\",\"transactions\":%zu,\"bytes\":%zu,"
               "\"empty_transition_checked\":%s,\"blockifier_executed\":%s,\"delta_checked\":%s}\n",
               h, block, before, after, s.count, len, (empty || execute) ? "true" : "false", execute ? "true" : "false",state ? "true" : "false");
    } else fprintf(stderr, "snos-fetch: %s\n", err);
    snos_input_close(&s);
    free(body);
    free(proofs);
    if (live) curl_global_cleanup();
    return err ? 1 : 0;
}
#endif
