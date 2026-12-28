/* SN_MAIN RPC to the Blockifier 0.14.4 candidate ABI. */
#include "host_json.h"
#include <json-c/json.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

typedef struct json_object Json;
typedef struct {
    unsigned char *base;
    size_t used, capacity;
} Buffer;

static void *alloc_items(Buffer *b, size_t count, size_t size, size_t align)
{
    size_t pad = (align - b->used % align) % align;
    if (!count || pad > b->capacity - b->used ||
        count > (b->capacity - b->used - pad) / size) return NULL;
    void *ptr = b->base + b->used + pad;
    b->used += pad + count * size;
    return ptr;
}

#define ITEMS(b, n, type) alloc_items(b, n, sizeof(type), _Alignof(type))

static Json *get(Json *obj, const char *name)
{
    return json_object_is_type(obj, json_type_object) ? json_object_object_get(obj, name) : NULL;
}

static int label(Json *obj, const char *name, const char *expected)
{
    Json *j = get(obj, name);
    return json_object_is_type(j, json_type_string) &&
        (size_t)json_object_get_string_len(j) == strlen(expected) &&
        !strcmp(json_object_get_string(j), expected);
}

static int number(Json *j, Felt *out)
{
    if (!json_object_is_type(j, json_type_string)) return 0;
    int n = json_object_get_string_len(j);
    const char *s = json_object_get_string(j);
    return n >= 3 && n <= 66 && s[0] == '0' && s[1] == 'x' &&
        (size_t)n == strlen(s) && felt_parse(out, s);
}

static int matches(Json *j, const Felt *f)
{
    Felt v;
    return number(j, &v) && !memcmp(v.limb, f->limb, sizeof v.limb);
}

static int hex64(Json *j, unsigned long *out)
{
    Felt f;
    if (!number(j, &f) || f.limb[1] || f.limb[2] || f.limb[3]) return 0;
    *out = f.limb[0];
    return 1;
}

static int integer(Json *j, unsigned long *out)
{
    if (!json_object_is_type(j, json_type_int) || json_object_get_int64(j) < 0) return 0;
    *out = json_object_get_uint64(j);
    return *out <= INT64_MAX;
}

static int price(Json *j, Felt *out)
{
    return number(j, out) && !out->limb[2] && !out->limb[3];
}

static int gas_prices(Json *j, Felt *strk, Felt *eth)
{
    return price(get(j, "price_in_fri"), strk) && price(get(j, "price_in_wei"), eth) &&
        (strk->limb[0] | strk->limb[1]) && (eth->limb[0] | eth->limb[1]);
}

static int header(Json *j, BfBlock *b, uint32_t height)
{
    b->blob = label(j, "l1_da_mode", "BLOB");
    return (b->blob || label(j, "l1_da_mode", "CALLDATA")) &&
        integer(get(j, "block_number"), &b->number) && b->number == height &&
        integer(get(j, "timestamp"), &b->timestamp) &&
        number(get(j, "sequencer_address"), &b->sequencer) && !(b->sequencer.limb[3] >> 59) &&
        gas_prices(get(j, "l1_gas_price"), &b->strk_prices.l1, &b->eth_prices.l1) &&
        gas_prices(get(j, "l2_gas_price"), &b->strk_prices.l2, &b->eth_prices.l2) &&
        gas_prices(get(j, "l1_data_gas_price"), &b->strk_prices.data, &b->eth_prices.data) &&
        felt_parse(&b->chain_id, "0x534e5f4d41494e") &&
        felt_parse(&b->strk, "0x4718f5a0fc34cc1af16a1cdee98ffb20c31f5cd61d6ab07201858f4287c938d") &&
        felt_parse(&b->eth, "0x49d36570d4e46f48e99674bd3fcc84644ddd6b96f7c741b1562b82f9e004dc7");
}

static int bound(Json *j, unsigned long *amount, Felt *limit)
{
    return hex64(get(j, "max_amount"), amount) && price(get(j, "max_price_per_unit"), limit);
}

static int array(Json *j, size_t n)
{
    return json_object_is_type(j, json_type_array) && json_object_array_length(j) == n;
}

static int words(Buffer *b, Json *j, const Felt **ptr, size_t *n)
{
    if (!json_object_is_type(j, json_type_array)) return 0;
    *n = json_object_array_length(j);
    Felt *values = ITEMS(b, *n, Felt);
    if (*n && !values) return 0;
    for (size_t i = 0; i < *n; ++i)
        if (!number(json_object_array_get_idx(j, i), values + i)) return 0;
    *ptr = values;
    return 1;
}

static int expected(Json *receipt, SnosExpected *e)
{
    Json *fee = get(receipt, "actual_fee");
    if (label(receipt, "execution_status", "SUCCEEDED")) e->status = BF_INCLUDED;
    else if (label(receipt, "execution_status", "REVERTED")) e->status = BF_REVERTED;
    else return 0;
    return label(fee, "unit", "FRI") && price(get(fee, "amount"), &e->fee) &&
        number(get(receipt, "transaction_hash"), &e->hash);
}

static const char *transaction(Buffer *b, Json *pair, const Felt *chain, BfTx *t, SnosExpected *e)
{
    Json *j = get(pair, "transaction"), *receipt = get(pair, "receipt");
    Json *bounds = get(j, "resource_bounds"), *opt;
    Felt hash;
    *t = (BfTx){.version = 3};
    if (!label(j, "version", "0x3") || !label(j, "nonce_data_availability_mode", "L1") ||
        !label(j, "fee_data_availability_mode", "L1") || !array(get(j, "paymaster_data"), 0) ||
        (json_object_object_get_ex(j, "proof_facts", &opt) && !array(opt, 0)))
        return "need account V3, L1 fee and nonce DA, no paymaster or proof facts";
    if (!number(get(j, "nonce"), &t->nonce) || !hex64(get(j, "tip"), &t->tip) ||
        !bound(get(bounds, "l1_gas"), &t->bounds.l1, &t->max_prices.l1) ||
        !bound(get(bounds, "l2_gas"), &t->bounds.l2, &t->max_prices.l2) ||
        !bound(get(bounds, "l1_data_gas"), &t->bounds.data, &t->max_prices.data) ||
        !words(b, get(j, "signature"), &t->signature, &t->signature_len))
        return "invalid V3 envelope or signature exceeds arena";
    if (!expected(receipt, e)) return "invalid transaction receipt";
    if (label(j, "type", "DEPLOY_ACCOUNT") && label(receipt, "type", "DEPLOY_ACCOUNT")) {
        Felt zero = {{0}};
        t->kind = BF_DEPLOY_ACCOUNT;
        if (!number(get(j, "contract_address_salt"), &t->salt) ||
            !number(get(j, "class_hash"), &t->class_hash) ||
            !words(b, get(j, "constructor_calldata"), &t->calldata, &t->calldata_len) ||
            !bf_contract_address(&t->sender, &zero, &t->salt, &t->class_hash,
                                 t->calldata, t->calldata_len) ||
            !matches(get(receipt, "contract_address"), &t->sender))
            return "invalid deployment or constructor exceeds arena";
    } else {
        if (!array(get(j, "account_deployment_data"), 0) ||
            !number(get(j, "sender_address"), &t->sender))
            return "need sender and empty account deployment data";
        if (label(j, "type", "INVOKE") && label(receipt, "type", "INVOKE")) {
            t->kind = BF_INVOKE;
            if (!words(b, get(j, "calldata"), &t->calldata, &t->calldata_len))
                return "invalid calldata or calldata exceeds arena";
        } else if (label(j, "type", "DECLARE") && label(receipt, "type", "DECLARE")) {
            t->kind = BF_DECLARE;
            if (!number(get(j, "class_hash"), &t->class_hash) ||
                !number(get(j, "compiled_class_hash"), &t->compiled_class_hash))
                return "missing declaration hashes";
        } else return "unsupported transaction or mismatched receipt type";
    }
    if (!bf_tx_hash(&hash, t, chain) || memcmp(&hash, &e->hash, sizeof hash) ||
        (json_object_object_get_ex(j, "transaction_hash", &opt) && !matches(opt, &hash)))
        return "transaction hash mismatch";
    return NULL;
}

const char *snos_host_decode(const SnosInput *s, void *arena, size_t capacity,
                             SnosDecoded *out, size_t *index)
{
    if (index) *index = 0;
    if (!out) return "missing decode output";
    *out = (SnosDecoded){0};
    if (!s || !arena || (uintptr_t)arena % _Alignof(max_align_t) || capacity > PTRDIFF_MAX ||
        s->height < 10 || !array(s->transactions, s->count)) return "invalid decode input";
    /* No fee, admission, class execution or syscall schedule runs in
     * the earlier empty profile. Its sole effect is the history write. */
    int history_only = !s->count && label(s->block, "starknet_version", "0.14.3");
    if (!history_only && !label(s->block, "starknet_version", "0.14.4"))
        return "need Starknet 0.14.4 or empty 0.14.3";
    Buffer b = {arena, 0, capacity};
    BfBlock *block = ITEMS(&b, 1, BfBlock);
    Felt *old = ITEMS(&b, 1, Felt);
    BfInput *inputs = ITEMS(&b, s->count, BfInput);
    SnosExpected *receipts = ITEMS(&b, s->count, SnosExpected);
    if (!block || !old || (s->count && (!inputs || !receipts))) return "short decode arena";
    if (!header(s->block, block, s->height)) return "invalid block metadata";
    *old = s->historical_hash;
    for (size_t i = 0; i < s->count; ++i) {
        if (index) *index = i;
        const char *why = transaction(&b, json_object_array_get_idx(s->transactions, i),
                                      &block->chain_id, &inputs[i].tx, receipts + i);
        if (why) return why;
    }
    if (index) *index = s->count;
    out->request = (SnosHostRequest){
        .version = history_only ? "0.14.3" : "0.14.4", .block = block, .old_hash = old,
        .inputs = inputs, .expected = receipts, .count = s->count, .workers = 1
    };
    out->bytes = b.used;
    return NULL;
}

static int same_words(Json *j, const Felt *values, size_t count)
{
    if (!array(j, count) || (count && !values)) return 0;
    for (size_t i = 0; i < count; ++i)
        if (!matches(json_object_array_get_idx(j, i), values + i)) return 0;
    return 1;
}

/* An omitted diagnostic cannot verify an RPC paid revert. Compare by
 * length as well as bytes, including any embedded NUL. */
static int same_reason(Json *receipt, const SnosExecution *tx)
{
    Json *reason = NULL;
    int present = json_object_object_get_ex(receipt, "revert_reason", &reason);
    const BfFailure *f = tx->failure;
    if (tx->receipt.status == BF_INCLUDED) return !present && !f;
    return present && f && f->text && json_object_is_type(reason, json_type_string) &&
        (size_t)json_object_get_string_len(reason) == f->length &&
        !memcmp(json_object_get_string(reason), f->text, f->length);
}

const char *snos_host_check_receipts(const SnosInput *s, const SnosCapture *out,
                                     size_t *index)
{
    if (index) *index = 0;
    if (!s || !out || !array(s->transactions, s->count) ||
        out->count != s->count || (s->count && !out->transactions))
        return "wrong receipt count";
    for (size_t i = 0; i < s->count; ++i) {
        if (index) *index = i;
        Json *pair = json_object_array_get_idx(s->transactions, i);
        Json *receipt = get(pair, "receipt"), *tx = get(pair, "transaction");
        Json *events = get(receipt, "events"), *messages = get(receipt, "messages_sent");
        Json *resources = get(receipt, "execution_resources");
        const BfReceipt *r = &out->transactions[i].receipt;
        SnosExpected e;
        unsigned long l1, l2, data;
        if (!expected(receipt, &e) || e.status != r->status ||
            !((label(tx, "type", "INVOKE") && label(receipt, "type", "INVOKE")) ||
              (label(tx, "type", "DECLARE") && label(receipt, "type", "DECLARE")) ||
              (label(tx, "type", "DEPLOY_ACCOUNT") && label(receipt, "type", "DEPLOY_ACCOUNT"))) ||
            memcmp(&e.hash, &r->hash, sizeof(Felt)) ||
            memcmp(&e.fee, &r->bill.fee, sizeof(Felt))) return "receipt identity mismatch";
        if (!same_reason(receipt, out->transactions + i)) return "receipt revert reason mismatch";
        if (!integer(get(resources, "l1_gas"), &l1) || l1 != r->bill.gas.l1 ||
            !integer(get(resources, "l2_gas"), &l2) || l2 != r->bill.gas.l2 ||
            !integer(get(resources, "l1_data_gas"), &data) || data != r->bill.gas.data)
            return "receipt gas mismatch";
        if (!array(events, r->nevents) || !array(messages, r->nmessages) ||
            (r->nevents && !r->events) || (r->nmessages && !r->messages))
            return "receipt event or message count mismatch";
        for (size_t n = 0; n < r->nevents; ++n) {
            const BfEvent *v = r->events + n;
            Json *j = json_object_array_get_idx(events, n);
            if (!matches(get(j, "from_address"), &v->contract) ||
                !same_words(get(j, "keys"), v->keys, v->nkeys) ||
                !same_words(get(j, "data"), v->data, v->ndata)) return "event mismatch";
        }
        for (size_t n = 0; n < r->nmessages; ++n) {
            const BfMessage *m = r->messages + n;
            Json *j = json_object_array_get_idx(messages, n);
            if (!matches(get(j, "from_address"), &m->from) ||
                !matches(get(j, "to_address"), &m->to) ||
                !same_words(get(j, "payload"), m->payload, m->count)) return "message mismatch";
        }
    }
    if (index) *index = s->count;
    return NULL;
}

/* Sorting references preserves the execution journal, including compressed
 * aliases. Exact key comparisons do not depend on RPC iteration order. */
typedef struct {
    const SnosWrite *row;
    int seen, group, constructor, parent;
} Change;

static int key_order(const void *left, const void *right)
{
    const SnosWrite *a = ((const Change *)left)->row;
    const SnosWrite *b = ((const Change *)right)->row;
    if (a->space != b->space) return a->space < b->space ? -1 : 1;
    int order = memcmp(&a->address, &b->address, sizeof(Felt));
    return order ? order : memcmp(&a->key, &b->key, sizeof(Felt));
}

static size_t lower_bound(Change *rows, size_t n, const SnosWrite *key)
{
    Change needle = {.row = key};
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (key_order(rows + mid, &needle) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static Change *class_change(Change *rows, size_t n, const Felt *address)
{
    SnosWrite key = {.space = BF_CLASS_HASH, .address = *address};
    Change needle = {.row = &key};
    size_t i = lower_bound(rows, n, &key);
    return i < n && !key_order(rows + i, &needle) ? rows + i : NULL;
}

/* A deployment is a successful constructor (possibly nested inside an
 * INVOKE) and a class change from zero at the same address. A later
 * replace_class may change the final image. Verify that image against
 * the final state diff, never against the constructor's original hash. */
static const char *check_deployments(const SnosCapture *out, Change *rows)
{
    const Felt zero = {{0}};
    size_t n = out->nwrites, deployed = 0;
    for (size_t i = 0; i < out->count; ++i) {
        const BfReceipt *r = &out->transactions[i].receipt;
        if (r->ncalls && !r->calls) return "missing call tree";
        for (size_t k = 0; k < r->ncalls; ++k) {
            const BfCall *call = r->calls + k;
            if (call->kind != CVM_CONSTRUCTOR ||
                (r->status == BF_REVERTED && call->phase == BF_EXECUTE)) continue;
            /* A caught panic in an enclosing call rolls the deployment back. */
            size_t p = k;
            while (!r->calls[p].failed && r->calls[p].parent != BF_ROOT) {
                if (r->calls[p].parent >= p) return "invalid constructor ancestry";
                p = r->calls[p].parent;
            }
            if (r->calls[p].failed) continue;
            Change *change = class_change(rows, n, &call->contract);
            if (!change || change->constructor || !memcmp(&call->contract, &zero, sizeof zero) ||
                !memcmp(&call->class_hash, &zero, sizeof zero) ||
                memcmp(&change->row->before, &zero, sizeof zero))
                return "constructor without unique deployment";
            change->constructor = 1;
            ++deployed;
        }
    }
    if (deployed) {
        if (!out->os_reads) return "missing deployment parent reads";
        for (size_t i = 0; i < out->nos; ++i) {
            const SnosRead *r = out->os_reads + i;
            if (r->space != BF_CLASS_HASH) continue;
            Change *change = class_change(rows, n, &r->address);
            if (!change || !change->constructor) continue;
            if (change->parent || memcmp(&r->value, &zero, sizeof zero) ||
                memcmp(&r->key, &zero, sizeof zero)) return "invalid deployment parent read";
            change->parent = 1;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        const SnosWrite *w = rows[i].row;
        if (w->space != BF_CLASS_HASH) continue;
        if (!memcmp(&w->after, &zero, sizeof zero) ||
            !memcmp(&w->before, &w->after, sizeof zero)) return "invalid class change";
        if (!memcmp(&w->before, &zero, sizeof zero) && !rows[i].parent)
            return "incomplete deployment";
    }
    return NULL;
}

/* prior_zero distinguishes deployment from replacement, and a newly
 * declared compiled class from an existing class being migrated. */
static int consume(Change *rows, size_t n, const SnosWrite *key, int prior_zero)
{
    const Felt zero = {{0}};
    Change needle = {.row = key};
    size_t i = lower_bound(rows, n, key);
    if (i == n || key_order(rows + i, &needle) || rows[i].seen) return 0;
    const SnosWrite *v = rows[i].row;
    if (memcmp(&v->after, &key->after, sizeof(Felt)) ||
        (prior_zero >= 0 && (memcmp(&v->before, &zero, sizeof(Felt)) == 0) != prior_zero)) return 0;
    rows[i].seen = 1;
    return 1;
}

static const char *check_changes(Json *diff, Change *rows, size_t n)
{
    static const struct {
        const char *name, *address, *value;
        BfSpace space;
        int prior_zero;
    } maps[] = {
        {"nonces", "contract_address", "nonce", BF_NONCE, -1},
        {"deployed_contracts", "address", "class_hash", BF_CLASS_HASH, 1},
        {"replaced_classes", "contract_address", "class_hash", BF_CLASS_HASH, 0},
        {"declared_classes", "class_hash", "compiled_class_hash", BF_COMPILED_HASH, 1},
        {"migrated_compiled_classes", "class_hash", "compiled_class_hash", BF_COMPILED_HASH, 0}
    };
    Json *groups = get(diff, "storage_diffs"), *migrations;
    int extra = json_object_object_get_ex(diff, "migrated_compiled_classes", &migrations);
    if (json_object_object_length(diff) != 6 + extra ||
        !array(get(diff, "deprecated_declared_classes"), 0) ||
        !json_object_is_type(groups, json_type_array)) return "unexpected state diff shape";
    for (size_t g = 0; g < json_object_array_length(groups); ++g) {
        Json *group = json_object_array_get_idx(groups, g);
        Json *entries = get(group, "storage_entries");
        SnosWrite key = {.space = BF_STORAGE};
        if (!number(get(group, "address"), &key.address) ||
            !json_object_is_type(entries, json_type_array) || !json_object_array_length(entries))
            return "malformed storage group";
        size_t first = lower_bound(rows, n, &key);
        if (first >= n || rows[first].group) return "unexpected or repeated storage group";
        rows[first].group = 1;
        for (size_t i = 0; i < json_object_array_length(entries); ++i) {
            Json *v = json_object_array_get_idx(entries, i);
            if (!number(get(v, "key"), &key.key) || !number(get(v, "value"), &key.after) ||
                !consume(rows, n, &key, -1)) return "storage write mismatch";
        }
    }
    for (size_t m = 0; m < sizeof maps / sizeof *maps; ++m) {
        if (!extra && !strcmp(maps[m].name, "migrated_compiled_classes")) continue;
        Json *list = get(diff, maps[m].name);
        if (!json_object_is_type(list, json_type_array)) return "missing state diff array";
        for (size_t i = 0; i < json_object_array_length(list); ++i) {
            Json *v = json_object_array_get_idx(list, i);
            SnosWrite key = {.space = maps[m].space};
            if (!number(get(v, maps[m].address), &key.address) ||
                !number(get(v, maps[m].value), &key.after) ||
                !consume(rows, n, &key, maps[m].prior_zero)) return "state write mismatch";
            if (key.space == BF_COMPILED_HASH && maps[m].prior_zero) {
                key.space = BF_DECLARED;
                key.after = (Felt){{1}};
                if (!consume(rows, n, &key, 1)) return "missing class declaration";
            }
        }
    }
    for (size_t i = 0; i < n; ++i)
        if (!rows[i].seen) return "missing RPC change";
    return NULL;
}

const char *snos_host_check_diff(const SnosInput *s, const SnosCapture *out)
{
    if (!s || !out || !json_object_is_type(s->state_diff, json_type_object) ||
        s->count != out->count || (out->count && !out->transactions) ||
        !out->nwrites || !out->writes ||
        out->nwrites > PTRDIFF_MAX / sizeof(Change)) return "missing block changes";
    Change *rows = calloc(out->nwrites, sizeof *rows);
    if (!rows) return "cannot allocate change index";
    for (size_t i = 0; i < out->nwrites; ++i) rows[i].row = out->writes + i;
    qsort(rows, out->nwrites, sizeof *rows, key_order);
    const char *why = check_changes(s->state_diff, rows, out->nwrites);
    if (!why) why = check_deployments(out, rows);
    free(rows);
    return why;
}

#ifdef SNOS_HOST_MAIN
#include <stdio.h>

int main(int argc, char **argv)
{
    unsigned long height;
    Felt pin;
    if ((argc != 3 && argc != 4) || strspn(argv[1], "0123456789") != strlen(argv[1]) ||
        (height = strtoul(argv[1], NULL, 10)) < 10 || height > UINT32_MAX ||
        (argc == 4 && (strncmp(argv[3], "0x", 2) || strlen(argv[3]) > 66 ||
                       !felt_parse(&pin, argv[3])))) {
        fprintf(stderr, "usage: snos-decode HEIGHT IN.json [0xBLOCK_HASH]\n");
        return 2;
    }
    SnosInput s = {0};
    SnosDecoded d;
    size_t index = 0;
    FILE *fp = fopen(argv[2], "rb");
    if (!fp) { perror("snos-decode"); return 1; }
    char *raw = malloc(SNOS_INPUT_MAX + 1);
    size_t n = raw ? fread(raw, 1, SNOS_INPUT_MAX + 1, fp) : 0;
    int ok = n && n <= SNOS_INPUT_MAX && !ferror(fp) && feof(fp);
    fclose(fp);
    const char *err = ok ? snos_input_parse(&s, (uint32_t)height,
                                             argc == 4 ? &pin : NULL, raw, n)
                         : "cannot read bounded RPC batch";
    free(raw);
    void *arena = err ? NULL : malloc(SNOS_INPUT_MAX);
    if (!err) err = arena ? snos_host_decode(&s, arena, SNOS_INPUT_MAX, &d, &index)
                          : "cannot allocate decode buffer";
    if (err) fprintf(stderr, "snos-decode: %s (index %zu)\n", err, index);
    else printf("{\"height\":%lu,\"transactions_checked\":%zu,\"decoded_bytes\":%zu,"
                "\"executed\":false}\n", height, d.request.count, d.bytes);
    free(arena);
    snos_input_close(&s);
    return err ? 1 : 0;
}
#endif
