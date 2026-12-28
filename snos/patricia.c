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
_Static_assert(TREE_HEIGHT <= 255, "node height fits in a byte");

typedef struct {
    Felt hash;
    Felt first, second; /* left, right for a branch or child, path for an edge */
    unsigned short length; /* zero denotes a branch, at most TREE_HEIGHT */
    unsigned char side;
    unsigned char used;    /* boolean or highest reachable height */
} Node;
/* Every successor retains all original account openings, directly or
 * via origin. Index their immutable contract records once by pointer. */
typedef struct {
    atomic_size_t refs;
    size_t n;
    const Node *nodes[];
} ContractIndex;

typedef struct PathSet {
    Node *nodes;
    size_t n;
    const struct PathSet *base;
    ContractIndex *contracts;
} PathSet;
static int compare_node(const void *a, const void *b);
static const Node *find_node(const PathSet *set, Felt hash);

static int same_node(const Node *a, const Node *b)
{
    return a->length == b->length && !memcmp(&a->first,&b->first,sizeof(Felt)) &&
           !memcmp(&a->second,&b->second,sizeof(Felt));
}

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

static int fast_pair(Felt *out, Felt a, Felt b, const CvmPedersenTable *table)
{
    const Felt in[2] = {a,b};
    return cvm_pedersen_fast(out, in, table);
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

static int edge(Felt *out, Felt child, Felt path, unsigned length, const CvmPedersenTable *table)
{
    if (!length) {
        *out = child;
        return 1;
    }
    const Felt len = {{length}};
    if (!fast_pair(out, child, path, table))
        return 0;
    felt_add(out, out, &len);
    return 1;
}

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
    if (kind == PEDERSEN_TREE && previous) {
        const Node *known = find_node(previous,n->hash);
        if (known) return same_node(known,n);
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
static int split_edge(const Node *n, unsigned h, Felt key, Felt value, Felt *out,
                      const CvmPedersenTable *table)
{
    unsigned same = 0;
    while (same < n->length && bit(key, h - 1 - same) == bit(n->second, n->length - 1 - same))
        ++same;
    if (same == n->length)
        return 0;
    unsigned below = h - same - 1, tail = n->length - same - 1;
    unsigned side = bit(key, below);
    Felt child[2], branch;
    return edge(&child[side], value, slice(key, 0, below), below, table) &&
           edge(&child[1 - side], n->first, slice(n->second, 0, tail), tail, table) &&
           fast_pair(&branch, child[0], child[1], table) &&
           edge(out, branch, slice(key, below + 1, same), same, table);
}

/* Single-path proofs may arrive in any order. Every record must be used
 * exactly once. The work space is bounded by the fixed trie height. */
static int update(struct json_object *proof, Felt root, Felt key, Felt old, Felt value, Felt *out,
                  const CvmPedersenTable *table)
{
    Node nodes[TREE_HEIGHT], *path[TREE_HEIGHT];
    if (!json_object_is_type(proof, json_type_array) ||
        json_object_array_length(proof) > TREE_HEIGHT || equal(value, zero))
        return 0;
    size_t count = json_object_array_length(proof);
    for (size_t i = 0; i < count; ++i) {
        if (!read_node(json_object_array_get_idx(proof, i), &nodes[i], table, NULL, PEDERSEN_TREE))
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
                if (!equal(old, zero) || !split_edge(n, h, key, value, &replacement, table))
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
            if (!edge(&replacement, replacement, n->second, n->length, table))
                return 0;
        } else if (!fast_pair(&replacement, n->side ? n->first : replacement,
                              n->side ? replacement : n->second, table)) {
            return 0;
        }
    }
    *out = replacement;
    return 1;
}

/* For both reserved contracts the supported profile requires zero class and nonce. */
static int system_leaf(Felt *out, Felt storage, const CvmPedersenTable *table)
{
    return fast_pair(out,zero,storage,table) && fast_pair(out,*out,zero,table) &&
           fast_pair(out,*out,zero,table);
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
    return snos_verify_alias_with_table(proof,old_root,parent_hash,value,NULL);
}

int snos_verify_alias_with_table(struct json_object *proof, const Felt *old_root,
                                 const Felt *parent_hash, const Felt *value,
                                 const CvmPedersenTable *table)
{
    const Felt address = {{2}};
    SystemProof p;
    Felt unchanged, leaf;
    /* An absent key cannot authenticate a nonzero counter. */
    return value && felt_valid(value) && !equal(*value, zero) &&
           system_proof(&p, proof, old_root, parent_hash) &&
           update(p.slots, p.storage, zero, *value, *value, &unchanged, table) &&
           equal(unchanged, p.storage) && system_leaf(&leaf, p.storage, table) &&
           update(p.accounts, p.contracts, address, leaf, leaf, &unchanged, table) &&
           equal(unchanged, p.contracts);
}

int snos_empty_transition(struct json_object *proof, const Felt *old_root, const Felt *new_root,
                          uint64_t height, const Felt *historical_hash, const Felt *parent_hash)
{
    return snos_empty_transition_with_table(proof,old_root,new_root,height,historical_hash,
                                            parent_hash,NULL);
}

int snos_empty_transition_with_table(struct json_object *proof, const Felt *old_root,
                                     const Felt *new_root, uint64_t height,
                                     const Felt *historical_hash, const Felt *parent_hash,
                                     const CvmPedersenTable *table)
{
    SystemProof p;
    if (height <= 10 || !new_root || !historical_hash || !felt_valid(new_root) ||
        !felt_valid(historical_hash) || equal(*historical_hash, zero) ||
        !system_proof(&p, proof, old_root, parent_hash))
        return 0;
    const Felt key = {{height - 10}};
    Felt changed_storage, before, after, changed_contracts, state;
    return update(p.slots, p.storage, key, zero, *historical_hash, &changed_storage, table) &&
           system_leaf(&before, p.storage, table) && system_leaf(&after, changed_storage, table) &&
           update(p.accounts, p.contracts, one, before, after, &changed_contracts, table) &&
           state_root(&state, changed_contracts, p.classes) && equal(state, *new_root);
}

/* Hash each proof record once, then reuse the index across requested keys.
 * A divergent edge proves absence. A missing node is never absence. */
typedef struct { Felt key, value; } Opened;
struct SnosAccount {
    atomic_size_t refs;
    struct SnosAccount *origin;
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

static int compare_node_ptr(const void *a, const void *b)
{
    return compare_node(*(const Node *const *)a,*(const Node *const *)b);
}

static const Node *find_node(const PathSet *set, Felt hash)
{
    Node key = {.hash=hash};
    for (; set; set = set->base) {
        if (set->n) {
            const Node *n = bsearch(&key,set->nodes,set->n,sizeof(Node),compare_node);
            if (n) return n;
        }
        if (set->contracts) {
            const ContractIndex *index = set->contracts;
            const Node *needle = &key;
            const Node *const *hit = bsearch(&needle,index->nodes,index->n,
                                              sizeof *index->nodes,compare_node_ptr);
            if (hit) return *hit;
        }
    }
    return NULL;
}

static int preimage(const PathSet *set, const Felt *hash, SnosPreimage *out)
{
    if (!hash || !out) return 0;
    const Node *n = find_node(set,*hash);
    if (!n) return 0;
    if (n->length)
        *out = (SnosPreimage){.kind=SNOS_PATRICIA_EDGE,.edge={n->first,n->second,n->length}};
    else
        *out = (SnosPreimage){.kind=SNOS_PATRICIA_BINARY,.binary={n->first,n->second}};
    return 1;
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

static int run_jobs(size_t count, size_t workers, int (*run)(const void *,size_t),
                    const void *context);

typedef struct {
    struct json_object *array;
    Node *nodes;
    size_t count;
    const CvmPedersenTable *table;
    const PathSet *previous;
    TreeKind kind;
} NodeBatch;

enum { NODE_BATCH = 32 };

/* Read-only proof records and previously verified paths, disjoint output
 * ranges. The single sorted index and all path checks follow the join. */
static int verify_nodes(const void *ctx, size_t index)
{
    const NodeBatch *b = ctx;
    size_t first = index * NODE_BATCH;
    for (size_t i = first; i < first + NODE_BATCH && i < b->count; ++i)
        if (!read_node(json_object_array_get_idx(b->array,i),b->nodes+i,
                       b->table,b->previous,b->kind)) return 0;
    return 1;
}

static int openings(struct json_object *array, Felt root, Opened *slots, size_t count,
                    const CvmPedersenTable *table, PathSet *keep, const PathSet *previous,
                    TreeKind kind, size_t workers)
{
    if (!json_object_is_type(array, json_type_array)) return 0;
    size_t len = json_object_array_length(array);
    /* Retain the single-response limit for ordinary RPC openings. */
    if (len > (count > SNOS_MAX_KEYS ? 32768u : 8192u) || len > count * TREE_HEIGHT)
        return 0;
    Node *nodes = calloc(len ? len : 1, sizeof *nodes);
    if (!nodes) return 0;
    int ok = 0;
    NodeBatch batch = {array,nodes,len,table,previous,kind};
    size_t jobs = (len + NODE_BATCH - 1) / NODE_BATCH;
    if (workers > 1 && len >= 2 * NODE_BATCH) {
        if (!run_jobs(jobs,workers,verify_nodes,&batch)) goto done;
    } else for (size_t i = 0; i < jobs; ++i)
        if (!verify_nodes(&batch,i)) goto done;
    qsort(nodes, len, sizeof *nodes, compare_node);
    for (size_t i = 1; i < len; ++i)
        if (equal(nodes[i-1].hash, nodes[i].hash)) goto done;
    for (size_t i = 0; i < count; ++i)
        if (!lookup(nodes, len, root, slots[i].key, &slots[i].value)) goto done;
    for (size_t i = 0; i < len; ++i)
        if (!nodes[i].used) goto done;
    *keep = (PathSet){.nodes=nodes,.n=len};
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

struct SnosClassIndex {
    atomic_size_t refs;
    Felt root;
    PathSet paths;
};

static int open_classes(const struct json_object *body, const Felt *old_root,
                        const Felt *parent_hash, const Felt *class_hashes,
                        const Felt *compiled_hashes, size_t count, SnosClassIndex *keep)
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
        !openings(member(proof,"classes_proof"),classes,slots,count,NULL,&paths,NULL,CLASS_TREE,1))
        return 0;
    for (size_t i = 0; i < count; ++i) {
        Felt leaf;
        if (equal(slots[i].value,zero) || !poseidon_pair(&leaf,tag,compiled_hashes[i]) ||
            !equal(slots[i].value,leaf)) {
            free(paths.nodes);
            return 0;
        }
    }
    if (keep) {
        atomic_init(&keep->refs,1);
        keep->root = classes;
        keep->paths = paths;
    } else free(paths.nodes);
    return 1;
}

int snos_class_open(const struct json_object *body, const Felt *old_root,
                    const Felt *parent_hash, const Felt *class_hashes,
                    const Felt *compiled_hashes, size_t count)
{
    return open_classes(body,old_root,parent_hash,class_hashes,compiled_hashes,count,NULL);
}

SnosClassIndex *snos_class_open_index(const struct json_object *body, const Felt *old_root,
                                     const Felt *parent_hash, const Felt *class_hashes,
                                     const Felt *compiled_hashes, size_t count)
{
    SnosClassIndex *index = malloc(sizeof *index);
    if (!index) return NULL;
    if (!open_classes(body,old_root,parent_hash,class_hashes,compiled_hashes,count,index)) {
        free(index);
        return NULL;
    }
    return index;
}

const Felt *snos_class_root(const SnosClassIndex *index)
{
    return index ? &index->root : NULL;
}

int snos_class_preimage(const SnosClassIndex *index, const Felt *hash, SnosPreimage *out)
{
    return index && preimage(&index->paths,hash,out);
}

SnosClassIndex *snos_class_index_retain(SnosClassIndex *index)
{
    if (index) atomic_fetch_add_explicit(&index->refs,1,memory_order_relaxed);
    return index;
}

void snos_class_index_free(SnosClassIndex *index)
{
    if (!index || atomic_fetch_sub_explicit(&index->refs,1,memory_order_acq_rel) != 1) return;
    free(index->paths.nodes);
    free(index);
}

int snos_account_exists(const SnosAccount *a)
{
    return a && !equal(a->leaf_hash,zero);
}

/* Non-membership uses a divergent edge or the empty root. Never infer it
 * from a failed opening or untrusted zero-valued account metadata. */
SnosAccount *snos_account_absent(const struct json_object *body, const Felt *old_root,
                                 const Felt *parent_hash, const Felt *address,
                                 const Felt *keys, size_t count, const CvmPedersenTable *table)
{
    if (!body || !old_root || !parent_hash || !address || !keys || !count ||
        count > SNOS_MAX_OPEN_KEYS || address->limb[3] >> 59) return NULL;
    for (size_t i = 0; i < count; ++i)
        if ((keys[i].limb[3] >> 59) || (i && compare_key(keys+i-1,keys+i) >= 0))
            return NULL;
    struct json_object *proof = (struct json_object *)body;
    struct json_object *global = member(proof,"global_roots");
    struct json_object *contracts = member(proof,"contracts_proof");
    Felt block, state, accounts, classes;
    if (!empty_array(member(proof,"classes_proof")) ||
        !empty_array(member(proof,"contracts_storage_proofs")) ||
        !empty_array(member(contracts,"contract_leaves_data")) ||
        !field(global,"block_hash",&block) || !equal(block,*parent_hash) ||
        !field(global,"contracts_tree_root",&accounts) ||
        !field(global,"classes_tree_root",&classes) ||
        !state_root(&state,accounts,classes) || !equal(state,*old_root)) return NULL;
    SnosAccount *a = calloc(1,sizeof *a + count*sizeof *a->slots);
    if (!a) return NULL;
    atomic_init(&a->refs,1);
    Opened account = {.key=*address};
    if (!openings(member(contracts,"nodes"),accounts,&account,1,table,&a->contracts,
                  NULL,PEDERSEN_TREE,1) || !equal(account.value,zero)) {
        snos_account_free(a);
        return NULL;
    }
    a->contracts_root = accounts;
    a->class_root = classes;
    a->leaf.address = *address;
    a->state = state;
    a->parent = block;
    a->count = count;
    for (size_t i = 0; i < count; ++i) a->slots[i].key = keys[i];
    return a;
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
    return snos_account_open_parallel(previous,body,old_root,parent_hash,address,keys,count,table,1);
}

SnosAccount *snos_account_open_parallel(const SnosAccount *previous,
                               const struct json_object *body, const Felt *old_root,
                               const Felt *parent_hash, const Felt *address,
                               const Felt *keys, size_t count, const CvmPedersenTable *table,
                               size_t workers)
{
    if (!workers || workers > 64 || !body || !old_root || !parent_hash || !address || !keys ||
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
    /* A state digest can be reused only under identical roots. Individual
     * already verified node bodies remain facts even across a reorg. Verify
     * reachability, leaf membership and requested storage paths anew. */
    int same_state = previous && equal(previous->state,*old_root) &&
                     equal(previous->contracts_root,accounts) && equal(previous->class_root,class_root);
    if (same_state) state = previous->state;
    else if (!state_root(&state,accounts,class_root) || !equal(state,*old_root)) return NULL;
    int same_account = previous && equal(previous->leaf.address,*address);
    int same_leaf = same_account && snos_account_exists(previous) &&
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
    atomic_init(&a->refs,1);
    if (!openings(member(contracts, "nodes"), accounts, &account, 1, table, &a->contracts,
                  previous ? &previous->contracts : NULL, PEDERSEN_TREE,workers) ||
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
                  same_account ? &previous->storage : NULL, PEDERSEN_TREE,workers)) {
        snos_account_free(a);
        return NULL;
    }
    return a;
}

const SnosLeaf *snos_leaf(const SnosAccount *a) { return a ? &a->leaf : NULL; }
const Felt *snos_leaf_hash(const SnosAccount *a) { return a ? &a->leaf_hash : NULL; }

int snos_storage_preimage(const SnosAccount *a, const Felt *hash, SnosPreimage *out)
{
    return a && preimage(&a->storage,hash,out);
}

static size_t slot_index(const SnosAccount *a, const Felt *key)
{
    size_t lo = 0, hi = a->count;
    while (lo < hi) {
        size_t mid = lo + (hi-lo)/2;
        int order = compare_key(key, &a->slots[mid].key);
        if (!order) return mid;
        if (order < 0) hi = mid;
        else lo = mid+1;
    }
    return a->count;
}

int snos_storage(const SnosAccount *a, const Felt *key, Felt *value)
{
    if (!a || !key || !value) return 0;
    size_t i = slot_index(a,key);
    if (i == a->count) return 0;
    *value = a->slots[i].value;
    return 1;
}

void snos_account_free(SnosAccount *a)
{
    if (!a || atomic_fetch_sub(&a->refs,1) != 1) return;
    if (a->origin) snos_account_free(a->origin);
    else free(a->contracts.nodes);
    free(a->storage.nodes);
    free(a);
}

static SnosAccount *retain(SnosAccount *a)
{
    atomic_fetch_add_explicit(&a->refs,1,memory_order_relaxed);
    return a;
}

struct SnosParent {
    atomic_size_t refs;
    size_t n;
    int owned;
    uint32_t height;
    Felt parent, state, contracts_root, class_root;
    PathSet patch;
    SnosAccount *accounts[];
};

/* The number of pointers is bounded by 65536 single-address openings
 * of at most TREE_HEIGHT records each. Deduplicate shared ancestors.
 * If two proofs disagree on a body, never select one by sort order. */
static ContractIndex *contract_index(SnosAccount *const *accounts, size_t n)
{
    size_t total = 0;
    for (size_t i = 0; i < n; ++i) total += accounts[i]->contracts.n;
    ContractIndex *index = malloc(sizeof *index + total*sizeof *index->nodes);
    if (!index) return NULL;
    size_t used = 0;
    for (size_t i = 0; i < n; ++i) {
        const PathSet *set = &accounts[i]->contracts;
        for (size_t j = 0; j < set->n; ++j) index->nodes[used++] = set->nodes+j;
    }
    qsort(index->nodes,total,sizeof *index->nodes,compare_node_ptr);
    used = 0;
    for (size_t i = 0; i < total; ++i) {
        const Node *next = index->nodes[i];
        if (used && equal(next->hash,index->nodes[used-1]->hash)) {
            const Node *prev = index->nodes[used-1];
            if (!same_node(prev,next)) {
                free(index);
                return NULL;
            }
        } else index->nodes[used++] = next;
    }
    if (used < total) {
        ContractIndex *smaller = realloc(index,sizeof *index + used*sizeof *index->nodes);
        if (smaller) index = smaller;
    }
    atomic_init(&index->refs,1);
    index->n = used;
    return index;
}

SnosParent *snos_parent_create(const SnosInput *s, SnosAccount *const *accounts, size_t n)
{
    if (!s || !accounts || !n || n > 65536) return NULL;
    SnosParent *p = calloc(1,sizeof *p + n*sizeof *p->accounts);
    if (!p) return NULL;
    atomic_init(&p->refs,1);
    p->n = n;
    for (size_t i = 0; i < n; ++i) {
        SnosAccount *a = accounts[i];
        if (!a || a->origin || !equal(a->parent,s->parent_hash) || !equal(a->state,s->old_root) ||
            !equal(a->contracts_root,accounts[0]->contracts_root) ||
            !equal(a->class_root,accounts[0]->class_root) ||
            (i && compare_key(&accounts[i-1]->leaf.address,&a->leaf.address) >= 0)) {
            free(p);
            return NULL;
        }
        p->accounts[i] = a;
    }
    p->patch.contracts = contract_index(accounts,n);
    if (!p->patch.contracts) {
        free(p);
        return NULL;
    }
    p->height = s->height;
    p->parent = s->parent_hash;
    p->state = s->old_root;
    p->contracts_root = accounts[0]->contracts_root;
    p->class_root = accounts[0]->class_root;
    return p;
}

static size_t parent_index(const SnosParent *p, const Felt *address)
{
    size_t lo = 0, hi = p->n;
    while (lo < hi) {
        size_t mid = lo + (hi-lo)/2;
        const SnosAccount *a = p->accounts[mid];
        int order = compare_key(address,&a->leaf.address);
        if (!order) return mid;
        if (order < 0) hi = mid;
        else lo = mid+1;
    }
    return p->n;
}

const SnosAccount *snos_parent_get(const SnosParent *p, const Felt *address)
{
    if (!p || !address) return NULL;
    size_t i = parent_index(p,address);
    return i < p->n ? p->accounts[i] : NULL;
}

/* Adding only new addresses preserves every existing node owner. Merge
 * the already sorted pointer lists, without sorting old proof rows again.
 * A replacement instead rebuilds the index from the remaining owners. */
static ContractIndex *add_contracts(const ContractIndex *base, SnosAccount *const *more, size_t n)
{
    ContractIndex *extra = contract_index(more,n);
    if (!extra) return NULL;
    size_t total = base->n + extra->n;
    ContractIndex *out = malloc(sizeof *out + total*sizeof *out->nodes);
    if (out) {
        size_t i = 0, j = 0, used = 0;
        while (i < base->n && j < extra->n) {
            int order = compare_node(base->nodes[i],extra->nodes[j]);
            if (!order && !same_node(base->nodes[i],extra->nodes[j])) {
                free(out);
                free(extra);
                return NULL;
            }
            out->nodes[used++] = order > 0 ? extra->nodes[j] : base->nodes[i];
            if (order <= 0) ++i;
            if (order >= 0) ++j;
        }
        if (i < base->n) {
            memcpy(out->nodes+used,base->nodes+i,(base->n-i)*sizeof *out->nodes);
            used += base->n-i;
        }
        if (j < extra->n) {
            memcpy(out->nodes+used,extra->nodes+j,(extra->n-j)*sizeof *out->nodes);
            used += extra->n-j;
        }
        atomic_init(&out->refs,1);
        out->n = used;
    }
    free(extra);
    return out;
}

/* A replacement proof must cover all previously visible keys. Both sets
 * are strictly ordered. Never fill a missing key from unproved state. */
static int covers(const SnosAccount *a, const SnosAccount *old)
{
    if (a->count <= old->count || !equal(a->leaf_hash,old->leaf_hash) ||
        !equal(a->leaf.storage_root,old->leaf.storage_root) ||
        !equal(a->leaf.nonce,old->leaf.nonce) || !equal(a->leaf.class_hash,old->leaf.class_hash))
        return 0;
    size_t i = 0;
    for (size_t j = 0; j < a->count && i < old->count; ++j) {
        if (!equal(a->slots[j].key,old->slots[i].key)) continue;
        if (!equal(a->slots[j].value,old->slots[i].value)) return 0;
        ++i;
    }
    return i == old->count;
}

SnosParent *snos_parent_extend(const SnosParent *p, SnosAccount *const *more, size_t count)
{
    if (!p || !more || !count || count > 65536) return NULL;
    size_t n = p->n;
    for (size_t j = 0; j < count; ++j) {
        SnosAccount *a = more[j];
        if (!a || a->origin || !equal(a->parent,p->parent) || !equal(a->state,p->state) ||
            !equal(a->contracts_root,p->contracts_root) || !equal(a->class_root,p->class_root) ||
            (j && compare_key(&more[j-1]->leaf.address,&a->leaf.address) >= 0))
            return NULL;
        const SnosAccount *old = snos_parent_get(p,&a->leaf.address);
        if (old) {
            if (!covers(a,old)) return NULL;
        } else if (++n > 65536) return NULL;
        for (size_t k = 0; k < a->contracts.n; ++k) {
            const Node *added = a->contracts.nodes+k;
            const Node *prior = find_node(&p->patch,added->hash);
            if (prior && !same_node(added,prior)) return NULL;
        }
    }

    SnosParent *q = calloc(1,sizeof *q + n*sizeof *q->accounts);
    if (!q) return NULL;
    atomic_init(&q->refs,1);
    q->owned = 1;
    q->n = n;
    q->parent = p->parent;
    q->state = p->state;
    q->height = p->height;
    q->contracts_root = p->contracts_root;
    q->class_root = p->class_root;
    size_t i = 0, j = 0;
    for (size_t k = 0; k < n; ++k) {
        int order = i == p->n ? 1 : j == count ? -1 :
                    compare_key(&p->accounts[i]->leaf.address,&more[j]->leaf.address);
        q->accounts[k] = retain(order < 0 ? p->accounts[i] : more[j]);
        if (order <= 0) ++i;
        if (order >= 0) ++j;
    }
    /* Rebuild the pointer index. Keeping p's index alive alone would
     * leave it pointing into a discarded account after replacement.
     * Keep the committed overlay as well. An unchanged account can still
     * need an ancestor computed while advancing an earlier block. */
    q->patch.contracts = n == p->n + count ? add_contracts(p->patch.contracts,more,count) :
                         contract_index(q->accounts,n);
    if (!q->patch.contracts) goto fail;
    if (p->patch.n) {
        size_t bytes = p->patch.n*sizeof(Node);
        q->patch.nodes = malloc(bytes);
        if (!q->patch.nodes) goto fail;
        memcpy(q->patch.nodes,p->patch.nodes,bytes);
        q->patch.n = p->patch.n;
    }
    return q;
fail:
    snos_parent_free(q);
    return NULL;
}

int snos_parent_roots(const SnosParent *p, Felt *contracts, Felt *classes)
{
    if (!p || !contracts || !classes || contracts == classes) return 0;
    *contracts = p->contracts_root;
    *classes = p->class_root;
    return 1;
}

int snos_parent_preimage(const SnosParent *p, const Felt *hash, SnosPreimage *out)
{
    return p && preimage(&p->patch,hash,out);
}

SnosParent *snos_parent_retain(SnosParent *p)
{
    if (!p) return NULL;
    size_t refs = atomic_load_explicit(&p->refs,memory_order_relaxed);
    do {
        if (refs == SIZE_MAX) return NULL;
    } while (!atomic_compare_exchange_weak_explicit(&p->refs,&refs,refs+1,
                                                     memory_order_relaxed,memory_order_relaxed));
    return p;
}

void snos_parent_free(SnosParent *p)
{
    if (!p || atomic_fetch_sub_explicit(&p->refs,1,memory_order_acq_rel) != 1) return;
    ContractIndex *index = p->patch.contracts;
    if (index && atomic_fetch_sub(&index->refs,1) == 1) free(index);
    if (p->owned)
        for (size_t i = 0; i < p->n; ++i) snos_account_free(p->accounts[i]);
    free(p->patch.nodes);
    free(p);
}

int snos_parent_matches(const SnosParent *p, const SnosInput *s)
{
    return p && s && (!p->height || p->height == s->height) &&
           equal(p->state,s->old_root) && equal(p->parent,s->parent_hash);
}

/* An advanced trie uses two indexes: the immutable original opening,
 * plus only the newly computed records reachable from the current root.
 * No copy of the original node array or chain of older snapshots. */
typedef struct {
    Node *nodes;
    size_t n, cap;
} Patch;

static int remember(Patch *patch, Felt hash, Felt first, Felt second, unsigned length)
{
    if (!patch) return 1;
    if (equal(hash,zero)) return 0;
    if (patch->n == patch->cap) {
        if (patch->cap >= 524288) return 0;
        size_t cap = patch->cap ? 2*patch->cap : 32;
        Node *more = realloc(patch->nodes,cap*sizeof *more);
        if (!more) return 0;
        patch->nodes = more;
        patch->cap = cap;
    }
    patch->nodes[patch->n++] = (Node){.hash=hash,.first=first,.second=second,.length=length};
    return 1;
}

/* The array is sorted by canonical hash. A transient prefix directory
 * narrows each reachability lookup to a small sorted range. No hashing,
 * allocation or retained per-snapshot table, even on a large chain. */
enum { PREFIXES = 1024 };

static unsigned node_prefix(const Felt *hash)
{
    /* The field extends slightly above 2^251. Put the tail in the
     * last bucket as well. Always compare the entire key on lookup. */
    unsigned prefix = (unsigned)(hash->limb[3] >> 49);
    return prefix < PREFIXES ? prefix : PREFIXES-1;
}

static void mark_reachable(PathSet *set, Felt hash, unsigned height, const uint32_t *offset)
{
    if (!height || !set->n) return;
    Node key = {.hash=hash};
    size_t first = 0, end = set->n;
    if (offset) {
        unsigned b = node_prefix(&hash);
        first = offset[b];
        end = offset[b+1];
    }
    Node *n = bsearch(&key,set->nodes+first,end-first,sizeof(Node),compare_node);
    /* A digest can be referenced at different heights. Revisit it if
     * this path has more levels remaining than an earlier walk. */
    if (!n || (unsigned)n->used >= height) return;
    n->used = (unsigned char)height;
    if (!n->length) {
        mark_reachable(set,n->first,height-1,offset);
        mark_reachable(set,n->second,height-1,offset);
    } else if (n->length < height) mark_reachable(set,n->first,height-n->length,offset);
}

/* Merge just the two patch generations. Identical subtrees at different
 * positions can share a node, so retiring each visited hash is unsafe. */
static int finish_patch(PathSet *dst, const PathSet *old, Patch *patch, Felt root)
{
    size_t n = patch->n + (old ? old->n : 0);
    if (!n || equal(root,zero)) return 1;
    Node *merged = malloc(n*sizeof *merged);
    if (!merged) return 0;
    if (patch->n) qsort(patch->nodes,patch->n,sizeof(Node),compare_node);
    size_t i = 0, j = 0, used = 0;
    while (i < patch->n || (old && j < old->n)) {
        const Node *next;
        if (i == patch->n || (old && j < old->n &&
            compare_node(old->nodes+j,patch->nodes+i) < 0)) next = old->nodes+j++;
        else next = patch->nodes+i++;
        if (used && equal(next->hash,merged[used-1].hash)) {
            const Node *prev = merged+used-1;
            if (!same_node(prev,next)) {
                free(merged);
                return 0;
            }
            continue;
        }
        merged[used] = *next;
        merged[used++].used = 0;
    }
    dst->nodes = merged;
    dst->n = used;
    uint32_t offset[PREFIXES+1];
    if (used >= 256) {
        unsigned bucket = 0;
        for (i = 0; i < used; ++i)
            while (bucket <= node_prefix(&merged[i].hash)) offset[bucket++] = (uint32_t)i;
        while (bucket <= PREFIXES) offset[bucket++] = (uint32_t)used;
        mark_reachable(dst,root,TREE_HEIGHT,offset);
    } else mark_reachable(dst,root,TREE_HEIGHT,NULL);
    dst->n = 0;
    for (i = 0; i < used; ++i)
        if (merged[i].used) merged[dst->n++] = merged[i];
    if (dst->n > 524288) return 0;
    /* Release capacity after large deletions. An unsuccessful shrink
     * leaves the valid, compacted prefix in its original allocation. */
    if (n >= 2*dst->n && dst->n) {
        Node *smaller = realloc(merged,dst->n*sizeof *merged);
        if (smaller) dst->nodes = smaller;
    }
    return 1;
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

/* Partition at the first point on each path where only one update is
 * left. Each such subtree is disjoint, including its pending edge. The
 * second traversal of the shared prefix splices the results back in
 * before normal edge compression and hashing. */
typedef struct {
    Part tree;
    unsigned height;
    Patch patch;
} Subtree;

typedef struct {
    const Opened *leaves;
    Subtree *parts;
    int planning;
} Partition;

static int expand(const PathSet *set, Part *p, unsigned height)
{
    if (!height || !p->sealed || equal(p->child,zero)) return 1;
    const Node *n = find_node(set,p->child);
    if (!n || n->length > height) return 0;
    if (n->length) {
        p->child = n->first;
        p->path = n->second;
        p->length = n->length;
    }
    p->sealed = 0;
    return 1;
}

static int digest(Felt *out, Part p, const CvmPedersenTable *table, Patch *patch)
{
    if (!p.length) {
        *out = p.child;
        return 1;
    }
    if (!fast_pair(out,p.child,p.path,table)) return 0;
    Felt length = {{p.length}};
    felt_add(out,out,&length);
    return remember(patch,*out,p.child,p.path,p.length);
}

static int apply_paths(const PathSet *set, Part *tree, unsigned h,
                       const Opened *updates, size_t n, const CvmPedersenTable *table,
                       Patch *patch, const Partition *split_at)
{
    if (!n) return 1;
    if (split_at && n == 1) {
        Subtree *part = split_at->parts + (updates - split_at->leaves);
        if (split_at->planning) {
            part->tree = *tree;
            part->height = h;
        } else {
            if (part->height != h) return 0;
            *tree = part->tree;
        }
        return 1;
    }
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
        if (!apply_paths(set,tree,h-skip,updates,n,table,patch,split_at)) return 0;
        if (split_at && split_at->planning) return 1;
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
            const Node *b = find_node(set,tree->child);
            if (!b || b->length) return 0;
            children[0] = (Part){.child=b->first,.sealed=1};
            children[1] = (Part){.child=b->second,.sealed=1};
        }
    }
    size_t split = 0;
    while (split < n && !bit(updates[split].key,h-1)) ++split;
    if (!apply_paths(set,children,h-1,updates,split,table,patch,split_at) ||
        !apply_paths(set,children+1,h-1,updates+split,n-split,table,patch,split_at)) return 0;
    if (split_at && split_at->planning) return 1;
    int left = !equal(children[0].child,zero), right = !equal(children[1].child,zero);
    if (left && right) {
        Felt a, b, result;
        if (!digest(&a,children[0],table,patch) || !digest(&b,children[1],table,patch) ||
            !fast_pair(&result,a,b,table) || !remember(patch,result,a,b,0)) return 0;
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

static SnosAccount *copy_leaf(SnosAccount *a)
{
    SnosAccount *next = calloc(1,sizeof *next + a->count*sizeof *next->slots);
    if (!next) return NULL;
    atomic_init(&next->refs,1);
    next->origin = retain(a->origin ? a->origin : a);
    next->contracts = next->origin->contracts;
    next->storage.base = &next->origin->storage;
    next->leaf = a->leaf;
    next->count = a->count;
    memcpy(next->slots,a->slots,a->count*sizeof *next->slots);
    return next;
}

static int update_leaf(const SnosAccount *a, const SnosChange *rows, size_t n,
                       const CvmPedersenTable *table, Felt *out, SnosAccount *next)
{
    Felt hash, storage, nonce = a->leaf.nonce, class_hash = a->leaf.class_hash;
    if (rows[n-1].nonce == SNOS_DEPLOY) {
        const SnosChange *deploy = &rows[--n];
        if (snos_account_exists(a) || !equal(deploy->key,zero) || !equal(deploy->before,zero) ||
            equal(deploy->after,zero) || (deploy->after.limb[3] >> 59)) return 0;
        class_hash = deploy->after;
    } else if (!snos_account_exists(a)) return 0;
    if (n && rows[n-1].nonce == 1) {
        const SnosChange *last = &rows[--n];
        if (!equal(last->before,nonce) || !equal(last->key,zero)) return 0;
        nonce = last->after;
    }
    if (n > a->count) return 0;
    Opened local[SNOS_MAX_KEYS];
    Opened *updates = n <= SNOS_MAX_KEYS ? local : malloc(n*sizeof *updates);
    if (!updates) return 0;
    int ok = 0;
    Patch fresh = {0}, *patch = next ? &fresh : NULL;
    for (size_t i = 0; i < n; ++i) {
        size_t slot = slot_index(a,&rows[i].key);
        if (rows[i].nonce || slot == a->count ||
            !equal(rows[i].before,a->slots[slot].value)) goto done;
        if (next) next->slots[slot].value = rows[i].after;
        updates[i] = (Opened){rows[i].key,rows[i].after};
    }
    Part tree = {.child=a->leaf.storage_root,.sealed=1};
    ok = apply_paths(&a->storage,&tree,TREE_HEIGHT,updates,n,table,patch,NULL) &&
         digest(&storage,tree,table,patch) && fast_pair(&hash,class_hash,storage,table) &&
         fast_pair(&hash,hash,nonce,table) && fast_pair(out,hash,zero,table) && !equal(*out,zero);
    if (ok && next) {
        next->leaf.class_hash = class_hash;
        next->leaf.storage_root = storage;
        next->leaf.nonce = nonce;
        next->leaf_hash = *out;
        ok = finish_patch(&next->storage,a->origin ? &a->storage : NULL,patch,storage);
    }
done:
    free(fresh.nodes);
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
    Opened *leaf;
    SnosAccount *next;
    Subtree *part;
} LeafJob;

typedef struct {
    const LeafJob *jobs;
    const CvmPedersenTable *table;
    const PathSet *paths;
} LeafBatch;

typedef struct {
    int (*run)(const void *, size_t);
    const void *context;
    size_t count;
    atomic_size_t next, finished;
    atomic_int failed;
} WorkQueue;

static int by_work(const void *a, const void *b)
{
    const LeafJob *x = a, *y = b;
    return (x->n < y->n) - (x->n > y->n);
}

static int update_subtree(const void *ctx, size_t index)
{
    const LeafBatch *batch = ctx;
    const LeafJob *j = batch->jobs + index;
    Subtree *part = j->part;
    return update_leaf(j->account,j->rows,j->n,batch->table,&j->leaf->value,j->next) &&
           apply_paths(batch->paths,&part->tree,part->height,j->leaf,1,batch->table,
                       j->next ? &part->patch : NULL,NULL);
}

static void *worker(void *arg)
{
    WorkQueue *q = arg;
    while (!atomic_load_explicit(&q->failed,memory_order_relaxed)) {
        size_t i = atomic_fetch_add_explicit(&q->next,1,memory_order_relaxed);
        if (i >= q->count) break;
        if (!q->run(q->context,i)) {
            atomic_store(&q->failed,1);
            break;
        }
    }
    atomic_fetch_add(&q->finished,1);
    return NULL;
}

static int run_jobs(size_t count, size_t workers, int (*run)(const void *,size_t),
                    const void *context)
{
    enum { MAX_ACTIVE = 6 };
    pthread_t threads[MAX_ACTIVE-1];
    if (workers > count) workers = count;
    if (workers > MAX_ACTIVE) workers = MAX_ACTIVE;
    WorkQueue queue = {.run=run,.context=context,.count=count};
    size_t started = 0;
    for (; started+1 < workers; ++started) {
        if (pthread_create(threads+started,NULL,worker,&queue)) {
            atomic_store(&queue.failed,1);
            break;
        }
    }
    worker(&queue);
    for (size_t i = 0; i < started; ++i)
        if (pthread_join(threads[i],NULL)) atomic_store(&queue.failed,1);
    /* Even a failed join must not release storage a worker still uses. */
    while (atomic_load(&queue.finished) < started+1) {}
    return !atomic_load(&queue.failed);
}

/* Join private records only after every worker has stopped. Keep the
 * same aggregate cap as the serial patch, including shared ancestors. */
static int join_patches(Patch *out, Subtree *parts, size_t count)
{
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        if (parts[i].patch.n > 524288 - total) return 0;
        total += parts[i].patch.n;
    }
    if (!total) return 1;
    size_t cap = 32;
    while (cap < total) cap *= 2;
    out->nodes = malloc(cap*sizeof(Node));
    if (!out->nodes) return 0;
    out->cap = cap;
    for (size_t i = 0; i < count; ++i) {
        Patch *patch = &parts[i].patch;
        if (patch->n) memcpy(out->nodes+out->n,patch->nodes,patch->n*sizeof(Node));
        out->n += patch->n;
        free(patch->nodes);
        patch->nodes = NULL;
    }
    return 1;
}

static int derive_root(const SnosParent *p, const SnosChange *changes, size_t n,
                       const CvmPedersenTable *table, size_t workers, Felt *out, SnosParent *child)
{
    if (!p || !out || !changes || !n || n > 262144 || !workers || workers > 64) return 0;
    const SnosChange *rows = changes;
    SnosChange *sorted = NULL;
    Opened single, *leaves = NULL;
    LeafJob *jobs = NULL;
    Partition plan = {0};
    Patch fresh = {0}, *patch = child ? &fresh : NULL;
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
        if ((unsigned)r->nonce > SNOS_DEPLOY || !felt_valid(&r->after) ||
            equal(r->before,r->after) || (i && !compare_change(r-1,r))) goto done;
        if (i && !equal(r[-1].address,r->address)) ++addresses;
    }
    if (addresses > p->n) goto done;
    leaves = addresses == 1 ? &single : malloc(addresses*sizeof *leaves);
    if (!leaves) goto done;
    if (workers > 1 && addresses > 1) {
        jobs = malloc(addresses*sizeof *jobs);
        plan.leaves = leaves;
        plan.parts = calloc(addresses,sizeof *plan.parts);
        if (!jobs || !plan.parts) goto done;
    }
    size_t count = 0, path_nodes = 0;
    for (size_t i = 0; i < n;) {
        size_t end = i+1;
        while (end < n && equal(rows[end].address,rows[i].address)) ++end;
        size_t index = parent_index(p,&rows[i].address);
        if (index == p->n || count == addresses) goto done;
        SnosAccount *a = p->accounts[index], *next = NULL;
        if (child) {
            next = copy_leaf(a);
            if (!next) goto done;
            child->accounts[index] = next;
        }
        if (jobs) jobs[count] = (LeafJob){a,rows+i,end-i,leaves+count,next,plan.parts+count};
        else if (!update_leaf(a,rows+i,end-i,table,&leaves[count].value,next)) goto done;
        leaves[count++].key = rows[i].address;
        /* Preserve the journal limit without copying or sorting the
         * original proofs again for each block. */
        path_nodes += a->contracts.n;
        if (path_nodes > 524288) goto done;
        i = end;
    }
    Part tree = {.child=p->contracts_root,.sealed=1};
    if (jobs) {
        Part scan = tree;
        plan.planning = 1;
        if (!apply_paths(&p->patch,&scan,TREE_HEIGHT,leaves,count,table,NULL,&plan)) goto done;
        qsort(jobs,count,sizeof *jobs,by_work);
        LeafBatch batch = {jobs,table,&p->patch};
        if (!run_jobs(count,workers,update_subtree,&batch) ||
            (patch && !join_patches(patch,plan.parts,count))) goto done;
        plan.planning = 0;
    }
    Felt contracts, state;
    if (apply_paths(&p->patch,&tree,TREE_HEIGHT,leaves,count,table,patch,jobs ? &plan : NULL) &&
        digest(&contracts,tree,table,patch) && state_root(&state,contracts,p->class_root)) {
        if (child) {
            if (!equal(state,child->state) ||
                !finish_patch(&child->patch,&p->patch,patch,contracts)) goto done;
            child->contracts_root = contracts;
        }
        *out = state;
        ok = 1;
    }
done:
    free(fresh.nodes);
    if (plan.parts)
        for (size_t i = 0; i < addresses; ++i) free(plan.parts[i].patch.nodes);
    free(plan.parts);
    free(jobs);
    if (leaves != &single) free(leaves);
    free(sorted);
    return ok;
}

int snos_parent_root_parallel(const SnosParent *p, const SnosChange *changes, size_t n,
                              const CvmPedersenTable *table, size_t workers, Felt *out)
{
    return derive_root(p,changes,n,table,workers,out,NULL);
}

int snos_parent_root(const SnosParent *p, const SnosChange *changes, size_t n,
                     const CvmPedersenTable *table, Felt *out)
{
    return snos_parent_root_parallel(p,changes,n,table,1,out);
}

SnosParent *snos_parent_advance(const SnosParent *p, const SnosInput *s,
                               const SnosChange *rows, size_t count,
                               const CvmPedersenTable *table, size_t workers)
{
    if (!snos_parent_matches(p,s) ||
        s->height == UINT32_MAX || !felt_valid(&s->block_hash) || equal(s->block_hash,zero) ||
        !felt_valid(&s->new_root) || equal(s->block_hash,s->parent_hash)) return NULL;
    if (s->block) {
        Felt hash, parent, root;
        struct json_object *number = member(s->block,"block_number");
        if (!json_object_is_type(number,json_type_int) ||
            json_object_get_int64(number) != s->height ||
            !field(s->block,"block_hash",&hash) || !equal(hash,s->block_hash) ||
            !field(s->block,"parent_hash",&parent) || !equal(parent,s->parent_hash) ||
            !field(s->block,"new_root",&root) || !equal(root,s->new_root)) return NULL;
    }
    if (s->state_diff) {
        static const char *const unsupported[] = {"declared_classes","deprecated_declared_classes",
            "migrated_compiled_classes","replaced_classes"};
        if (!json_object_is_type(s->state_diff,json_type_object)) return NULL;
        for (size_t i = 0; i < sizeof unsupported / sizeof *unsupported; ++i) {
            struct json_object *v;
            if (json_object_object_get_ex(s->state_diff,unsupported[i],&v) && !empty_array(v))
                return NULL;
        }
    }
    SnosParent *child = calloc(1,sizeof *child + p->n*sizeof *child->accounts);
    if (!child) return NULL;
    atomic_init(&child->refs,1);
    child->n = p->n;
    child->owned = 1;
    child->height = s->height ? s->height+1 : 0;
    child->parent = s->block_hash;
    child->state = s->new_root;
    child->class_root = p->class_root;
    Felt derived;
    if (!derive_root(p,rows,count,table,workers,&derived,child)) {
        snos_parent_free(child);
        return NULL;
    }
    child->patch.contracts = p->patch.contracts;
    atomic_fetch_add_explicit(&child->patch.contracts->refs,1,memory_order_relaxed);
    /* Only the pointer index is copied for unchanged accounts. The caller
     * may now release the source parent, all original accounts and JSON. */
    for (size_t i = 0; i < p->n; ++i) {
        SnosAccount *a = child->accounts[i];
        if (!a) child->accounts[i] = retain(p->accounts[i]);
        else {
            a->parent = child->parent;
            a->state = child->state;
            a->contracts_root = child->contracts_root;
            a->class_root = child->class_root;
        }
    }
    return child;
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
            const Node *node = find_node(&a->storage,cursor);
            if (!node || node->length > h) return 0;
            if (node->length) {
                h -= node->length;
                cursor = node->first;
                continue;
            }
            unsigned dir = bit(key,--h);
            cursor = dir ? node->second : node->first;
            Felt sibling = dir ? node->first : node->second;
            /* Walk from the root down. Only the deepest sealed sibling
             * can need opening. Any higher sealed sibling still has that
             * intact subtree on its other side after all deletions. */
            if (h && !find_node(&a->storage,sibling)) probe = h;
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
