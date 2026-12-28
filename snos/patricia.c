/* Single-key state checks for Starknet's historical hash and alias system
 * contracts. Both use height-251 Patricia tries. No post-state proof is used. */
#include "patricia.h"
#include "curve.h"
#include "engine.h"
#include <json-c/json.h>
#include <string.h>

#define TREE_HEIGHT 251u

typedef struct {
    Felt hash;
    Felt first, second; /* left, right for a branch or child, path for an edge */
    unsigned length;    /* zero denotes a branch */
    unsigned side;
    int used;
} Node;

static const Felt zero = {{0}}, one = {{1}};

static int equal(Felt x, Felt y)
{
    return !memcmp(x.limb, y.limb, sizeof x.limb);
}

static struct json_object *member(struct json_object *obj, const char *name)
{
    struct json_object *v = NULL;
    if (!json_object_is_type(obj, json_type_object) || !json_object_object_get_ex(obj, name, &v))
        return NULL;
    return v;
}

static struct json_object *only(struct json_object *array)
{
    if (!json_object_is_type(array, json_type_array) || json_object_array_length(array) != 1)
        return NULL;
    return json_object_array_get_idx(array, 0);
}

static int field(struct json_object *obj, const char *name, Felt *out)
{
    struct json_object *v = member(obj, name);
    if (!json_object_is_type(v, json_type_string))
        return 0;
    int n = json_object_get_string_len(v);
    const char *s = json_object_get_string(v);
    return n >= 3 && n <= 66 && s[0] == '0' && s[1] == 'x' &&
           !memchr(s, 0, (size_t)n) && felt_parse(out, s);
}

static int pair(Felt *out, Felt a, Felt b)
{
    const Felt in[2] = {a, b};
    return cvm_pedersen(out, in);
}

/* All bit operations use offsets from the least significant bit. */
static unsigned bit(Felt x, unsigned i)
{
    return (unsigned)((x.limb[i / 64] >> (i % 64)) & 1UL);
}

static Felt slice(Felt x, unsigned offset, unsigned length)
{
    Felt out = {{0}};
    for (unsigned i = 0; i < length; ++i)
        out.limb[i / 64] |= (unsigned long)bit(x, offset + i) << (i % 64);
    return out;
}

static int edge(Felt *out, Felt child, Felt path, unsigned length)
{
    if (!length) {
        *out = child;
        return 1;
    }
    const Felt len = {{length}};
    if (!pair(out, child, path))
        return 0;
    felt_add(out, out, &len);
    return 1;
}

static int read_node(struct json_object *row, Node *n)
{
    struct json_object *body = member(row, "node");
    if (!field(row, "node_hash", &n->hash) || equal(n->hash, zero) ||
        !json_object_is_type(body, json_type_object))
        return 0;
    n->used = 0;
    Felt computed;
    if (json_object_object_length(body) == 2) {
        n->length = 0;
        if (!field(body, "left", &n->first) || !field(body, "right", &n->second) ||
            equal(n->first, zero) || equal(n->second, zero) ||
            !pair(&computed, n->first, n->second))
            return 0;
    } else {
        struct json_object *len = member(body, "length");
        if (json_object_object_length(body) != 3 || !json_object_is_type(len, json_type_int) ||
            json_object_get_int64(len) < 1 || json_object_get_int64(len) > TREE_HEIGHT)
            return 0;
        n->length = (unsigned)json_object_get_int64(len);
        if (!field(body, "child", &n->first) || equal(n->first, zero) ||
            !field(body, "path", &n->second) ||
            !equal(slice(n->second, 0, n->length), n->second) ||
            !edge(&computed, n->first, n->second, n->length))
            return 0;
    }
    return equal(computed, n->hash);
}

/* A divergent edge authenticates absence. Preserve the opaque old child
 * and branch at the first mismatching bit, retaining both suffixes. */
static int split_edge(const Node *n, unsigned h, Felt key, Felt value, Felt *out)
{
    unsigned same = 0;
    while (same < n->length && bit(key, h - 1 - same) == bit(n->second, n->length - 1 - same))
        ++same;
    if (same == n->length)
        return 0;
    unsigned below = h - same - 1, tail = n->length - same - 1;
    unsigned side = bit(key, below);
    Felt child[2], branch;
    return edge(&child[side], value, slice(key, 0, below), below) &&
           edge(&child[1 - side], n->first, slice(n->second, 0, tail), tail) &&
           pair(&branch, child[0], child[1]) &&
           edge(out, branch, slice(key, below + 1, same), same);
}

/* Single-path proofs may arrive in any order. Every record must be used
 * exactly once. The work space is bounded by the fixed trie height. */
static int update(struct json_object *proof, Felt root, Felt key, Felt old, Felt value, Felt *out)
{
    Node nodes[TREE_HEIGHT], *path[TREE_HEIGHT];
    if (!json_object_is_type(proof, json_type_array) ||
        json_object_array_length(proof) > TREE_HEIGHT || equal(value, zero))
        return 0;
    size_t count = json_object_array_length(proof);
    for (size_t i = 0; i < count; ++i) {
        if (!read_node(json_object_array_get_idx(proof, i), &nodes[i]))
            return 0;
        for (size_t j = 0; j < i; ++j)
            if (equal(nodes[i].hash, nodes[j].hash))
                return 0;
    }
    Felt cursor = root, replacement = value;
    unsigned h = TREE_HEIGHT;
    size_t used = 0, depth = 0;
    while (h) {
        Node *n = NULL;
        for (size_t i = 0; i < count; ++i)
            if (equal(nodes[i].hash, cursor)) {
                n = &nodes[i];
                break;
            }
        if (!n || n->used || n->length > h)
            return 0;
        n->used = 1;
        ++used;
        if (n->length) {
            if (depth && path[depth - 1]->length)
                return 0;
            if (!equal(slice(key, h - n->length, n->length), n->second)) {
                if (!equal(old, zero) || !split_edge(n, h, key, value, &replacement))
                    return 0;
                break;
            }
            cursor = n->first;
            h -= n->length;
        } else {
            n->side = bit(key, --h);
            cursor = n->side ? n->second : n->first;
        }
        path[depth++] = n;
    }
    if (used != count || (!h && !equal(cursor, old)))
        return 0;
    while (depth) {
        const Node *n = path[--depth];
        if (n->length) {
            if (!edge(&replacement, replacement, n->second, n->length))
                return 0;
        } else if (!pair(&replacement, n->side ? n->first : replacement,
                         n->side ? replacement : n->second)) {
            return 0;
        }
    }
    *out = replacement;
    return 1;
}

/* For both reserved contracts the supported profile requires zero class and nonce. */
static int system_leaf(Felt *out, Felt storage)
{
    return pair(out, zero, storage) && pair(out, *out, zero) && pair(out, *out, zero);
}

static int state_root(Felt *out, Felt contracts, Felt classes)
{
    /* Poseidon hash-many("STARKNET_STATE_V0", contracts, classes). */
    Felt s[3] = {zero, contracts, zero};
    if (!felt_parse(&s[0], "0x535441524b4e45545f53544154455f5630") || !cvm_poseidon(s, s))
        return 0;
    felt_add(&s[0], &s[0], &classes);
    felt_add(&s[1], &s[1], &one);
    if (!cvm_poseidon(s, s))
        return 0;
    *out = s[0];
    return 1;
}

typedef struct {
    struct json_object *accounts, *slots;
    Felt contracts, classes, storage;
} SystemProof;

/* Decode the same single-contract RPC result for either system address.
 * The caller must also prove the account's membership at its own address. */
static int system_proof(SystemProof *p, struct json_object *proof, const Felt *old_root,
                        const Felt *parent_hash)
{
    if (!old_root || !parent_hash || !felt_valid(old_root) || !felt_valid(parent_hash))
        return 0;
    struct json_object *global = member(proof, "global_roots");
    struct json_object *contracts = member(proof, "contracts_proof");
    struct json_object *leaf = only(member(contracts, "contract_leaves_data"));
    struct json_object *classes = member(proof, "classes_proof");
    Felt block, state, class_hash, nonce;
    if (!json_object_is_type(classes, json_type_array) || json_object_array_length(classes) ||
        !field(global, "block_hash", &block) || !equal(block, *parent_hash) ||
        !field(global, "contracts_tree_root", &p->contracts) ||
        !field(global, "classes_tree_root", &p->classes) ||
        !state_root(&state, p->contracts, p->classes) || !equal(state, *old_root) ||
        !field(leaf, "class_hash", &class_hash) || !equal(class_hash, zero) ||
        !field(leaf, "nonce", &nonce) || !equal(nonce, zero) ||
        !field(leaf, "storage_root", &p->storage) || equal(p->storage, zero))
        return 0;

    p->accounts = member(contracts, "nodes");
    p->slots = only(member(proof, "contracts_storage_proofs"));
    return 1;
}

int snos_verify_alias(struct json_object *proof, const Felt *old_root,
                      const Felt *parent_hash, const Felt *value)
{
    const Felt address = {{2}};
    SystemProof p;
    Felt unchanged, leaf;
    /* A no-op replacement checks the terminal value and rebuilds every
     * path node. An absent key cannot authenticate a nonzero counter. */
    return value && felt_valid(value) && !equal(*value, zero) &&
           system_proof(&p, proof, old_root, parent_hash) &&
           update(p.slots, p.storage, zero, *value, *value, &unchanged) &&
           equal(unchanged, p.storage) && system_leaf(&leaf, p.storage) &&
           update(p.accounts, p.contracts, address, leaf, leaf, &unchanged) &&
           equal(unchanged, p.contracts);
}

int snos_empty_transition(struct json_object *proof, const Felt *old_root, const Felt *new_root,
                          uint64_t height, const Felt *historical_hash, const Felt *parent_hash)
{
    SystemProof p;
    if (height <= 10 || !new_root || !historical_hash || !felt_valid(new_root) ||
        !felt_valid(historical_hash) || equal(*historical_hash, zero) ||
        !system_proof(&p, proof, old_root, parent_hash))
        return 0;
    const Felt key = {{height - 10}};
    Felt changed_storage, before, after, changed_contracts, state;
    return update(p.slots, p.storage, key, zero, *historical_hash, &changed_storage) &&
           system_leaf(&before, p.storage) && system_leaf(&after, changed_storage) &&
           update(p.accounts, p.contracts, one, before, after, &changed_contracts) &&
           state_root(&state, changed_contracts, p.classes) && equal(state, *new_root);
}
