#include "parallel_internal.h"

#include <stdlib.h>
#include <string.h>

/* Table buckets, Cell.last and Undo.prev hold one-based indices. Relocating
 * either dense array never invalidates a savepoint or a hash bucket. */
typedef struct {
    Felt address, key, initial, value;
    size_t last;
    BfSpace space;
    int touched;
} Cell;

typedef struct {
    Felt old;
    size_t cell, prev;
} Undo;

typedef struct { Felt address, key; } AliasItem;

struct BfState {
    BfRead read;
    void *ctx;
    int busy;
    Cell *cells;
    size_t *buckets;
    size_t used, capacity;
    Undo *undo;
    size_t length, undo_capacity;
    size_t *marks;
    size_t depth, mark_capacity;
    size_t *scratch;
    size_t scratch_capacity;
    AliasItem *items;
    size_t item_capacity;
};

static const Felt zero = {{0, 0, 0, 0}};

static int equal(const Felt *a, const Felt *b)
{
    return a->limb[0] == b->limb[0] && a->limb[1] == b->limb[1] &&
           a->limb[2] == b->limb[2] && a->limb[3] == b->limb[3];
}

static int patricia(const Felt *a)
{
    return a && a->limb[3] < (1UL << 59);
}

static int valid_key(BfSpace space, const Felt *address, const Felt *key)
{
    switch (space) {
    case BF_STORAGE: return patricia(address) && patricia(key);
    case BF_NONCE:
    case BF_CLASS_HASH: return patricia(address) && !key;
    case BF_COMPILED_HASH:
    case BF_DECLARED: return address && felt_valid(address) && !key;
    default: return 0;
    }
}

static int valid_value(BfSpace space, const Felt *value)
{
    if (!value) return 0;
    if (space == BF_DECLARED)
        return value->limb[0] <= 1 && !value->limb[1] &&
               !value->limb[2] && !value->limb[3];
    return felt_valid(value);
}

static const Felt *key_of(const Cell *c)
{
    return c->space == BF_STORAGE ? &c->key : NULL;
}

/* The hash selects only the initial probe. Equality compares the namespace
 * and every limb, including high limbs of both contract and slot. */
static unsigned long mix(unsigned long h, const Felt *a)
{
    h = (h ^ a->limb[0]) * 0x9e3779b185ebca87UL;
    h = (h ^ a->limb[1]) * 0xc2b2ae3d27d4eb4fUL;
    h = (h ^ a->limb[2]) * 0x165667b19e3779f9UL;
    h = (h ^ a->limb[3]) * 0x85ebca77c2b2ae63UL;
    return h ^ (h >> 29);
}

static size_t index_of(BfSpace space, const Felt *address,
                       const Felt *key, size_t mask)
{
    unsigned long h = mix((unsigned long)space + 1, address);
    if (key) h = mix(h, key);
    h *= 0x9e3779b185ebca87UL;
    return (h ^ (h >> 32)) & mask;
}

static size_t probe(const BfState *s, BfSpace space,
                    const Felt *address, const Felt *key)
{
    size_t mask = s->capacity - 1;
    size_t i = index_of(space, address, key, mask);
    while (s->buckets[i]) {
        const Cell *c = &s->cells[s->buckets[i] - 1];
        if (space == c->space && equal(address, &c->address) &&
            (!key || equal(key, &c->key))) break;
        i = (i + 1) & mask;
    }
    return i;
}

static int expand(BfState *s)
{
    size_t *buckets;
    size_t cap, i, slot, n;
    Cell *cells;
    if (s->capacity > (size_t)-1 / 2) return 0;
    cap = s->capacity ? s->capacity * 2 : 32;
    n = cap - cap / 4;
    if (cap > (size_t)-1 / sizeof(*buckets) || n > (size_t)-1 / sizeof(*cells))
        return 0;
    buckets = calloc(cap, sizeof(*buckets));
    if (!buckets) return 0;
    cells = realloc(s->cells, n * sizeof(*cells));
    if (!cells) {
        free(buckets);
        return 0;
    }
    free(s->buckets);
    s->cells = cells;
    s->buckets = buckets;
    s->capacity = cap;
    for (i = 0; i < s->used; i++) {
        Cell *c = &cells[i];
        slot = probe(s, c->space, &c->address, key_of(c));
        buckets[slot] = i + 1;
    }
    return 1;
}

static void *grow(void *p, size_t *capacity, size_t width)
{
    size_t n;
    if (*capacity > (size_t)-1 / 2) return NULL;
    n = *capacity ? *capacity * 2 : 16;
    if (n > (size_t)-1 / width) return NULL;
    p = realloc(p, n * width);
    if (p) *capacity = n;
    return p;
}

BfState *bf_state_create(BfRead read, void *ctx)
{
    BfState *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->read = read;
    s->ctx = ctx;
    if (!expand(s)) {
        free(s);
        return NULL;
    }
    return s;
}

void bf_state_destroy(BfState *s)
{
    if (!s || s->busy) return;
    free(s->cells);
    free(s->buckets);
    free(s->undo);
    free(s->marks);
    free(s->scratch);
    free(s->items);
    free(s);
}

/* Capture before-images even on a first write. Backend failures never
 * create a zero-valued cache entry. An explicit seed is not yet an access. */
static Cell *lookup_slot(BfState *s, BfSpace space, const Felt *address,
                         const Felt *key, const Felt *seed, size_t i)
{
    Cell *c;
    Felt value;
    if (s->buckets[i]) {
        if (seed) return NULL;
        c = &s->cells[s->buckets[i] - 1];
        c->touched = 1;
        return c;
    }
    if (s->used == s->capacity - s->capacity / 4) {
        if (!expand(s)) return NULL;
        i = probe(s, space, address, key);
    }
    if (seed) value = *seed;
    else if (s->read) {
        int ok;
        value = zero;
        value.limb[3] = ULONG_MAX;
        s->busy = 1;
        ok = s->read(s->ctx, space, address, key, &value);
        s->busy = 0;
        if (ok != 1 || !valid_value(space, &value)) return NULL;
    } else value = zero;
    c = &s->cells[s->used];
    c->space = space;
    c->address = *address;
    c->key = key ? *key : zero;
    c->initial = c->value = value;
    c->last = 0;
    c->touched = !seed;
    s->buckets[i] = ++s->used;
    return c;
}

static Cell *lookup(BfState *s, BfSpace space, const Felt *address,
                    const Felt *key, const Felt *seed)
{
    return lookup_slot(s, space, address, key, seed, probe(s, space, address, key));
}

int bf_state_seed(BfState *s, BfSpace space, const Felt *address,
                  const Felt *key, const Felt *value)
{
    return s && !s->busy && !s->depth && valid_key(space, address, key) &&
           valid_value(space, value) && lookup(s, space, address, key, value);
}

int bf_state_get(BfState *s, BfSpace space, const Felt *address,
                 const Felt *key, Felt *out)
{
    Cell *c;
    if (!s || s->busy || !out || !valid_key(space, address, key)) return 0;
    c = lookup(s, space, address, key, NULL);
    if (!c) return 0;
    *out = c->value;
    return 1;
}

static size_t start(const BfState *s, size_t depth)
{
    return depth ? s->marks[depth - 1] : 0;
}

/* Only undo storage can move here. The dense cell remains valid. */
static int save_previous(BfState *s, Cell *c)
{
    /* At most one undo record per leaf per open frame. */
    if (c->last <= start(s, s->depth)) {
        Undo *u;
        if (s->length == s->undo_capacity) {
            u = grow(s->undo, &s->undo_capacity, sizeof(*u));
            if (!u) return 0;
            s->undo = u;
        }
        u = &s->undo[s->length];
        u->cell = (size_t)(c - s->cells);
        u->old = c->value;
        u->prev = c->last;
        c->last = ++s->length;
    }
    return 1;
}

int bf_state_set(BfState *s, BfSpace space, const Felt *address,
                 const Felt *key, const Felt *value)
{
    Cell *c;
    if (!s || s->busy || !valid_key(space, address, key) ||
        !valid_value(space, value) ||
        (space == BF_CLASS_HASH && equal(address, &zero))) return 0;
    c = lookup(s, space, address, key, NULL);
    if (!c) return 0;
    if (equal(value, &c->value)) return 1;
    if (!save_previous(s, c)) return 0;
    c->value = *value;
    return 1;
}

/* The bouncer is the sole writer of its membership table. The two low
 * limbs are independent transaction stamps and remain below 2^128
 * together. A single lookup suffices for both the test and the update. */
int bf_state_stamp(BfState *s, BfSpace space, const Felt *address,
                   const Felt *key, unsigned limb, unsigned long tx,
                   unsigned long *previous)
{
    Cell *c;
    if (!s || s->busy || s->read || !previous || !tx || limb > 1 ||
        space == BF_DECLARED || !valid_key(space, address, key) ||
        (space == BF_CLASS_HASH && equal(address, &zero))) return 0;
    c = lookup(s, space, address, key, NULL);
    if (!c || c->value.limb[2] || c->value.limb[3]) return 0;
    *previous = c->value.limb[limb];
    if (*previous == tx) return 1;
    if (!save_previous(s, c)) return 0;
    c->value.limb[limb] = tx;
    return 1;
}

size_t bf_state_depth(const BfState *s)
{
    return s ? s->depth : 0;
}

int bf_state_begin(BfState *s)
{
    if (!s || s->busy) return 0;
    if (s->depth == s->mark_capacity) {
        size_t *p = grow(s->marks, &s->mark_capacity, sizeof(*p));
        if (!p) return 0;
        s->marks = p;
    }
    s->marks[s->depth++] = s->length;
    return 1;
}

int bf_state_commit(BfState *s)
{
    size_t i, end, parent;
    if (!s || s->busy || !s->depth) return 0;
    i = end = s->marks[--s->depth];
    parent = start(s, s->depth);
    for (; i < s->length; i++) {
        Undo *u = &s->undo[i];
        Cell *c = &s->cells[u->cell];
        /* A parent record already covers the change, or the child
         * canceled its own write. Otherwise promote the undo in place. */
        if (u->prev > parent || equal(&u->old, &c->value))
            c->last = u->prev;
        else {
            if (end != i) s->undo[end] = *u;
            c->last = ++end;
        }
    }
    s->length = end;
    return 1;
}

int bf_state_rollback(BfState *s)
{
    size_t begin;
    if (!s || s->busy || !s->depth) return 0;
    begin = s->marks[--s->depth];
    while (s->length > begin) {
        Undo *u = &s->undo[--s->length];
        Cell *c = &s->cells[u->cell];
        c->value = u->old;
        c->last = u->prev;
    }
    return 1;
}

/* Use only the first undo record in the range for each leaf. Later
 * records have a predecessor within the range. The live cell holds
 * the last write, even if the first write was several frames earlier. */
int bf_state_diff(BfState *s, size_t depth, BfVisit visit, void *ctx)
{
    size_t i, begin;
    if (!s || s->busy || !visit || depth > s->depth) return 0;
    begin = start(s, depth);
    s->busy = 1;
    for (i = begin; i < s->length; i++) {
        const Undo *u = &s->undo[i];
        const Cell *c = &s->cells[u->cell];
        if (u->prev <= begin && !equal(&u->old, &c->value) &&
            visit(ctx, c->space, &c->address, key_of(c), &u->old, &c->value) != 1)
            break;
    }
    s->busy = 0;
    return i == s->length;
}

/* A temporary set of modified contract addresses. Store indices into
 * cells, not duplicate felts. Clear only the current transaction's range. */
static int scratch(BfState *s, size_t n, size_t *mask)
{
    size_t cap = 16;
    while (cap / 2 < n) {
        if (cap > (size_t)-1 / 2) return 0;
        cap *= 2;
    }
    if (cap > s->scratch_capacity) {
        size_t *p;
        if (cap > (size_t)-1 / sizeof(*p)) return 0;
        p = realloc(s->scratch, cap * sizeof(*p));
        if (!p) return 0;
        s->scratch = p;
        s->scratch_capacity = cap;
    }
    memset(s->scratch, 0, cap * sizeof(*s->scratch));
    *mask = cap - 1;
    return 1;
}

static int first_contract(BfState *s, size_t cell, size_t mask)
{
    const Felt *a = &s->cells[cell].address;
    size_t i = index_of(BF_NONCE, a, NULL, mask);
    while (s->scratch[i]) {
        if (equal(&s->cells[s->scratch[i] - 1].address, a)) return 0;
        i = (i + 1) & mask;
    }
    s->scratch[i] = cell + 1;
    return 1;
}

static int counts(BfState *s, size_t depth, const Felt *token,
                  const Felt *balance, int split, BfCounts *out)
{
    BfCounts d;
    size_t i, begin, mask;
    if (!s || s->busy || !out || depth > s->depth) return 0;
    begin = start(s, depth);
    if (!scratch(s, s->length - begin, &mask)) return 0;
    memset(&d, 0, sizeof(d));
    for (i = begin; i < s->length; i++) {
        const Undo *u = &s->undo[i];
        const Cell *c = &s->cells[u->cell];
        const Felt *middle = NULL;
        int fee;
        if (u->prev > begin) continue;
        /* StateCache::squash_state_diff before 0.13.4 combines two
         * per-phase diffs. For a key written in both open frames the
         * second undo is exactly the value after validation. */
        if (split && c->last != i+1) middle = &s->undo[c->last-1].old;
        if (equal(&u->old, &c->value) && (!middle || equal(middle, &c->value))) continue;
        fee = token && equal(token, &c->address);
        switch (c->space) {
        case BF_COMPILED_HASH: d.compiled_updates++; continue;
        case BF_DECLARED: d.declared++; continue;
        case BF_CLASS_HASH: d.class_updates++; break;
        case BF_NONCE: d.nonce_updates++; break;
        case BF_STORAGE:
            d.storage_updates++;
            if (equal(&u->old, &zero) ||
                (middle && equal(middle, &zero) && !equal(&c->value, &zero))) d.allocated++;
            if (fee && balance && equal(balance, &c->key)) balance = NULL;
            break;
        }
        if (!fee && first_contract(s, u->cell, mask)) d.modified_contracts++;
    }
    if (balance) d.storage_updates++;
    *out = d;
    return 1;
}

int bf_state_counts(BfState *s, size_t depth, BfCounts *out)
{
    return counts(s, depth, NULL, NULL, 0, out);
}

int bf_state_fee_counts(BfState *s, size_t depth, const Felt *token,
                        const Felt *balance, BfCounts *out)
{
    return patricia(token) && (!balance || patricia(balance)) &&
           counts(s, depth, token, balance, 0, out);
}

int bf_split_fee_counts(BfState *s, size_t depth, const Felt *token,
                        const Felt *balance, BfCounts *out)
{
    return s && depth < s->depth && depth == s->depth-1 &&
           patricia(token) && patricia(balance) && counts(s, depth, token, balance, 1, out);
}

static int reads(BfState *s, int os, BfVisit visit, void *ctx)
{
    size_t i, limit;
    if (!s || s->busy || !visit) return 0;
    limit = s->used;
    if (os) {
        Felt ready = zero;
        int have_ready = 0;
        for (i = 0; i < limit; i++) {
            /* lookups may relocate cells, so copy the address first. */
            Felt a = s->cells[i].address;
            BfSpace space = s->cells[i].space;
            if (!s->cells[i].touched) continue;
            if (space == BF_DECLARED) {
                if (!lookup(s, BF_COMPILED_HASH, &a, NULL, NULL)) return 0;
            } else if (space != BF_COMPILED_HASH) {
                /* Touched metadata cannot disappear during this pass.
                 * Cache the address only after both leaves are present.
                 * No pointer into the growing table survives a lookup. */
                if (have_ready && equal(&a, &ready)) continue;
                if ((space != BF_CLASS_HASH && !lookup(s, BF_CLASS_HASH, &a, NULL, NULL)) ||
                    (space != BF_NONCE && !lookup(s, BF_NONCE, &a, NULL, NULL))) return 0;
                ready = a;
                have_ready = 1;
            }
        }
    }
    s->busy = 1;
    for (i = 0; i < s->used; i++) {
        const Cell *c = &s->cells[i];
        if (!c->touched || (os && c->space == BF_DECLARED)) continue;
        if (visit(ctx, c->space, &c->address, key_of(c),
                  &c->initial, &c->initial) != 1) break;
    }
    s->busy = 0;
    return i == s->used;
}

int bf_state_reads(BfState *s, BfVisit visit, void *ctx)
{
    return reads(s, 0, visit, ctx);
}

int bf_state_os_reads(BfState *s, BfVisit visit, void *ctx)
{
    return reads(s, 1, visit, ctx);
}

int bf_state_preprocess(BfState *s, unsigned long number, const Felt *old_hash)
{
    static const Felt system = {{1, 0, 0, 0}};
    Felt key = zero;
    if (!s || s->busy) return 0;
    if (number < 10) return !old_hash;
    key.limb[0] = number - 10;
    return bf_state_set(s, BF_STORAGE, &system, &key, old_hash);
}

/* Aliases are allocated in consensus order, independent of cache insertion
 * order. For each address, process changed slots first, then the address. */
static const Felt aliases = {{2, 0, 0, 0}};

static int compare(const Felt *a, const Felt *b)
{
    int i;
    for (i = 3; i >= 0; i--)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

static int by_address_and_key(const void *left, const void *right)
{
    const AliasItem *a = left, *b = right;
    int order = compare(&a->address, &b->address);
    return order ? order : compare(&a->key, &b->key);
}

static int at_least(const Felt *x, unsigned long n)
{
    return x->limb[3] || x->limb[2] || x->limb[1] || x->limb[0] >= n;
}

static int insert_alias(BfState *s, const Felt *key, Felt *next)
{
    static const Felt one = {{1, 0, 0, 0}};
    Felt current;
    if (!at_least(key, 128)) return 1;
    if (!bf_state_get(s, BF_STORAGE, &aliases, key, &current)) return 0;
    if (!equal(&current, &zero)) return patricia(&current) && at_least(&current, 128);
    if (!bf_state_set(s, BF_STORAGE, &aliases, key, next)) return 0;
    felt_add(next, next, &one);
    return patricia(next);
}

int bf_state_allocate_aliases(BfState *s)
{
    size_t i, n = 0;
    AliasItem *items = NULL;
    Felt next;
    if (!s || s->busy || s->length > (size_t)-1 / sizeof(*items)) return 0;
    if (s->length > s->item_capacity) {
        items = realloc(s->items, s->length * sizeof(*items));
        if (!items) return 0;
        s->items = items;
        s->item_capacity = s->length;
    }
    items = s->items;
    for (i = 0; i < s->length; i++) {
        const Undo *u = &s->undo[i];
        const Cell *c = &s->cells[u->cell];
        if (u->prev || equal(&u->old, &c->value) || c->space > BF_CLASS_HASH ||
            !at_least(&c->address, 16)) continue;
        items[n].address = c->address;
        items[n++].key = c->key;
    }
    if (n > 1) qsort(items, n, sizeof(*items), by_address_and_key);
    if (!bf_state_begin(s)) return 0;
    if (!bf_state_get(s, BF_STORAGE, &aliases, &zero, &next)) goto fail;
    if (equal(&next, &zero)) next.limb[0] = 128;
    if (!patricia(&next) || !at_least(&next, 128)) goto fail;
    for (i = 0; i < n; i++) {
        if (!insert_alias(s, &items[i].key, &next)) goto fail;
        if ((i + 1 == n || !equal(&items[i].address, &items[i + 1].address)) &&
            !insert_alias(s, &items[i].address, &next)) goto fail;
    }
    if (!bf_state_set(s, BF_STORAGE, &aliases, &zero, &next)) goto fail;
    return bf_state_commit(s);
fail:
    bf_state_rollback(s);
    return 0;
}

typedef struct { BfState *s; BfVisit visit; void *ctx; } Compression;

static const Felt *alias_of(const BfState *s, const Felt *key)
{
    size_t id;
    const Felt *value;
    if (!at_least(key, 128)) return key;
    id = s->buckets[probe(s, BF_STORAGE, &aliases, key)];
    if (!id) return NULL;
    value = &s->cells[id - 1].value;
    return patricia(value) && at_least(value, 128) ? value : NULL;
}

static int compressed(void *ctx, BfSpace space, const Felt *a, const Felt *key,
                      const Felt *before, const Felt *after)
{
    Compression *c = ctx;
    if (space == BF_STORAGE && at_least(a, 16)) {
        key = alias_of(c->s, key);
        if (!key) return 0;
    }
    if (space <= BF_CLASS_HASH) {
        a = alias_of(c->s, a);
        if (!a) return 0;
    }
    return c->visit(c->ctx, space, a, key, before, after);
}

int bf_state_compressed_diff(BfState *s, BfVisit visit, void *ctx)
{
    Compression c;
    if (!visit) return 0;
    c.s = s;
    c.visit = visit;
    c.ctx = ctx;
    return bf_state_diff(s, 0, compressed, &c);
}

/* Overlays have no seeds. Every cached leaf is an actual first touch,
 * even after a nested rollback. Keep the allocations for the next job. */
void bf_overlay_clear(BfState *s)
{
    size_t n = s->used;
    if (n >= s->capacity / 32) {
        memset(s->buckets, 0, s->capacity * sizeof(*s->buckets));
    } else {
        /* After an unusually large transaction, clear only live slots.
         * Reverse insertion order preserves every earlier probe chain,
         * including after expand(), which reinserts in dense order. */
        while (n) {
            const Cell *c = &s->cells[--n];
            s->buckets[probe(s, c->space, &c->address, key_of(c))] = 0;
        }
    }
    s->used = s->length = s->depth = 0;
}

BfState *bf_state_take(BfState **slot, BfRead read, void *ctx)
{
    BfState *s;
    if (!slot || !*slot) return bf_state_create(read, ctx);
    s = *slot;
    *slot = NULL;
    s->read = read;
    s->ctx = ctx;
    return s;
}

/* Clearing the index and all live lengths disconnects every old value.
 * Neither callback survives. Retain at most 8K buckets per table, and
 * discard outsize journals and sort buffers after pathological blocks.
 * These bounds affect retention only, never the size of a valid block. */
void bf_state_release(BfState **slot, BfState *s)
{
    if (!s) return;
    if (!slot || s->capacity > 8192 || s->undo_capacity > 8192 ||
        s->scratch_capacity > 16384 || s->mark_capacity > 64 ||
        s->item_capacity > 8192) {
        bf_state_destroy(s);
        return;
    }
    bf_overlay_clear(s);
    s->read = NULL;
    s->ctx = NULL;
    *slot = s;
}

/* Never call lookup on a speculative read. It would retain a stale path
 * in the parent OS witness and could even reorder the final read stream. */
int bf_overlay_read(BfState *s, BfSpace space, const Felt *a, const Felt *key, Felt *value)
{
    size_t id = s->buckets[probe(s, space, a, key)];
    if (id) {
        *value = s->cells[id - 1].value;
        return 1;
    }
    if (s->read) return s->read(s->ctx, space, a, key, value);
    *value = zero;
    return 1;
}

/* Zero denotes no conflict. A tag may only delay speculative work. */
unsigned long bf_read_tag(BfSpace space, const Felt *a, const Felt *key)
{
    return index_of(space,a,key,(size_t)-1) | (1UL<<63);
}

BfTurn bf_overlay_check(const BfState *parent, const BfState *s, size_t validated)
{
    return bf_overlay_conflict(parent,s,validated,NULL);
}

/* Absence in the parent implies the immutable host value is still current.
 * Compare values, including all four limbs, never bucket numbers or hashes. */
BfTurn bf_overlay_conflict(const BfState *parent, const BfState *s,
                           size_t validated, unsigned long *tag)
{
    size_t i;
    for (i = 0; i < s->used; ++i) {
        const Cell *c = &s->cells[i];
        size_t id = parent->buckets[probe(parent, c->space, &c->address, key_of(c))];
        if (id && !equal(&parent->cells[id - 1].value, &c->initial)) {
            if (tag) *tag = bf_read_tag(c->space,&c->address,key_of(c));
            return validated && i >= validated ? BF_RETRY_EXECUTE : BF_RESTART;
        }
    }
    return BF_CURRENT;
}

int bf_overlay_current(const BfState *parent, const BfState *s)
{
    return bf_overlay_check(parent,s,0) == BF_CURRENT;
}

size_t bf_overlay_size(const BfState *s)
{
    return s->used;
}

/* An overlay records first touches in insertion order. After rolling back
 * execute, no undo record may reference a suffix cell. Removing those cells
 * in reverse keeps the probe chain of every earlier insertion intact, even
 * after a growth (expand rebuilds in the same insertion order). */
int bf_overlay_discard_suffix(BfState *s, size_t keep)
{
    size_t i;
    if (s->busy || keep > s->used) return 0;
    for (i = keep; i < s->used; ++i)
        if (s->cells[i].last) return 0;
    while (s->used > keep) {
        const Cell *c = &s->cells[--s->used];
        s->buckets[probe(s, c->space, &c->address, key_of(c))] = 0;
    }
    return 1;
}

/* The validated prefix has been held stable through transfer and admission.
 * Import reads in first-touch order and writes in journal order, preserving
 * pre-block values for existing cells and avoiding a second host lookup.
 * On allocation failure the caller discards the entire candidate. */
int bf_overlay_publish(BfState *parent, const BfState *s)
{
    size_t i;
    for (i = 0; i < s->used; ++i) {
        const Cell *c = &s->cells[i];
        size_t slot = probe(parent, c->space, &c->address, key_of(c));
        size_t id = parent->buckets[slot];
        /* An existing leaf may only be a seed. Even a read whose write
         * reverted is a dependency of this accepted transaction. */
        Cell *dst = id ? &parent->cells[id - 1] :
            lookup_slot(parent, c->space, &c->address, key_of(c), &c->initial, slot);
        if (!dst) return 0;
        dst->touched = 1;
    }
    for (i = 0; i < s->length; ++i) {
        const Cell *c = &s->cells[s->undo[i].cell];
        if (!bf_state_set(parent, c->space, &c->address, key_of(c), &c->value))
            return 0;
    }
    return 1;
}
