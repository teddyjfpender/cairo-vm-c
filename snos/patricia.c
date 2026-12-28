/* Starknet height-251 Patricia proofs for contracts, storage and classes.
 * No post-state proof is used. */
#include "patricia.h"
#include "account.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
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
typedef struct { Node *nodes; size_t n; } PathSet;
static int compare_node(const void *a, const void *b);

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
    /* Callers guarantee offset + length <= TREE_HEIGHT. */
    unsigned first = offset / 64, shift = offset % 64;
    for (unsigned i = 0; 64*i < length; ++i) {
        unsigned long word = x.limb[first+i] >> shift;
        if (shift && first+i < 3) word |= x.limb[first+i+1] << (64-shift);
        if (length - 64*i < 64) word &= (1UL << (length - 64*i)) - 1;
        out.limb[i] = word;
    }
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

static int fast_pair(Felt *out, Felt a, Felt b, const CvmPedersenTable *table);

/* Starknet's two-input Poseidon is the first word after permuting
 * (a,b,2). The state commitment above the two tries uses hash-many. */
static int poseidon_pair(Felt *out, Felt a, Felt b)
{
    Felt s[3] = {a,b,{{2}}};
    if (!cvm_poseidon(s,s)) return 0;
    *out = s[0];
    return 1;
}

typedef enum { PEDERSEN_TREE, CLASS_TREE } TreeKind;

static int read_node(struct json_object *row, Node *n, const CvmPedersenTable *table,
                     const PathSet *previous, TreeKind kind)
{
    struct json_object *body = member(row, "node");
    if (!field(row, "node_hash", &n->hash) || equal(n->hash, zero) ||
        !json_object_is_type(body, json_type_object))
        return 0;
    n->used = 0;
    if (json_object_object_length(body) == 2) {
        n->length = 0;
        if (!field(body, "left", &n->first) || !field(body, "right", &n->second) ||
            equal(n->first, zero) || equal(n->second, zero))
            return 0;
    } else {
        struct json_object *len = member(body, "length");
        if (json_object_object_length(body) != 3 || !json_object_is_type(len, json_type_int) ||
            json_object_get_int64(len) < 1 || json_object_get_int64(len) > TREE_HEIGHT)
            return 0;
        n->length = (unsigned)json_object_get_int64(len);
        if (!field(body, "child", &n->first) || equal(n->first, zero) ||
            !field(body, "path", &n->second) ||
            !equal(slice(n->second, 0, n->length), n->second))
            return 0;
    }
    /* A repeated node hash alone is insufficient. Check the complete
     * decoded body, including branch vs edge, before reusing its digest. */
    if (kind == PEDERSEN_TREE && previous && previous->n) {
        const Node *known = bsearch(n,previous->nodes,previous->n,sizeof *n,compare_node);
        if (known && known->length == n->length && equal(known->first,n->first) &&
            equal(known->second,n->second)) return 1;
    }
    Felt computed;
    if (kind == CLASS_TREE) {
        if (!poseidon_pair(&computed,n->first,n->second)) return 0;
    } else if (!fast_pair(&computed,n->first,n->second,table)) return 0;
    if (n->length) {
        Felt length = {{n->length}};
        felt_add(&computed,&computed,&length);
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
        if (!read_node(json_object_array_get_idx(proof, i), &nodes[i], NULL, NULL, PEDERSEN_TREE))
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
    /* Membership without a change. Every parent digest and the terminal
     * value have just been checked. Avoid hashing the same path again. */
    if (!h && equal(value, old)) {
        *out = root;
        return 1;
    }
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
    /* An absent key cannot authenticate a nonzero counter. */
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

/* Hash each proof record once, then reuse the index across requested keys.
 * A divergent edge proves absence. A missing node is never absence. */
typedef struct { Felt key, value; } Opened;
struct SnosAccount {
    SnosLeaf leaf;
    PathSet contracts, storage;
    Felt contracts_root, class_root;
    Felt parent, state, leaf_hash;
    size_t count;
    Opened slots[];
};

static int compare_key(const Felt *a, const Felt *b)
{
    for (int i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

static int compare_node(const void *a, const void *b)
{
    return compare_key(&((const Node *)a)->hash, &((const Node *)b)->hash);
}

static int lookup(Node *nodes, size_t count, Felt root, Felt key, Felt *value)
{
    Felt cursor = root;
    unsigned h = TREE_HEIGHT;
    int was_edge = 0;
    while (h && !equal(cursor, zero)) {
        Node target = {.hash = cursor};
        Node *n = bsearch(&target, nodes, count, sizeof *nodes, compare_node);
        if (!n || n->length > h || (was_edge && n->length)) return 0;
        n->used = 1;
        was_edge = n->length != 0;
        if (was_edge) {
            h -= n->length;
            if (!equal(slice(key, h, n->length), n->second)) {
                *value = zero;
                return 1;
            }
            cursor = n->first;
        } else {
            cursor = bit(key, --h) ? n->second : n->first;
        }
    }
    *value = cursor;
    return 1;
}

static int openings(struct json_object *array, Felt root, Opened *slots, size_t count,
                    const CvmPedersenTable *table, PathSet *keep, const PathSet *previous,
                    TreeKind kind)
{
    if (!json_object_is_type(array, json_type_array)) return 0;
    size_t len = json_object_array_length(array);
    /* Retain the single-response limit for ordinary RPC openings. */
    if (len > (count > SNOS_MAX_KEYS ? 32768u : 8192u) || len > count * TREE_HEIGHT)
        return 0;
    Node *nodes = calloc(len ? len : 1, sizeof *nodes);
    if (!nodes) return 0;
    int ok = 0;
    for (size_t i = 0; i < len; ++i)
        if (!read_node(json_object_array_get_idx(array, i), nodes+i, table, previous, kind))
            goto done;
    qsort(nodes, len, sizeof *nodes, compare_node);
    for (size_t i = 1; i < len; ++i)
        if (equal(nodes[i-1].hash, nodes[i].hash)) goto done;
    for (size_t i = 0; i < count; ++i)
        if (!lookup(nodes, len, root, slots[i].key, &slots[i].value)) goto done;
    for (size_t i = 0; i < len; ++i)
        if (!nodes[i].used) goto done;
    *keep = (PathSet){nodes,len};
    nodes = NULL;
    ok = 1;
done:
    free(nodes);
    return ok;
}

static int empty_array(struct json_object *a)
{
    return json_object_is_type(a,json_type_array) && !json_object_array_length(a);
}

int snos_class_open(const struct json_object *body, const Felt *old_root,
                    const Felt *parent_hash, const Felt *class_hashes,
                    const Felt *compiled_hashes, size_t count)
{
    if (!body || !old_root || !parent_hash || !class_hashes || !compiled_hashes ||
        !count || count > SNOS_MAX_KEYS || !felt_valid(old_root) || !felt_valid(parent_hash))
        return 0;
    Opened slots[SNOS_MAX_KEYS];
    for (size_t i = 0; i < count; ++i) {
        if ((class_hashes[i].limb[3] >> 59) ||
            (i && compare_key(class_hashes+i-1,class_hashes+i) >= 0) ||
            !felt_valid(compiled_hashes+i) || equal(compiled_hashes[i],zero))
            return 0;
        slots[i].key = class_hashes[i];
    }
    struct json_object *proof = (struct json_object *)body;
    struct json_object *global = member(proof,"global_roots");
    struct json_object *contracts = member(proof,"contracts_proof");
    Felt block, accounts, classes, state;
    if (!empty_array(member(contracts,"nodes")) ||
        !empty_array(member(contracts,"contract_leaves_data")) ||
        !empty_array(member(proof,"contracts_storage_proofs")) ||
        !field(global,"block_hash",&block) || !equal(block,*parent_hash) ||
        !field(global,"contracts_tree_root",&accounts) ||
        !field(global,"classes_tree_root",&classes) || equal(classes,zero) ||
        !state_root(&state,accounts,classes) || !equal(state,*old_root))
        return 0;

    /* CONTRACT_CLASS_LEAF_V0, starkware-libs/sequencer 8834bbc5,
     * crates/starknet_committer/src/hash_function/hash.rs. */
    Felt tag;
    PathSet paths;
    if (!felt_parse(&tag,"0x434f4e54524143545f434c4153535f4c4541465f5630") ||
        !openings(member(proof,"classes_proof"),classes,slots,count,NULL,&paths,NULL,CLASS_TREE))
        return 0;
    free(paths.nodes);
    for (size_t i = 0; i < count; ++i) {
        Felt leaf;
        if (equal(slots[i].value,zero) || !poseidon_pair(&leaf,tag,compiled_hashes[i]) ||
            !equal(slots[i].value,leaf)) return 0;
    }
    return 1;
}

static int fast_pair(Felt *out, Felt a, Felt b, const CvmPedersenTable *table)
{
    const Felt in[2] = {a,b};
    return cvm_pedersen_fast(out, in, table);
}

SnosAccount *snos_account_open(const struct json_object *body, const Felt *old_root,
                               const Felt *parent_hash, const Felt *address,
                               const Felt *keys, size_t count, const CvmPedersenTable *table)
{
    return snos_account_open_reusing(NULL,body,old_root,parent_hash,address,keys,count,table);
}

SnosAccount *snos_account_open_reusing(const SnosAccount *previous,
                               const struct json_object *body, const Felt *old_root,
                               const Felt *parent_hash, const Felt *address,
                               const Felt *keys, size_t count, const CvmPedersenTable *table)
{
    if (!body || !old_root || !parent_hash || !address || !keys ||
        !count || count > SNOS_MAX_OPEN_KEYS || address->limb[3] >> 59) return NULL;
    for (size_t i = 0; i < count; ++i)
        if ((keys[i].limb[3] >> 59) || (i && compare_key(keys+i-1, keys+i) >= 0))
            return NULL;
    /* json-c's borrowed member accessors are not const-qualified. */
    struct json_object *proof = (struct json_object *)body;
    struct json_object *global = member(proof, "global_roots");
    struct json_object *contracts = member(proof, "contracts_proof");
    struct json_object *leaf = only(member(contracts, "contract_leaves_data"));
    struct json_object *classes = member(proof, "classes_proof");
    SnosLeaf l = {.address = *address};
    Felt block, state, accounts, class_root, hash;
    if (!json_object_is_type(classes, json_type_array) || json_object_array_length(classes) ||
        !field(global, "block_hash", &block) || !equal(block,*parent_hash) ||
        !field(global, "contracts_tree_root", &accounts) ||
        !field(global, "classes_tree_root", &class_root) ||
        !field(leaf, "class_hash", &l.class_hash) || !field(leaf, "nonce", &l.nonce) ||
        !field(leaf, "storage_root", &l.storage_root))
        return NULL;
    if (previous && (!equal(previous->parent,block) || !equal(previous->state,*old_root) ||
        !equal(previous->contracts_root,accounts) || !equal(previous->class_root,class_root)))
        previous = NULL;
    if (previous) state = previous->state;
    else if (!state_root(&state,accounts,class_root) || !equal(state,*old_root)) return NULL;
    int same_leaf = previous && equal(previous->leaf.address,*address) &&
                    equal(previous->leaf.storage_root,l.storage_root) &&
                    equal(previous->leaf.class_hash,l.class_hash) &&
                    equal(previous->leaf.nonce,l.nonce);
    if (same_leaf) hash = previous->leaf_hash;
    else if (!fast_pair(&hash, l.class_hash, l.storage_root, table) ||
             !fast_pair(&hash, hash, l.nonce, table) || !fast_pair(&hash, hash, zero, table))
        return NULL;
    Opened account = {.key = *address};
    SnosAccount *a = calloc(1,sizeof *a + count*sizeof *a->slots);
    if (!a) return NULL;
    if (!openings(member(contracts, "nodes"), accounts, &account, 1, table, &a->contracts,
                  previous ? &previous->contracts : NULL, PEDERSEN_TREE) ||
        equal(account.value,zero) || !equal(account.value,hash)) {
        snos_account_free(a);
        return NULL;
    }
    a->contracts_root = accounts;
    a->class_root = class_root;
    a->leaf = l;
    a->state = state;
    a->leaf_hash = hash;
    a->parent = block;
    a->count = count;
    for (size_t i = 0; i < count; ++i) a->slots[i].key = keys[i];
    if (!openings(only(member(proof, "contracts_storage_proofs")),
                  l.storage_root, a->slots, count, table, &a->storage,
                  same_leaf ? &previous->storage : NULL, PEDERSEN_TREE)) {
        snos_account_free(a);
        return NULL;
    }
    return a;
}

const SnosLeaf *snos_leaf(const SnosAccount *a) { return a ? &a->leaf : NULL; }

int snos_storage(const SnosAccount *a, const Felt *key, Felt *value)
{
    if (!a || !key || !value) return 0;
    size_t lo = 0, hi = a->count;
    while (lo < hi) {
        size_t mid = lo + (hi-lo)/2;
        int order = compare_key(key, &a->slots[mid].key);
        if (!order) {
            *value = a->slots[mid].value;
            return 1;
        }
        if (order < 0) hi = mid;
        else lo = mid+1;
    }
    return 0;
}

void snos_account_free(SnosAccount *a)
{
    if (!a) return;
    free(a->contracts.nodes);
    free(a->storage.nodes);
    free(a);
}

struct SnosParent {
    size_t n;
    const SnosAccount *accounts[];
};

SnosParent *snos_parent_create(const SnosInput *s, SnosAccount *const *accounts, size_t n)
{
    if (!s || !accounts || !n || n > 65536) return NULL;
    SnosParent *p = malloc(sizeof *p + n*sizeof *p->accounts);
    if (!p) return NULL;
    p->n = n;
    for (size_t i = 0; i < n; ++i) {
        const SnosAccount *a = accounts[i];
        if (!a || !equal(a->parent,s->parent_hash) || !equal(a->state,s->old_root) ||
            (i && compare_key(&accounts[i-1]->leaf.address,&a->leaf.address) >= 0)) {
            free(p);
            return NULL;
        }
        p->accounts[i] = a;
    }
    return p;
}

const SnosAccount *snos_parent_get(const SnosParent *p, const Felt *address)
{
    if (!p || !address) return NULL;
    size_t lo = 0, hi = p->n;
    while (lo < hi) {
        size_t mid = lo + (hi-lo)/2;
        const SnosAccount *a = p->accounts[mid];
        int order = compare_key(address,&a->leaf.address);
        if (!order) return a;
        if (order < 0) hi = mid;
        else lo = mid+1;
    }
    return NULL;
}

void snos_parent_free(SnosParent *p) { free(p); }

int snos_parent_matches(const SnosParent *p, const SnosInput *s)
{
    return p && s && equal(p->accounts[0]->state,s->old_root) &&
           equal(p->accounts[0]->parent,s->parent_hash);
}

/* A pending edge is kept as (child,path,length) until it meets a branch.
 * This avoids hashing intermediate unary paths and permits canonical edge
 * merges after deletion. A sealed sibling hash suffices at a branch. Its
 * preimage is required if the branch disappears. */
typedef struct {
    Felt child, path;
    unsigned length;
    int sealed;
} Part;

static int expand(const PathSet *set, Part *p, unsigned height)
{
    if (!height || !p->sealed || equal(p->child,zero)) return 1;
    Node key = {.hash = p->child};
    const Node *n = bsearch(&key,set->nodes,set->n,sizeof(Node),compare_node);
    if (!n || n->length > height) return 0;
    if (n->length) {
        p->child = n->first;
        p->path = n->second;
        p->length = n->length;
    }
    p->sealed = 0;
    return 1;
}

static int digest(Felt *out, Part p, const CvmPedersenTable *table)
{
    if (!p.length) {
        *out = p.child;
        return 1;
    }
    if (!fast_pair(out,p.child,p.path,table)) return 0;
    Felt length = {{p.length}};
    felt_add(out,out,&length);
    return 1;
}

static int apply_paths(const PathSet *set, Part *tree, unsigned h,
                       const Opened *updates, size_t n, const CvmPedersenTable *table)
{
    if (!n) return 1;
    if (!h) {
        if (n != 1) return 0;
        *tree = (Part){.child = updates[0].value};
        return 1;
    }
    if (!expand(set,tree,h)) return 0;
    int populated = !equal(tree->child,zero);
    /* Sorted keys share every prefix common to the two end keys. Traverse
     * that part of an edge at once, then prepend it to the resulting
     * compressed subtree. An empty subtree contributes no path bits. */
    unsigned limit = populated ? tree->length : h, skip = 0;
    while (skip < limit) {
        unsigned dir = bit(updates[0].key,h-1-skip);
        if ((n > 1 && dir != bit(updates[n-1].key,h-1-skip)) ||
            (populated && dir != bit(tree->path,limit-1-skip))) break;
        ++skip;
    }
    if (skip) {
        if (populated) {
            tree->length -= skip;
            tree->path = slice(tree->path,0,tree->length);
            tree->sealed = !tree->length;
        }
        if (!apply_paths(set,tree,h-skip,updates,n,table)) return 0;
        if (equal(tree->child,zero)) return 1;
        if (!expand(set,tree,h-skip) || tree->length > h-skip) return 0;
        Felt prefix = slice(updates[0].key,h-skip,skip);
        unsigned word = tree->length/64, shift = tree->length%64;
        for (unsigned i = 0; 64*i < skip; ++i) {
            tree->path.limb[word+i] |= prefix.limb[i] << shift;
            if (shift && word+i < 3)
                tree->path.limb[word+i+1] |= prefix.limb[i] >> (64-shift);
        }
        tree->length += skip;
        tree->sealed = 0;
        return 1;
    }
    Part children[2] = {0};
    if (populated) {
        if (tree->length) {
            unsigned pos = tree->length-1, dir = bit(tree->path,pos);
            children[dir] = *tree;
            children[dir].length = pos;
            children[dir].path.limb[pos/64] &= ~(1UL<<(pos%64));
            children[dir].sealed = !pos;
        } else {
            Node key = {.hash = tree->child};
            const Node *b = bsearch(&key,set->nodes,set->n,sizeof(Node),compare_node);
            if (!b || b->length) return 0;
            children[0] = (Part){.child=b->first,.sealed=1};
            children[1] = (Part){.child=b->second,.sealed=1};
        }
    }
    size_t split = 0;
    while (split < n && !bit(updates[split].key,h-1)) ++split;
    if (!apply_paths(set,children,h-1,updates,split,table) ||
        !apply_paths(set,children+1,h-1,updates+split,n-split,table)) return 0;
    int left = !equal(children[0].child,zero), right = !equal(children[1].child,zero);
    if (left && right) {
        Felt a, b, result;
        if (!digest(&a,children[0],table) || !digest(&b,children[1],table) ||
            !fast_pair(&result,a,b,table)) return 0;
        *tree = (Part){.child=result};
    } else if (left || right) {
        *tree = children[right];
        if (!expand(set,tree,h-1) || tree->length >= h) return 0;
        if (right) tree->path.limb[tree->length/64] |= 1UL<<(tree->length%64);
        ++tree->length;
        tree->sealed = 0;
    } else {
        *tree = (Part){0};
    }
    return 1;
}

static int compare_change(const void *a, const void *b)
{
    const SnosChange *x = a, *y = b;
    int order = compare_key(&x->address,&y->address);
    if (order) return order;
    if (x->nonce != y->nonce) return x->nonce < y->nonce ? -1 : 1;
    return compare_key(&x->key,&y->key);
}

static int update_leaf(const SnosAccount *a, const SnosChange *rows, size_t n,
                       const CvmPedersenTable *table, Felt *out)
{
    Felt hash, storage, nonce = a->leaf.nonce;
    if (rows[n-1].nonce) {
        const SnosChange *last = &rows[--n];
        if (!equal(last->before,nonce) || !equal(last->key,zero)) return 0;
        nonce = last->after;
    }
    if (n > a->count) return 0;
    Opened local[SNOS_MAX_KEYS];
    Opened *updates = n <= SNOS_MAX_KEYS ? local : malloc(n*sizeof *updates);
    if (!updates) return 0;
    int ok = 0;
    for (size_t i = 0; i < n; ++i) {
        Felt before;
        if (rows[i].nonce || !snos_storage(a,&rows[i].key,&before) ||
            !equal(rows[i].before,before)) goto done;
        updates[i] = (Opened){rows[i].key,rows[i].after};
    }
    Part tree = {.child=a->leaf.storage_root,.sealed=1};
    ok = apply_paths(&a->storage,&tree,TREE_HEIGHT,updates,n,table) &&
         digest(&storage,tree,table) && fast_pair(&hash,a->leaf.class_hash,storage,table) &&
         fast_pair(&hash,hash,nonce,table) && fast_pair(out,hash,zero,table);
done:
    if (updates != local) free(updates);
    return ok;
}

/* Each job owns one distinct output slot. Inputs are immutable, including
 * the optional Pedersen table. Schedule larger storage journals first,
 * preserving address order in the leaves consumed by the contracts trie. */
typedef struct {
    const SnosAccount *account;
    const SnosChange *rows;
    size_t n;
    Felt *value;
} LeafJob;

typedef struct {
    const LeafJob *jobs;
    const CvmPedersenTable *table;
    size_t count;
    atomic_size_t next, finished;
    atomic_int failed;
} LeafQueue;

static int by_work(const void *a, const void *b)
{
    const LeafJob *x = a, *y = b;
    return (x->n < y->n) - (x->n > y->n);
}

static void *leaf_worker(void *arg)
{
    LeafQueue *q = arg;
    while (!atomic_load_explicit(&q->failed,memory_order_relaxed)) {
        size_t i = atomic_fetch_add_explicit(&q->next,1,memory_order_relaxed);
        if (i >= q->count) break;
        const LeafJob *j = q->jobs+i;
        if (!update_leaf(j->account,j->rows,j->n,q->table,j->value)) {
            atomic_store(&q->failed,1);
            break;
        }
    }
    atomic_fetch_add(&q->finished,1);
    return NULL;
}

static int update_leaves(LeafJob *jobs, size_t count, const CvmPedersenTable *table,
                         size_t workers)
{
    enum { MAX_ACTIVE = 6 };
    pthread_t threads[MAX_ACTIVE-1];
    if (workers > count) workers = count;
    if (workers > MAX_ACTIVE) workers = MAX_ACTIVE;
    qsort(jobs,count,sizeof *jobs,by_work);
    LeafQueue queue = {.jobs=jobs,.table=table,.count=count};
    size_t started = 0;
    for (; started+1 < workers; ++started) {
        if (pthread_create(threads+started,NULL,leaf_worker,&queue)) {
            atomic_store(&queue.failed,1);
            break;
        }
    }
    leaf_worker(&queue);
    for (size_t i = 0; i < started; ++i)
        if (pthread_join(threads[i],NULL)) atomic_store(&queue.failed,1);
    /* Even a failed join must not release storage a worker still uses. */
    while (atomic_load(&queue.finished) < started+1) {}
    return !atomic_load(&queue.failed);
}

int snos_parent_root_parallel(const SnosParent *p, const SnosChange *changes, size_t n,
                              const CvmPedersenTable *table, size_t workers, Felt *out)
{
    if (!p || !out || !changes || !n || n > 262144 || !workers || workers > 64) return 0;
    const SnosAccount *base = p->accounts[0];
    const SnosChange *rows = changes;
    SnosChange *sorted = NULL;
    Opened single, *leaves = NULL;
    LeafJob *jobs = NULL;
    PathSet set = {0};
    int ok = 0;
    /* RPC deltas already arrive sorted. Preserve caller order for journals
     * from other sources and pay for sorting only if necessary. */
    for (size_t i = 1; i < n; ++i) {
        if (compare_change(rows+i-1,rows+i) <= 0) continue;
        sorted = malloc(n*sizeof *sorted);
        if (!sorted) return 0;
        memcpy(sorted,changes,n*sizeof *sorted);
        qsort(sorted,n,sizeof *sorted,compare_change);
        rows = sorted;
        break;
    }
    size_t addresses = 1;
    for (size_t i = 0; i < n; ++i) {
        const SnosChange *r = rows+i;
        if ((r->nonce != 0 && r->nonce != 1) || !felt_valid(&r->after) ||
            equal(r->before,r->after) || (i && !compare_change(r-1,r))) goto done;
        if (i && !equal(r[-1].address,r->address)) ++addresses;
    }
    if (addresses > p->n) goto done;
    leaves = addresses == 1 ? &single : malloc(addresses*sizeof *leaves);
    if (!leaves) goto done;
    if (workers > 1 && addresses > 1) {
        jobs = malloc(addresses*sizeof *jobs);
        if (!jobs) goto done;
    }
    const PathSet *paths = &set;
    size_t count = 0, cap = 0;
    for (size_t i = 0; i < n;) {
        size_t end = i+1;
        while (end < n && equal(rows[end].address,rows[i].address)) ++end;
        const SnosAccount *a = snos_parent_get(p,&rows[i].address);
        if (!a || count == p->n || !equal(a->contracts_root,base->contracts_root) ||
            !equal(a->class_root,base->class_root)) goto done;
        if (jobs) jobs[count] = (LeafJob){a,rows+i,end-i,&leaves[count].value};
        else if (!update_leaf(a,rows+i,end-i,table,&leaves[count].value)) goto done;
        leaves[count++].key = rows[i].address;
        if (addresses == 1) {
            paths = &a->contracts;
            break;
        }
        /* Paths from distinct accounts can share ancestors. Reuse each
         * locally authenticated record via its canonical hash. */
        size_t need = set.n + a->contracts.n;
        if (need > 524288) goto done;
        if (need > cap) {
            cap = 256;
            while (cap < need) cap *= 2;
            Node *more = realloc(set.nodes,cap*sizeof(Node));
            if (!more) goto done;
            set.nodes = more;
        }
        memcpy(set.nodes + set.n,a->contracts.nodes,a->contracts.n*sizeof(Node));
        set.n = need;
        i = end;
    }
    if (jobs && !update_leaves(jobs,count,table,workers)) goto done;
    if (set.n) qsort(set.nodes,set.n,sizeof(Node),compare_node);
    Part tree = {.child=base->contracts_root,.sealed=1};
    Felt contracts, state;
    if (apply_paths(paths,&tree,TREE_HEIGHT,leaves,count,table) &&
        digest(&contracts,tree,table) && state_root(&state,contracts,base->class_root)) {
        *out = state;
        ok = 1;
    }
done:
    free(jobs);
    free(set.nodes);
    if (leaves != &single) free(leaves);
    free(sorted);
    return ok;
}

int snos_parent_root(const SnosParent *p, const SnosChange *changes, size_t n,
                     const CvmPedersenTable *table, Felt *out)
{
    return snos_parent_root_parallel(p,changes,n,table,1,out);
}

static int order_felts(const void *a, const void *b) { return compare_key(a,b); }

size_t snos_deletion_keys(const SnosAccount *a, const Felt *deletions, size_t n,
                          Felt keys[SNOS_MAX_KEYS])
{
    if (!a || !keys || a->count > SNOS_MAX_KEYS || n > a->count || (n && !deletions)) return 0;
    size_t count = a->count;
    for (size_t i = 0; i < count; ++i) keys[i] = a->slots[i].key;
    for (size_t i = 0; i < n; ++i) {
        Felt key = deletions[i], value, cursor = a->leaf.storage_root;
        if (!snos_storage(a,&key,&value) || equal(value,zero)) return 0;
        unsigned h = TREE_HEIGHT, probe = TREE_HEIGHT;
        while (h) {
            Node target = {.hash=cursor};
            const Node *node = bsearch(&target,a->storage.nodes,a->storage.n,
                                       sizeof(Node),compare_node);
            if (!node || node->length > h) return 0;
            if (node->length) {
                h -= node->length;
                cursor = node->first;
                continue;
            }
            unsigned dir = bit(key,--h);
            cursor = dir ? node->second : node->first;
            target.hash = dir ? node->first : node->second;
            /* Walk from the root down. Only the deepest sealed sibling
             * can need opening. Any higher sealed sibling still has that
             * intact subtree on its other side after all deletions. */
            if (h && !bsearch(&target,a->storage.nodes,a->storage.n,
                               sizeof(Node),compare_node)) probe = h;
        }
        if (probe == TREE_HEIGHT) continue;
        key.limb[probe/64] ^= 1UL<<(probe%64);
        /* Select one representative per sibling prefix. */
        for (unsigned k = 0; k < probe/64; ++k) key.limb[k] = 0;
        key.limb[probe/64] &= ~((1UL<<(probe%64))-1);
        size_t j = 0;
        while (j < count && !equal(keys[j],key)) ++j;
        if (j == count) {
            if (count == SNOS_MAX_KEYS) return 0;
            keys[count++] = key;
        }
    }
    qsort(keys,count,sizeof *keys,order_felts);
    return count;
}
