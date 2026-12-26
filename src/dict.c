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
    memset(d->trackers, 0, v->count * sizeof *d->trackers);
    d->count = d->used = 0;
    d->pos = d->length = 0;
}

size_t cvm_dict_bytes(size_t keys, size_t accesses)
{
    return keys*sizeof(Node)+2*accesses*sizeof(Access);
}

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

static Node *lookup(Node *n, const Felt *key)
{
    int c;

    while (n) {
        c = compare(key, &n->key);
        if (!c) break;
        n = c < 0 ? n->left : n->right;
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

static CvmError new_dict(Cvm *v, CvmHost *host, CvmAddr arena)
{
    CvmValue info, count, base;
    CvmAddr dst;
    CvmDictScope *d;
    Segment *s;
    size_t seg;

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
    if (seg < 2 || seg >= v->count) return CVM_LIMIT;
    d = v->dict;
    s = v->segments + seg;
    if (s->used || s->builtin || s->arena_info || d->trackers[seg].ordinal ||
        v->constant_next.seg == (long)seg || dst.seg == (long)seg)
        return CVM_HINT;
    base.kind = CVM_PTR;
    base.as.p.seg = (long)seg;
    base.as.p.off = 0;
    TRY(cvm_write(v, dst, base));
    d->trackers[seg].ordinal = ++d->count;
    ++host->next_segment;
    return CVM_OK;
}

static CvmError entry(Cvm *v, CvmHintKind kind, CvmAddr addr,
                      const CvmValue *arg, const CvmAddr *dst)
{
    CvmDictScope *d;
    Tracker *tracker;
    CvmValue key;
    Node *n;

    d = v->dict;
    if ((size_t)addr.seg >= v->count) return CVM_ADDRESS;
    tracker = d->trackers + addr.seg;
    if (!tracker->ordinal) return CVM_HINT;
    if (kind == CVM_DICT_INDEX)
        return cvm_write(v, *dst, number(tracker->ordinal-1));
    if (kind == CVM_DICT_INIT) {
        if (arg->kind != CVM_FELT) return CVM_HINT;
        if (addr.off == ULONG_MAX) return CVM_ADDRESS;
        n = lookup(tracker->root, &arg->as.f);
        ++addr.off;
        return cvm_write(v, addr, n ? n->value : number(0));
    }

    /* EntryUpdate receives the pointer just past (key, old, new). */
    if (addr.off < 3) return CVM_ADDRESS;
    addr.off -= 3;
    key = cvm_read(v, addr);
    if (key.kind != CVM_FELT || (arg->kind != CVM_FELT && arg->kind != CVM_PTR))
        return CVM_HINT;
    n = lookup(tracker->root, &key.as.f);
    if (!n) {
        if (d->used == d->key_cap) return CVM_LIMIT;
        n = d->nodes + d->used++;
        n->key = key.as.f;
        n->left = n->right = NULL;
        n->height = 1;
        tracker->root = insert(tracker->root, n);
    }
    n->value = *arg;
    return CVM_OK;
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

static CvmError start_squash(Cvm *v, CvmAddr base, const CvmValue *count,
                             const CvmAddr dst[2])
{
    CvmDictScope *d;
    CvmValue key, result[2];
    const CvmValue *data, *cell;
    CvmWord wide;
    Access *a;
    size_t n, i;
    int ordered;

    d = v->dict;
    if (count->kind != CVM_FELT || !FITS_WORD(count->as.f)) return CVM_HINT;
    n = count->as.f.limb[0];
    if (!n) return CVM_HINT;
    if (n > d->access_cap) return CVM_LIMIT;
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

static CvmError squash(Cvm *v, CvmHintKind kind, CvmAddr dst)
{
    CvmDictScope *d;
    Access *current;
    int more, same;

    d = v->dict;
    if (d->pos >= d->length) return CVM_HINT;
    current = d->active + d->pos;
    more = d->pos + 1 < d->length;
    same = more && !compare(&current->key, &current[1].key);
    switch (kind) {
    case CVM_DICT_ACCESS: return cvm_write(v, dst, number(current->index));
    case CVM_DICT_SKIP: return cvm_write(v, dst, number(!same));
    case CVM_DICT_CONTINUE: return cvm_write(v, dst, number(same));
    case CVM_DICT_DELTA:
        if (!same) return CVM_HINT;
        TRY(cvm_write(v, dst, number(current[1].index-current->index-1)));
        break;
    case CVM_DICT_NEXT:
        if (!more || same) return CVM_HINT;
        {
            CvmValue key;
            key.kind = CVM_FELT;
            key.as.f = current[1].key;
            TRY(cvm_write(v, dst, key));
        }
        break;
    default: return CVM_HINT;
    }
    ++d->pos;
    return CVM_OK;
}

CvmError cvm_dict_execute(Cvm *v, CvmHintKind kind, CvmHost *host,
                          const CvmValue *args, const CvmAddr *dst)
{
    CvmAddr ptr;

    if (!v->dict) return CVM_HINT;
    if (kind >= CVM_DICT_SKIP) return squash(v, kind, dst[0]);
    if (args[0].kind != CVM_PTR) return CVM_HINT;
    ptr = args[0].as.p;
    switch (kind) {
    case CVM_DICT_ALLOC: return new_dict(v, host, ptr);
    case CVM_DICT_INIT: case CVM_DICT_UPDATE: case CVM_DICT_INDEX:
        return entry(v, kind, ptr, args+1, dst);
    case CVM_DICT_SQUASH: return start_squash(v, ptr, args+2, dst);
    case CVM_DICT_ACCESS: return squash(v, kind, ptr);
    default: return CVM_HINT;
    }
}
