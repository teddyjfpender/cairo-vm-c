/* Cairo 1 dictionary witnesses. All storage is reserved during setup.
 * Each dictionary has a balanced tree keyed by canonical felt values.
 * Squash rows are sorted by (key, access index) in a separate workspace. */
#include <stdlib.h>
#include <string.h>
#include "dict.h"
#include "dict_bins.h"
#include "internal.h"

typedef struct Node Node;
struct Node {
    Felt key;
    CvmValue value;
    Node *left, *right;
    int height;
};

typedef struct {
    Node *root;
    size_t ordinal;             /* 1 + allocation index, or zero if absent */
} Tracker;

struct CvmDictScope {
    Tracker *trackers;
    /* Nodes have stable addresses through AVL rotations. A slot only
     * predicts the answer, with the owning tracker and full key checked. */
    struct { Tracker *owner; Node *node; } recent[32];
    Node *nodes;
    Access *active, *pending;
    size_t count, used, key_cap;
    size_t pos, length, access_cap;
};

static void release(CvmDictScope *d)
{
    if (!d) return;
    free(d->trackers);
    free(d->nodes);
    free(d->active);
    free(d->pending);
    free(d);
}

void cvm_dict_release(Cvm *v)
{
    release(v->dict);
    v->dict = NULL;
}

void cvm_dict_clear(Cvm *v)
{
    CvmDictScope *d;

    d = v->dict;
    if (!d) return;
    if (d->used) memset(d->recent,0,sizeof d->recent);
    memset(d->trackers, 0, v->count * sizeof *d->trackers);
    d->count = d->used = 0;
    d->pos = d->length = 0;
}

size_t cvm_dict_bytes(size_t keys, size_t accesses)
{
    return keys*sizeof(Node)+2*accesses*sizeof(Access);
}

CVM_COLD
CvmError cvm_dict_reserve(Cvm *v, size_t keys, size_t accesses)
{
    CvmDictScope *d;

    if (!v || v->dict) return CVM_HINT;
    if (keys > (size_t)-1 / sizeof(Node) ||
        accesses > (size_t)-1 / sizeof(Access) ||
        v->count > (size_t)-1 / sizeof(Tracker)) return CVM_LIMIT;
    d = calloc(1, sizeof *d);
    if (!d) return CVM_LIMIT;
    d->trackers = calloc(v->count, sizeof *d->trackers);
    if (keys) d->nodes = malloc(keys * sizeof *d->nodes);
    if (accesses) {
        d->active = malloc(accesses * sizeof *d->active);
        d->pending = malloc(accesses * sizeof *d->pending);
    }
    if (!d->trackers || (keys && !d->nodes) ||
        (accesses && (!d->active || !d->pending))) {
        release(d);
        return CVM_LIMIT;
    }
    d->key_cap = keys;
    d->access_cap = accesses;
    v->dict = d;
    return CVM_OK;
}

static int compare(const Felt *a, const Felt *b)
{
    int i;

    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i])
            return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

static Node *lookup(CvmDictScope *d, Tracker *t, const Felt *key)
{
    Node *n;
    size_t i;
    int c;

    if (!t->root) return NULL;
    i = key->limb[0] & 31;
    if (d->recent[i].owner == t) {
        n = d->recent[i].node;
        if (!compare(key,&n->key)) return n;
    }
    n = t->root;
    while (n) {
        c = compare(key, &n->key);
        if (!c) break;
        n = c < 0 ? n->left : n->right;
    }
    if (n) {
        d->recent[i].node = n;
        d->recent[i].owner = t;
    }
    return n;
}

static int height(const Node *n)
{
    return n ? n->height : 0;
}

static void resize(Node *n)
{
    int left, right;

    left = height(n->left);
    right = height(n->right);
    n->height = 1 + (left > right ? left : right);
}

static Node *rotate_left(Node *n)
{
    Node *r;

    r = n->right;
    n->right = r->left;
    r->left = n;
    resize(n);
    resize(r);
    return r;
}

static Node *rotate_right(Node *n)
{
    Node *l;

    l = n->left;
    n->left = l->right;
    l->right = n;
    resize(n);
    resize(l);
    return l;
}

/* Insert an absent key. AVL balance keeps the recursion logarithmic
 * even when all input keys arrive in ascending or descending order. */
static Node *insert(Node *n, Node *fresh)
{
    int balance;

    if (!n) return fresh;
    if (compare(&fresh->key, &n->key) < 0)
        n->left = insert(n->left, fresh);
    else
        n->right = insert(n->right, fresh);
    resize(n);
    balance = height(n->left) - height(n->right);
    if (balance > 1) {
        if (height(n->left->left) < height(n->left->right))
            n->left = rotate_left(n->left);
        return rotate_right(n);
    }
    if (balance < -1) {
        if (height(n->right->right) < height(n->right->left))
            n->right = rotate_right(n->right);
        return rotate_left(n);
    }
    return n;
}

static CvmValue number(CvmWord value)
{
    CvmValue x = {CVM_FELT, {{{0,0,0,0}}}};

    x.as.f.limb[0] = value;
    return x;
}

/* Find the dictionary that owns the segment of p. */
static CvmError owner(const Cvm *v, CvmAddr p, Tracker **out)
{
    if (!v->dict) return CVM_HINT;
    if ((size_t)p.seg >= v->count) return CVM_ADDRESS;
    *out = v->dict->trackers + p.seg;
    return (*out)->ordinal ? CVM_OK : CVM_HINT;
}

CvmError cvm_dict_new(Cvm *v, CvmHost *host, CvmAddr arena)
{
    CvmValue info, count, base;
    CvmAddr dst;
    CvmDictScope *d;
    Segment *s;
    size_t seg;

    d = v->dict;
    if (!d) return CVM_HINT;
    if (arena.off < 3) return CVM_ADDRESS;
    arena.off -= 3;
    info = cvm_read(v, arena);
    ++arena.off;
    count = cvm_read(v, arena);
    if (info.kind != CVM_PTR || count.kind != CVM_FELT ||
        !FITS_WORD(count.as.f)) return CVM_HINT;
    dst = info.as.p;
    if (count.as.f.limb[0] > (ULONG_MAX - dst.off)/3) return CVM_ADDRESS;
    dst.off += 3 * count.as.f.limb[0];
    seg = host->next_segment;
    if (seg < 2 || seg >= v->count) return FULL(v,CVM_FULL_SEGMENTS);
    s = v->segments + seg;
    if (s->used || s->builtin || s->arena_info || d->trackers[seg].ordinal ||
        v->constant_next.seg == (long)seg || dst.seg == (long)seg)
        return CVM_HINT;
    base.kind = CVM_PTR;
    base.as.p.seg = (long)seg;
    base.as.p.off = 0;
    TRY_ROOM(v, cvm_write(v, dst, base));
    d->trackers[seg].ordinal = ++d->count;
    ++host->next_segment;
    return CVM_OK;
}

CvmError cvm_dict_index(Cvm *v, CvmAddr end, CvmAddr dst)
{
    Tracker *t;

    TRY(owner(v, end, &t));
    return cvm_write(v, dst, number(t->ordinal-1));
}

/* A node is stable until the write returns. Pass its value by reference
 * instead of copying a whole cell onto the stack before checking the
 * destination. Reading an unknown key does not make it known. */
static const CvmValue missing = {CVM_FELT, {{{0,0,0,0}}}};

CvmError cvm_dict_read(Cvm *v, CvmAddr dict, const Felt *key, CvmAddr dst)
{
    Tracker *t;
    Node *n;

    TRY(owner(v, dict, &t));
    n = lookup(v->dict,t,key);
    return cvm_write_ref(v, dst, n ? &n->value : &missing);
}

/* Give key a value. With old, write its value until now there first. Nothing
 * changes if there is no room for a new key or old cannot be written. */
static CvmError set(Cvm *v, Tracker *t, const Felt *key, const CvmValue *value,
                    const CvmAddr *old)
{
    CvmDictScope *d;
    Node *n;

    d = v->dict;
    n = lookup(v->dict,t,key);
    if (!n && d->used == d->key_cap) return FULL(v,CVM_FULL_KEYS);
    if (old) TRY(cvm_write_ref(v, *old, n ? &n->value : &missing));
    if (!n) {
        n = d->nodes + d->used++;
        n->key = *key;
        n->left = n->right = NULL;
        n->height = 1;
        t->root = insert(t->root, n);
    }
    n->value = *value;
    return CVM_OK;
}

/* entry is the access (key, old value, new value) that the write fills. */
CvmError cvm_dict_write(Cvm *v, CvmAddr entry, const Felt *key, const CvmValue *value)
{
    Tracker *t;

    TRY(owner(v, entry, &t));
    if (entry.off == ULONG_MAX) return CVM_ADDRESS;
    ++entry.off;
    return set(v, t, key, value, &entry);
}

/* end is just behind an access whose key is known by now. */
CvmError cvm_dict_update(Cvm *v, CvmAddr end, const CvmValue *value)
{
    Tracker *t;
    const Segment *s;
    const CvmValue *key;

    TRY(owner(v, end, &t));
    if (end.off < 3) return CVM_ADDRESS;
    end.off -= 3;
    /* owner verified a registered dictionary segment (always >= 2).
     * set with no old-value destination cannot grow or write VM memory. */
    s = v->segments + end.seg;
    if (end.off >= s->used) return CVM_HINT;
    key = s->data + end.off;
    if (key->kind != CVM_FELT) return CVM_HINT;
    return set(v, t, &key->as.f, value, NULL);
}

static int before(const Access *a, const Access *b)
{
    int c;

    c = compare(&a->key, &b->key);
    return c < 0 || (c == 0 && a->index < b->index);
}

/* Iterative heapsort uses no hidden allocation and has a bounded
 * worst-case cost for untrusted access lists. */
static void sift(Access *a, size_t i, size_t n)
{
    Access t;
    size_t j;

    t = a[i];
    while (i < n/2) {
        j = 2*i+1;
        if (j+1 < n && before(&a[j], &a[j+1])) ++j;
        if (!before(&t, &a[j])) break;
        a[i] = a[j];
        i = j;
    }
    a[i] = t;
}

static void sort(Access *a, size_t n)
{
    Access t;
    size_t i;

    for (i = n/2; i > 0; --i) sift(a, i-1, n);
    while (n > 1) {
        t = a[--n];
        a[n] = a[0];
        a[0] = t;
        sift(a, 0, n);
    }
}

/* Stable counting for dense lists of byte-sized keys. Save the old cursor
 * until BOTH destinations have passed validation. From that point on the
 * scatter cannot fail: buckets partition [0,n) and their offsets advance
 * in original access order. Neither reservation needs to grow. */
static CvmError squash_bytes(CvmDictScope *d, Cvm *v, const CvmAddr dst[2],
                             size_t n)
{
    size_t next[256];
    CvmValue result[2];

    memset(next, 0, sizeof next);
    result[0] = number(0);
    result[1] = number(dict_prepare(next, d->pending, n));
    TRY(cvm_hint_commit(v, dst, result, 2));
    dict_distribute(next, d->pending, d->active, n);
    d->length = n;
    d->pos = 0;
    return CVM_OK;
}

CvmError cvm_dict_squash(Cvm *v, CvmAddr base, const Felt *count, const CvmAddr dst[2])
{
    CvmDictScope *d;
    CvmValue key, result[2];
    const CvmValue *data, *cell;
    CvmWord wide;
    Access *a;
    size_t n, i;
    int ordered;

    d = v->dict;
    if (!d || !FITS_WORD(*count)) return CVM_HINT;
    n = count->limb[0];
    if (!n) return CVM_HINT;
    if (n > d->access_cap) return FULL(v,CVM_FULL_ACCESSES);
    if (n-1 > (ULONG_MAX - base.off)/3) return CVM_ADDRESS;
    /* Ordinary segments are contiguous. Program and temporary segments
     * keep the generic reader for their distinct addressing. A short span
     * has a missing key (CVM_HINT), just like an interior hole. */
    data = NULL;
    if (base.seg > 0) {
        if ((size_t)base.seg >= v->count ||
            base.off + (n-1)*3 >= v->segments[base.seg].used) return CVM_HINT;
        data = v->segments[base.seg].data;
    }
    wide = 0;
    ordered = 1;
    a = d->pending;
    for (i = 0; i < n; ++i) {
        if (data) cell = data + base.off;
        else {
            key = cvm_read(v, base);
            cell = &key;
        }
        if (cell->kind != CVM_FELT) return CVM_HINT;
        a[i].key = cell->as.f;
        a[i].index = i;
        wide |= (a[i].key.limb[0] >> 8) | a[i].key.limb[1] |
                a[i].key.limb[2] | a[i].key.limb[3];
        if (ordered && i && compare(&a[i-1].key, &a[i].key) > 0)
            ordered = 0;
        if (i+1 < n) base.off += 3;
    }
    /* Equal keys already have strictly increasing indices. */
    if (!ordered) {
        if (!wide && n >= 128) return squash_bytes(d, v, dst, n);
        sort(a, n);
    }
    result[0] = number((a[n-1].key.limb[2] | a[n-1].key.limb[3]) != 0);
    result[1].kind = CVM_FELT;
    result[1].as.f = a[0].key;
    TRY(cvm_hint_commit(v, dst, result, 2));
    d->pending = d->active;
    d->active = a;
    d->length = n;
    d->pos = 0;
    return CVM_OK;
}

/* The access under the cursor. *same says if the next one has the same key. */
static const Access *cursor(const CvmDictScope *d, int *same)
{
    const Access *a;

    if (!d || d->pos >= d->length) return NULL;
    a = d->active + d->pos;
    *same = d->pos + 1 < d->length && !compare(&a->key, &a[1].key);
    return a;
}

CvmError cvm_squash_access(Cvm *v, CvmAddr dst)
{
    const Access *a;
    int same;

    a = cursor(v->dict, &same);
    if (!a) return CVM_HINT;
    TRY_ROOM(v, cvm_write(v, dst, number(a->index)));
    return CVM_OK;
}

/* Write whether the current key has another access, or whether it has none. */
CvmError cvm_squash_more(Cvm *v, CvmAddr dst, int more)
{
    int same;

    if (!cursor(v->dict, &same)) return CVM_HINT;
    return cvm_write(v, dst, number(same == more));
}

/* Go to the next access of this key, or to the first one of the next key. */
CvmError cvm_squash_delta(Cvm *v, CvmAddr dst)
{
    const Access *a;
    int same;

    a = cursor(v->dict, &same);
    if (!a || !same) return CVM_HINT;
    TRY(cvm_write(v, dst, number(a[1].index - a->index - 1)));
    ++v->dict->pos;
    return CVM_OK;
}

CvmError cvm_squash_next(Cvm *v, CvmAddr dst)
{
    const Access *a;
    CvmValue key;
    int same;

    a = cursor(v->dict, &same);
    if (!a || same || v->dict->pos + 1 == v->dict->length) return CVM_HINT;
    key.kind = CVM_FELT;
    key.as.f = a[1].key;
    TRY(cvm_write(v, dst, key));
    ++v->dict->pos;
    return CVM_OK;
}
