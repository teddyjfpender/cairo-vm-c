/* Typed subset of the Cairo 0 and Starknet OS hint processors. No Python
 * execution, source-string heuristics, per-step parsing or heap growth. */
#include "dispatch.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { CvmError code_ = (expr); if (code_) return code_; } while (0)
enum { FIRST_SEGMENT = 16, DICT_STRIDE = 3 };
typedef struct { size_t initial; CvmWord remaining; int loop; } Scope;
typedef struct { size_t id, cursor; CvmValue fallback; } Tracker;
typedef struct { uint32_t id, next; Felt key; CvmValue value; } Entry;
typedef struct { size_t count, first, pos, depth; } Squash;

struct SnosDispatch {
    SnosMap map;
    SnosSite *sites;
    uint32_t *start, *slots, *heads;
    size_t mask;
    Entry *entries;
    Tracker *trackers;
    Scope *scopes;
    uint32_t *order;
    Felt *keys;
    size_t state_id, class_id;
    const Felt *counter;
    enum { STATE_UNOPENED, STATE_OPEN, CLASS_PENDING, CLASS_OPEN } phase;
    Squash squash;
    SnosProgress progress;
    SnosHostRequest input;
    SnosCapture capture;
    Felt hash;
    size_t ids, calls, accesses;
    int bound, running, checked_block, checked_tx, loaded, started;
};

/* 'r' consumes a value, 'w' names a destination. An absent row is
 * unsupported even when its numeric code happens to be in range. */
static const char *const roles[SNOS_OP_END] = {
    [SNOS_ADD_SEGMENT] = "", [SNOS_ENTER_SCOPE] = "", [SNOS_EXIT_SCOPE] = "",
    [SNOS_ENTER_LOOP] = "r", [SNOS_CONTINUE_LOOP] = "w",
    [SNOS_DEFAULT_DICT_NEW] = "r", [SNOS_DICT_READ] = "rrw",
    [SNOS_DICT_WRITE] = "rrr", [SNOS_DICT_UPDATE] = "rrrr",
    [SNOS_DICT_COPY] = "r", [SNOS_DICT_NEW] = "", [SNOS_DICT_UPDATE_PTR] = "rr",
    [SNOS_SQUASH] = "rrrww", [SNOS_SQUASH_FIRST] = "w",
    [SNOS_SQUASH_SKIP] = "w", [SNOS_SQUASH_DELTA] = "w",
    [SNOS_SQUASH_CONTINUE] = "w", [SNOS_SQUASH_USED] = "r",
    [SNOS_SQUASH_ASSERT_EMPTY] = "", [SNOS_SQUASH_NEXT] = "w",
    [SNOS_SQUASH_DONE] = "", [SNOS_N_BLOCKS] = "w", [SNOS_BLOCK_INFO] = "w",
    [SNOS_CHAIN] = "ww", [SNOS_OUTPUT_MODE] = "ww", [SNOS_OLD_HASH] = "rw",
    [SNOS_CHECK_BLOCK_HASH] = "r", [SNOS_N_TXS] = "w", [SNOS_LOAD_NEXT_TX] = "w",
    [SNOS_START_TX] = "", [SNOS_END_TX] = "", [SNOS_TX_VERSION] = "w",
    [SNOS_CONTRACT] = "w", [SNOS_NONCE] = "w", [SNOS_TX_CALLDATA] = "ww",
    [SNOS_SIGNATURE] = "ww", [SNOS_ACCOUNT_DEPLOYMENT] = "ww",
    [SNOS_PROOF_FACTS] = "ww", [SNOS_CHECK_TX_HASH] = "r", [SNOS_IS_REVERTED] = "w",
    [SNOS_FEE] = "w", [SNOS_KEY_SMALL] = "rw", [SNOS_CHECK_KEY] = "r",
    [SNOS_ADDRESS_SMALL] = "rw", [SNOS_ALIAS_COUNTER] = "w",
    [SNOS_INITIALIZE_STATE_CHANGES] = "", [SNOS_INITIALIZE_CLASS_HASHES] = "",
    [SNOS_STATE_ENTRY] = "rrw", [SNOS_CHECK_CALL] = "rrrrr",
    [SNOS_CALL_INPUT] = "rww", [SNOS_CALL_RESULT] = "rww",
    [SNOS_CALL_INFO] = "rwwww", [SNOS_NEXT_ACCESS] = "rrrrw", [SNOS_ACCESS_FLAGS] = "ww"
};

static int valid_site(const SnosSite *s)
{
    if ((unsigned)s->kind >= SNOS_OP_END || !roles[s->kind]) return 0;
    const char *spec = roles[s->kind];
    size_t n = strlen(spec);
    for (size_t i = 0; i < 5; ++i) {
        SnosRef f = s->refs[i];
        if (i >= n) {
            if (f.base || f.offset || f.field) return 0;
        } else if (f.base == SNOS_INTEGER) {
            if (spec[i] != 'r' || f.offset < 0 || f.field) return 0;
        } else {
            if (f.base < SNOS_AP || f.base > SNOS_FP_INDIRECT ||
                f.offset < -32768 || f.offset > 32767 ||
                f.field < -32768 || f.field > 32767 ||
                (f.base <= SNOS_FP && f.field)) return 0;
        }
    }
    return 1;
}

void snos_dispatch_free(SnosDispatch *d)
{
    if (!d) return;
    free(d->sites);
    free(d->start);
    free(d->slots);
    free(d->entries);
    free(d->heads);
    free(d->trackers);
    free(d->scopes);
    free(d->order);
    free(d->keys);
    free(d);
}

CvmError snos_dispatch_new(const SnosMap *m, SnosDispatch **out)
{
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (!m || !m->count || !m->sites || !m->scope_limit || !m->hint_limit ||
        !m->plan.capacity || !m->plan.words || m->plan.main_pc >= m->plan.words ||
        m->plan.segments < FIRST_SEGMENT || (!!m->plan.code == !!m->plan.compiled))
        return CVM_OPERAND;
    if (m->plan.words > 1048576 || m->plan.segments > 65536 || m->count > 1048576 ||
        m->scope_limit > 65536 || m->key_limit > 32000000 ||
        m->read_limit > 32000000 || m->squash_limit > 32000000)
        return CVM_LIMIT;
    for (size_t i = 0; i < m->count; ++i)
        if (m->sites[i].pc >= m->plan.words ||
            (i && m->sites[i-1].pc > m->sites[i].pc) || !valid_site(m->sites+i))
            return CVM_HINT;
    SnosDispatch *d = calloc(1, sizeof *d);
    if (!d) return CVM_LIMIT;
    d->map = *m;
    d->sites = malloc(m->count * sizeof *d->sites);
    d->start = malloc((m->plan.words+1)*sizeof *d->start);
    d->scopes = calloc(m->scope_limit, sizeof *d->scopes);
    d->trackers = calloc(m->plan.segments, sizeof *d->trackers);
    size_t n = 1;
    while (n < 2*m->key_limit) n *= 2;
    d->mask = n-1;
    d->slots = calloc(n, sizeof *d->slots);
    /* Each id owns one segment or a pending initial_dict. The class
     * dictionary has one extra reservation until InitializeClassHashes. */
    d->heads = malloc((m->plan.segments+m->scope_limit+2)*sizeof *d->heads);
    if (m->key_limit) d->entries = malloc(m->key_limit*sizeof *d->entries);
    size_t rows = m->squash_limit > m->read_limit ? m->squash_limit : m->read_limit;
    if (rows) d->order = malloc(rows*sizeof *d->order);
    if (m->squash_limit) d->keys = malloc(m->squash_limit*sizeof *d->keys);
    if (!d->sites || !d->start || !d->scopes || !d->trackers || !d->slots || !d->heads ||
        (m->key_limit && !d->entries) || (rows && !d->order) || (m->squash_limit && !d->keys)) {
        snos_dispatch_free(d);
        return CVM_LIMIT;
    }
    memcpy(d->sites, m->sites, m->count*sizeof *d->sites);
    d->map.sites = d->sites;
    uint32_t i = 0;
    for (size_t pc = 0; pc <= m->plan.words; ++pc) {
        d->start[pc] = i;
        while (i < m->count && d->sites[i].pc == pc) ++i;
    }
    d->progress.site = SIZE_MAX;
    *out = d;
    return CVM_OK;
}

SnosProgress snos_dispatch_progress(const SnosDispatch *d)
{
    return d ? d->progress : (SnosProgress){.site = SIZE_MAX};
}

static int cmp(const Felt *a, const Felt *b)
{
    for (int i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

static int matches(CvmValue v, const Felt *f)
{
    return v.kind == CVM_FELT && !cmp(&v.as.f, f);
}

static int same(CvmValue a, CvmValue b)
{
    if (a.kind != b.kind) return 0;
    if (a.kind == CVM_FELT) return matches(a, &b.as.f);
    return a.kind == CVM_PTR && a.as.p.seg == b.as.p.seg && a.as.p.off == b.as.p.off;
}

static CvmValue number(CvmWord n)
{
    return (CvmValue){.kind=CVM_FELT, .as.f={{n}}};
}

static CvmError word(CvmValue x, CvmWord *v)
{
    if (x.kind != CVM_FELT || (x.as.f.limb[1] | x.as.f.limb[2] | x.as.f.limb[3]))
        return CVM_OPERAND;
    *v = x.as.f.limb[0];
    return CVM_OK;
}

static CvmError offset(CvmAddr *a, int by)
{
    if (by < 0 ? a->off < (CvmWord)-by : a->off > ULONG_MAX - (CvmWord)by)
        return CVM_ADDRESS;
    a->off += (CvmWord)by;
    return CVM_OK;
}

static CvmError reference(SnosRun *r, CvmRegs regs, SnosRef ref, CvmAddr *a)
{
    a->seg = 1;
    a->off = ref.base == SNOS_FP || ref.base == SNOS_FP_INDIRECT ? regs.fp : regs.ap;
    CHECK(offset(a, ref.offset));
    if (ref.base == SNOS_AP_INDIRECT || ref.base == SNOS_FP_INDIRECT) {
        CvmValue p = snos_read(r, *a);
        if (p.kind != CVM_PTR) return CVM_OPERAND;
        *a = p.as.p;
        CHECK(offset(a, ref.field));
    }
    return CVM_OK;
}

static CvmError segment(SnosDispatch *d, size_t cells, CvmAddr *base)
{
    size_t i = FIRST_SEGMENT + d->progress.segments;
    if (i >= d->map.plan.segments || cells > d->map.plan.capacity[i]) return CVM_LIMIT;
    *base = (CvmAddr){(long)i, 0};
    ++d->progress.segments;
    return CVM_OK;
}

static CvmError put_felt(SnosRun *r, CvmAddr a, Felt x)
{
    return snos_assign(r, a, (CvmValue){.kind=CVM_FELT, .as.f=x});
}

static CvmError put_pointer(SnosRun *r, CvmAddr a, CvmAddr x)
{
    return snos_assign(r, a, (CvmValue){.kind=CVM_PTR, .as.p=x});
}

static CvmError push(SnosDispatch *d, int loop, CvmWord count)
{
    if (d->progress.depth == d->map.scope_limit) return CVM_LIMIT;
    d->scopes[d->progress.depth++] = (Scope){.loop=loop, .remaining=count};
    return CVM_OK;
}

static CvmError reserve_dict(SnosDispatch *d, size_t *id)
{
    if (d->ids >= d->map.plan.segments+d->map.scope_limit+1) return CVM_LIMIT;
    *id = ++d->ids;
    d->heads[*id] = 0;
    return CVM_OK;
}

/* A slot stores index + 1. Compare every key limb before accepting a hit. */
static size_t slot_for(const SnosDispatch *d, size_t id, const Felt *key)
{
    uint64_t h = id;
    for (size_t i = 0; i < 4; ++i) {
        h = (h ^ key->limb[i]) * UINT64_C(0x9e3779b97f4a7c15);
        h ^= h >> 31;
    }
    size_t slot = h & d->mask;
    while (d->slots[slot]) {
        const Entry *e = d->entries + (d->slots[slot]-1);
        if (e->id == id && !cmp(&e->key, key)) break;
        slot = (slot+1) & d->mask;
    }
    return slot;
}

static Entry *lookup(SnosDispatch *d, size_t id, const Felt *key, const CvmValue *initial)
{
    size_t slot = slot_for(d, id, key);
    if (d->slots[slot]) return d->entries + (d->slots[slot]-1);
    if (!initial || d->progress.keys == d->map.key_limit) return NULL;
    Entry *e = d->entries + d->progress.keys++;
    *e = (Entry){(uint32_t)id, d->heads[id], *key, *initial};
    d->heads[id] = d->slots[slot] = (uint32_t)d->progress.keys;
    return e;
}

static void reset_tables(SnosDispatch *d)
{
    size_t n = d->progress.keys;
    if (n > d->mask/16) memset(d->slots, 0, (d->mask+1)*sizeof *d->slots);
    else {
        /* Reverse insertion order keeps every earlier probe chain intact. */
        while (n) {
            const Entry *e = d->entries + --n;
            d->slots[slot_for(d,e->id,&e->key)] = 0;
        }
    }
    memset(d->trackers + FIRST_SEGMENT, 0, d->progress.segments*sizeof *d->trackers);
    d->progress = (SnosProgress){.site=SIZE_MAX};
}

static CvmError dictionary(SnosDispatch *d, SnosRun *r, SnosOp op,
                           const CvmValue *v, const CvmAddr *a, CvmAddr ap)
{
    Scope *scope = d->scopes + d->progress.depth-1;
    if (op == SNOS_DEFAULT_DICT_NEW || op == SNOS_DICT_NEW) {
        if (op == SNOS_DICT_NEW && !scope->initial) return CVM_HINT;
        CvmAddr p;
        CHECK(segment(d, 0, &p));
        Tracker *t = d->trackers + p.seg;
        if (op == SNOS_DICT_NEW) {
            t->id = scope->initial;
            if (t->id == d->state_id) d->phase = STATE_OPEN;
            if (t->id == d->class_id) d->phase = CLASS_OPEN;
            scope->initial = 0;
        } else {
            CHECK(reserve_dict(d, &t->id));
            t->fallback = v[0];
        }
        return put_pointer(r, ap, p);
    }
    if (v[0].kind != CVM_PTR) return CVM_OPERAND;
    CvmAddr p = v[0].as.p;
    if ((size_t)p.seg >= d->map.plan.segments) return CVM_ADDRESS;
    Tracker *t = d->trackers + p.seg;
    if (!t->id || p.off != t->cursor) return CVM_HINT;
    if (op == SNOS_DICT_COPY) {
        CHECK(push(d, 0, 0));
        size_t id;
        CHECK(reserve_dict(d, &id));
        d->scopes[d->progress.depth-1].initial = id;
        /* Copy only this dictionary, independently of all other keys. */
        for (uint32_t at = d->heads[t->id]; at;) {
            const Entry *e = d->entries + (at-1);
            if (!lookup(d, id, &e->key, &e->value)) return CVM_LIMIT;
            at = e->next;
        }
        return CVM_OK;
    }
    if (op == SNOS_DICT_UPDATE_PTR) {
        if (p.off || v[1].kind != CVM_PTR || v[1].as.p.seg != p.seg ||
            v[1].as.p.off % DICT_STRIDE ||
            v[1].as.p.off > d->map.plan.capacity[p.seg]) return CVM_HINT;
        t->cursor = v[1].as.p.off;
        return CVM_OK;
    }
    if (v[1].kind != CVM_FELT) return CVM_OPERAND;
    if (op == SNOS_STATE_ENTRY) {
        if (t->id != d->state_id) return CVM_HINT;
        Entry *e = lookup(d, t->id, &v[1].as.f, NULL);
        if (!e) return CVM_MISSING;
        if (e->value.kind != CVM_PTR) return CVM_OPERAND;
        /* The OS reads this tracker without appending a DictAccess. */
        return snos_assign(r, a[2], e->value);
    }
    if (t->cursor > d->map.plan.capacity[p.seg] ||
        d->map.plan.capacity[p.seg] - t->cursor < DICT_STRIDE) return CVM_LIMIT;
    const CvmValue *fallback = t->fallback.kind ? &t->fallback : NULL;
    Entry *e = lookup(d, t->id, &v[1].as.f, fallback);
    if (!e) return fallback ? CVM_LIMIT : CVM_MISSING;
    if (op == SNOS_DICT_READ) CHECK(snos_assign(r, a[2], e->value));
    else if (op == SNOS_DICT_WRITE) {
        ++p.off;
        CHECK(snos_assign(r, p, e->value));
        e->value = v[2];
    } else {
        if (!same(v[2], e->value)) return CVM_ASSERT;
        e->value = v[3];
    }
    t->cursor += DICT_STRIDE;
    return CVM_OK;
}

/* Both state initialization and squash sort compact row indices. A heap
 * bounds scratch use even on libraries whose qsort allocates internally. */
typedef int (*Greater)(const void *, uint32_t, uint32_t);
static void sift(uint32_t *a, size_t n, size_t i, Greater after, const void *ctx)
{
    while (i < n/2) {
        size_t child = 2*i+1;
        if (child+1 < n && after(ctx, a[child+1], a[child])) ++child;
        if (!after(ctx, a[child], a[i])) break;
        uint32_t tmp = a[child];
        a[child] = a[i];
        a[i] = tmp;
        i = child;
    }
}

static void order_rows(uint32_t *a, size_t n, Greater after, const void *ctx)
{
    for (uint32_t i = 0; i < n; ++i) a[i] = i;
    for (size_t i = n/2; i; --i) sift(a, n, i-1, after, ctx);
    for (size_t i = n; i > 1; --i) {
        uint32_t tmp = a[i-1];
        a[i-1] = a[0];
        a[0] = tmp;
        sift(a, i-1, 0, after, ctx);
    }
}

static int later_access(const void *ctx, uint32_t a, uint32_t b)
{
    const Felt *keys = ctx;
    int c = cmp(keys+a, keys+b);
    return c ? c > 0 : a > b;
}

/* StateMaps::get_contract_addresses is the union of storage, class hash
 * and nonce addresses. Sort those together and put the separate compiled
 * class map last, even if a class hash has the same bits as an address. */
static int compare_read(const SnosRead *a, const SnosRead *b)
{
    int classes = (a->space == BF_COMPILED_HASH) - (b->space == BF_COMPILED_HASH);
    if (classes) return classes;
    int c = cmp(&a->address, &b->address);
    if (c) return c;
    if (a->space != b->space) return a->space > b->space ? 1 : -1;
    return cmp(&a->key, &b->key);
}

static int later_read(const void *ctx, uint32_t a, uint32_t b)
{
    const SnosRead *reads = ctx;
    return compare_read(reads+a, reads+b) > 0;
}

/* The capture is already authenticated by snos_block's state provider.
 * Check its internal consistency without querying that provider again.
 * A declaration flag has no corresponding OS leaf. */
static CvmError check_writes(const SnosDispatch *d)
{
    const SnosCapture *c = &d->capture;
    const Felt system = {{1}}, history = {{d->input.block->number-10}};
    const uint32_t seen = UINT32_C(1) << 31;
    int buffered = 0;
    if (c->nwrites > 2*c->nos) return CVM_LIMIT;
    for (size_t i = 0; i < c->nwrites; ++i) {
        const SnosWrite *w = c->writes+i;
        if (w->space == BF_DECLARED) continue;
        SnosRead query = {.space=w->space, .address=w->address, .key=w->key};
        size_t lo = 0, hi = c->nos;
        while (lo < hi) {
            size_t mid = lo+(hi-lo)/2;
            const SnosRead *row = c->os_reads + (d->order[mid] & ~seen);
            if (compare_read(row, &query) < 0) lo = mid+1;
            else hi = mid;
        }
        if (lo == c->nos) return CVM_MISSING;
        const SnosRead *row = c->os_reads + (d->order[lo] & ~seen);
        if (compare_read(row, &query)) return CVM_MISSING;
        if ((d->order[lo] & seen) || cmp(&w->before, &row->value) ||
            !cmp(&w->before, &w->after) || !felt_valid(&w->after)) return CVM_IDENTITY;
        d->order[lo] |= seen;
        if (w->space == BF_STORAGE && !cmp(&w->address, &system) && !cmp(&w->key, &history)) {
            if (cmp(&w->after, d->input.old_hash)) return CVM_IDENTITY;
            buffered = 1;
        }
    }
    return buffered ? CVM_OK : CVM_MISSING;
}

static CvmError initial_state(SnosDispatch *d, SnosRun *r)
{
    const SnosRead *rows = d->capture.os_reads;
    const Felt aliases = {{2}}, zero = {{0}};
    uint32_t *order = d->order;
    size_t n = d->capture.nos;
    if (!n) return CVM_MISSING;
    if (n > d->map.read_limit) return CVM_LIMIT;
    for (size_t i = 0; i < n; ++i) {
        const SnosRead *v = rows+i;
        if ((unsigned)v->space > BF_COMPILED_HASH || !felt_valid(&v->value) ||
            (v->space == BF_COMPILED_HASH ? !felt_valid(&v->address) : v->address.limb[3] >> 59) ||
            (v->space == BF_STORAGE ? (v->key.limb[3] >> 59) != 0 : cmp(&v->key, &zero)))
            return CVM_OPERAND;
    }
    order_rows(order, n, later_read, rows);
    for (size_t i = 1; i < n; ++i)
        if (!compare_read(rows+order[i-1], rows+order[i])) return CVM_IDENTITY;

    CHECK(reserve_dict(d, &d->state_id));
    CHECK(reserve_dict(d, &d->class_id));
    size_t i = 0;
    while (i < n && rows[order[i]].space != BF_COMPILED_HASH) {
        const Felt *address = &rows[order[i]].address;
        const Felt *nonce = NULL, *class_hash = NULL;
        do {
            const SnosRead *v = rows + order[i++];
            if (v->space == BF_NONCE) nonce = &v->value;
            else if (v->space == BF_CLASS_HASH) class_hash = &v->value;
            else if (!cmp(address, &aliases) && !cmp(&v->key, &zero)) d->counter = &v->value;
        } while (i < n && rows[order[i]].space != BF_COMPILED_HASH &&
                 !cmp(address, &rows[order[i]].address));
        if (!nonce || !class_hash) return CVM_MISSING;

        /* commitment.cairo StateEntry. Each contract starts with an empty
         * storage access log. The storage values stay in the capture. */
        CvmAddr storage, entry;
        CHECK(segment(d, 0, &storage));
        CHECK(segment(d, 3, &entry));
        CvmValue ptr = {.kind=CVM_PTR, .as.p=entry};
        if (!lookup(d, d->state_id, address, &ptr)) return CVM_LIMIT;
        CHECK(put_felt(r, entry, *class_hash));
        ++entry.off;
        CHECK(put_pointer(r, entry, storage));
        ++entry.off;
        CHECK(put_felt(r, entry, *nonce));
    }
    for (; i < n; ++i) {
        const SnosRead *v = rows + order[i];
        CvmValue value = {.kind=CVM_FELT, .as.f=v->value};
        if (!lookup(d, d->class_id, &v->address, &value)) return CVM_LIMIT;
    }
    if (!d->counter) return CVM_MISSING;
    return check_writes(d);
}

static CvmError squash(SnosDispatch *d, SnosRun *r, SnosOp op,
                       const CvmValue *v, const CvmAddr *a)
{
    Squash *q = &d->squash;
    uint32_t *x = d->order;
    Felt *keys = d->keys;
    if (op == SNOS_SQUASH) {
        CvmWord diff, n;
        if (q->count || v[0].kind != CVM_PTR) return CVM_HINT;
        CHECK(word(v[1], &diff));
        CHECK(word(v[2], &n));
        if (!n || n > d->map.squash_limit) return CVM_LIMIT;
        CvmAddr p = v[0].as.p;
        if (diff != DICT_STRIDE*n || p.off > ULONG_MAX-diff) return CVM_ASSERT;
        for (size_t i = 0; i < n; ++i, p.off += DICT_STRIDE) {
            CvmValue key = snos_read(r, p);
            if (key.kind != CVM_FELT) return CVM_OPERAND;
            keys[i] = key.as.f;
        }
        order_rows(x, n, later_access, keys);
        *q = (Squash){.count=n, .depth=d->progress.depth};
        const Felt *top = keys + x[n-1];
        CHECK(snos_assign(r, a[3], number((top->limb[2] | top->limb[3]) != 0)));
        return put_felt(r, a[4], keys[x[0]]);
    }
    if (!q->count || q->depth != d->progress.depth) return CVM_HINT;
    if (op == SNOS_SQUASH_FIRST) {
        if (q->pos != q->first) return CVM_HINT;
        return snos_assign(r, a[0], number(x[q->pos++]));
    }
    if (q->pos == q->first) return CVM_HINT;
    int more = q->pos < q->count && !cmp(keys+x[q->first], keys+x[q->pos]);
    switch (op) {
    case SNOS_SQUASH_SKIP: return snos_assign(r, a[0], number(!more));
    case SNOS_SQUASH_CONTINUE: return snos_assign(r, a[0], number(more));
    case SNOS_SQUASH_DELTA:
        if (!more) return CVM_HINT;
        ++q->pos;
        return snos_assign(r, a[0], number(x[q->pos-1] - x[q->pos-2] - 1));
    case SNOS_SQUASH_ASSERT_EMPTY: return more ? CVM_ASSERT : CVM_OK;
    case SNOS_SQUASH_USED:
        return !more && same(v[0], number(q->pos-q->first)) ? CVM_OK : CVM_ASSERT;
    case SNOS_SQUASH_NEXT:
        if (more || q->pos == q->count) return CVM_HINT;
        q->first = q->pos;
        return put_felt(r, a[0], keys[x[q->first]]);
    case SNOS_SQUASH_DONE:
        if (q->pos != q->count) return CVM_ASSERT;
        *q = (Squash){0};
        return CVM_OK;
    default: return CVM_HINT;
    }
}

static CvmError span(SnosDispatch *d, SnosRun *r, const CvmAddr *a, const Felt *data, size_t n)
{
    CvmAddr base;
    if (n && !data) return CVM_OPERAND;
    CHECK(segment(d, n, &base));
    for (size_t i = 0; i < n; ++i)
        CHECK(put_felt(r, (CvmAddr){base.seg,i}, data[i]));
    CHECK(put_pointer(r, a[0], base));
    return snos_assign(r, a[1], number(n));
}

/* Ordered, transaction-local VM witness. Never search for a later
 * matching row. A mismatch must stop this execution at its first site. */
static CvmError witness_hint(SnosDispatch *d, SnosRun *r, SnosOp op,
                             const CvmValue *v, const CvmAddr *a)
{
    size_t i = d->progress.transactions;
    if (!d->started || !d->checked_tx || !d->capture.witnesses ||
        i >= d->capture.count) return CVM_HINT;
    const BfWitness *w = d->capture.witnesses+i;
    const BfReceipt *rc = &d->capture.transactions[i].receipt;
    if (w->ncalls != rc->ncalls || (w->ncalls && (!rc->calls || !w->calldata)) ||
        (w->naccesses && !w->accesses)) return CVM_OPERAND;
    if (op == SNOS_CHECK_CALL) {
        size_t k = d->calls;
        if (k >= w->ncalls) return CVM_HINT;
        const BfCall *c = rc->calls+k;
        if ((c->parent != BF_ROOT && c->parent >= k) || !same(v[0],number(k)) ||
            !matches(v[1],&c->caller) || !matches(v[2],&c->contract) ||
            !matches(v[3],&c->class_hash) || !matches(v[4],&c->selector)) return CVM_IDENTITY;
        ++d->calls;
        return CVM_OK;
    }
    if (op == SNOS_NEXT_ACCESS) {
        if (d->accesses >= w->naccesses) return CVM_HINT;
        const CvmAccess *x = w->accesses+d->accesses;
        if (x->call >= d->calls || x->kind > CVM_ACCESS_BLOCK_HASH ||
            !same(v[0],number(x->call)) || !same(v[1],number(x->kind)) ||
            !matches(v[2],&x->contract) || !matches(v[3],&x->key)) return CVM_IDENTITY;
        ++d->accesses;
        return put_felt(r,a[4],x->value);
    }
    if (op == SNOS_ACCESS_FLAGS) {
        if (!d->accesses) return CVM_HINT;
        const CvmAccess *x = w->accesses+(d->accesses-1);
        CHECK(snos_assign(r,a[0],number(x->undone)));
        return snos_assign(r,a[1],number(x->apply));
    }
    CvmWord k;
    CHECK(word(v[0],&k));
    if (k >= d->calls) return CVM_HINT;
    const BfCall *c = rc->calls+k;
    switch (op) {
    case SNOS_CALL_INPUT:
        return span(d,r,a+1,w->calldata[k].args,w->calldata[k].count);
    case SNOS_CALL_RESULT:
        return span(d,r,a+1,c->result,c->count);
    case SNOS_CALL_INFO:
        CHECK(snos_assign(r,a[1],number(c->phase)));
        CHECK(snos_assign(r,a[2],number(c->kind)));
        CHECK(snos_assign(r,a[3],number(c->delegate)));
        return snos_assign(r,a[4],number(c->failed));
    default: return CVM_HINT;
    }
}

static CvmError tx_hint(SnosDispatch *d, SnosRun *r, SnosOp op,
                        const CvmValue *v, const CvmAddr *a)
{
    size_t i = d->progress.transactions;
    if (i >= d->input.count) return CVM_HINT;
    const BfTx *tx = &d->input.inputs[i].tx;
    const BfReceipt *rc = &d->capture.transactions[i].receipt;
    if (op == SNOS_LOAD_NEXT_TX) {
        if (d->loaded || tx->version != 3 || tx->query) return CVM_HINT;
        const SnosExpected *want = d->input.expected+i;
        if ((rc->status != BF_INCLUDED && rc->status != BF_REVERTED) ||
            want->status != rc->status || cmp(&want->hash,&rc->hash) ||
            cmp(&want->fee,&rc->bill.fee)) return CVM_IDENTITY;
        const char *name;
        switch (tx->kind) {
        case BF_INVOKE: name = "INVOKE_FUNCTION"; break;
        case BF_DECLARE: name = "DECLARE"; break;
        case BF_DEPLOY_ACCOUNT: name = "DEPLOY_ACCOUNT"; break;
        default: return CVM_HINT;
        }
        Felt type = {{0}};
        size_t len = strlen(name);
        for (size_t j = 0; j < len; ++j)
            type.limb[j/8] |= (CvmWord)(unsigned char)name[len-1-j] << (8*(j%8));
        d->calls = d->accesses = 0;
        d->loaded = 1;
        return put_felt(r, a[0], type);
    }
    if (!d->loaded) return CVM_HINT;
    switch (op) {
    case SNOS_START_TX:
        if (d->started) return CVM_HINT;
        d->started = 1;
        return CVM_OK;
    case SNOS_CHECK_TX_HASH:
        if (!matches(v[0], &rc->hash)) return CVM_IDENTITY;
        d->checked_tx = 1;
        return CVM_OK;
    case SNOS_END_TX:
        if (!d->started || !d->checked_tx) return CVM_HINT;
        if (d->capture.witnesses) {
            const BfWitness *w = d->capture.witnesses+i;
            if (w->ncalls != rc->ncalls || d->calls != w->ncalls ||
                d->accesses != w->naccesses) return CVM_HINT;
        }
        d->started = d->loaded = d->checked_tx = 0;
        ++d->progress.transactions;
        return CVM_OK;
    case SNOS_TX_VERSION: return snos_assign(r, a[0], number(tx->version));
    case SNOS_NONCE: return put_felt(r, a[0], tx->nonce);
    case SNOS_CONTRACT: return put_felt(r, a[0], tx->sender);
    case SNOS_TX_CALLDATA:
        if (tx->kind != BF_INVOKE) return CVM_HINT;
        return span(d, r, a, tx->calldata, tx->calldata_len);
    case SNOS_SIGNATURE: return span(d, r, a, tx->signature, tx->signature_len);
    case SNOS_ACCOUNT_DEPLOYMENT:
        if (tx->kind == BF_DEPLOY_ACCOUNT) return CVM_HINT;
        return span(d, r, a, tx->account_deployment_data, tx->account_deployment_data_len);
    case SNOS_PROOF_FACTS:
        if (tx->kind != BF_INVOKE) return CVM_HINT;
        return span(d, r, a, tx->proof_facts, tx->proof_facts_len);
    case SNOS_IS_REVERTED:
        if (!d->started) return CVM_HINT;
        return snos_assign(r, a[0], number(rc->status == BF_REVERTED));
    case SNOS_FEE:
        if (!d->started) return CVM_HINT;
        return put_felt(r, a[0], rc->bill.fee);
    default: return CVM_HINT;
    }
}

static CvmError invoke(SnosDispatch *d, SnosRun *r, const SnosSite *site, CvmRegs regs)
{
    SnosOp op = site->kind;
    const char *spec = roles[op];
    CvmValue v[5];
    CvmAddr a[5], ap = {1, regs.ap}, p;
    for (size_t i = 0; spec[i]; ++i) {
        SnosRef f = site->refs[i];
        if (f.base == SNOS_INTEGER) v[i] = number((CvmWord)f.offset);
        else {
            CHECK(reference(r, regs, f, a+i));
            if (spec[i] == 'r') {
                v[i] = snos_read(r, a[i]);
                if (v[i].kind == CVM_EMPTY) return CVM_MISSING;
            }
        }
    }
    if ((op >= SNOS_DEFAULT_DICT_NEW && op <= SNOS_DICT_UPDATE_PTR) || op == SNOS_STATE_ENTRY)
        return dictionary(d, r, op, v, a, ap);
    if (op >= SNOS_SQUASH && op <= SNOS_SQUASH_DONE)
        return squash(d, r, op, v, a);
    if (op >= SNOS_CHECK_CALL && op <= SNOS_ACCESS_FLAGS)
        return witness_hint(d, r, op, v, a);
    if (op >= SNOS_LOAD_NEXT_TX && op <= SNOS_FEE)
        return tx_hint(d, r, op, v, a);
    Scope *s = d->scopes + d->progress.depth-1;
    const BfBlock *b = d->input.block;
    CvmWord n;
    switch (op) {
    case SNOS_ADD_SEGMENT:
        CHECK(segment(d, 0, &p));
        return put_pointer(r, ap, p);
    case SNOS_ENTER_SCOPE: return push(d, 0, 0);
    case SNOS_EXIT_SCOPE:
        if (d->progress.depth == 1 || s->initial || s->remaining ||
            d->squash.depth == d->progress.depth) return CVM_HINT;
        --d->progress.depth;
        return CVM_OK;
    case SNOS_ENTER_LOOP:
        CHECK(word(v[0], &n));
        return push(d, 1, n);
    case SNOS_CONTINUE_LOOP:
        if (!s->loop || !s->remaining) return CVM_HINT;
        return snos_assign(r, a[0], number(--s->remaining != 0));
    case SNOS_N_BLOCKS: return snos_assign(r, a[0], number(1));
    case SNOS_BLOCK_INFO:
        CHECK(segment(d, 3, &p));
        CHECK(put_pointer(r, a[0], p));
        CHECK(snos_assign(r, p, number(b->number)));
        ++p.off;
        CHECK(snos_assign(r, p, number(b->timestamp)));
        ++p.off;
        return put_felt(r, p, b->sequencer);
    case SNOS_CHAIN:
        CHECK(put_felt(r, a[0], b->chain_id));
        return put_felt(r, a[1], b->strk);
    case SNOS_OUTPUT_MODE:
        CHECK(snos_assign(r, a[0], number(0)));
        return snos_assign(r, a[1], number(1));
    case SNOS_OLD_HASH:
        if (!same(v[0], number(b->number-10))) return CVM_IDENTITY;
        return put_felt(r, a[1], *d->input.old_hash);
    case SNOS_CHECK_BLOCK_HASH:
        if (!matches(v[0], &d->hash)) return CVM_IDENTITY;
        d->checked_block = 1;
        return CVM_OK;
    case SNOS_N_TXS: return snos_assign(r, a[0], number(d->input.count));
    case SNOS_KEY_SMALL:
    case SNOS_CHECK_KEY:
    case SNOS_ADDRESS_SMALL: {
        if (v[0].kind != CVM_FELT) return CVM_OPERAND;
        Felt limit = {{op == SNOS_ADDRESS_SMALL ? 16 : 128}};
        int small = cmp(&v[0].as.f, &limit) < 0;
        if (op == SNOS_CHECK_KEY) return small ? CVM_ASSERT : CVM_OK;
        return snos_assign(r, a[1], number(small));
    }
    case SNOS_INITIALIZE_STATE_CHANGES:
        if (s->initial || d->state_id || d->squash.count || d->loaded || d->progress.transactions)
            return CVM_HINT;
        CHECK(initial_state(d, r));
        s->initial = d->state_id;
        return CVM_OK;
    case SNOS_INITIALIZE_CLASS_HASHES:
        if (s->initial || d->phase != STATE_OPEN || d->loaded || d->progress.transactions)
            return CVM_HINT;
        s->initial = d->class_id;
        d->phase = CLASS_PENDING;
        return CVM_OK;
    case SNOS_ALIAS_COUNTER: {
        if (d->counter) return put_felt(r, a[0], *d->counter);
        if (d->capture.nos > d->map.read_limit) return CVM_LIMIT;
        const Felt aliases = {{2}}, zero = {{0}};
        const Felt *counter = NULL;
        for (size_t i = 0; i < d->capture.nos; ++i) {
            const SnosRead *read = d->capture.os_reads+i;
            if (read->space == BF_STORAGE && !cmp(&read->address, &aliases) && !cmp(&read->key, &zero)) {
                if (counter) return CVM_IDENTITY;
                counter = &read->value;
            }
        }
        d->counter = counter;
        return counter ? put_felt(r, a[0], *counter) : CVM_MISSING;
    }
    default: return CVM_HINT;
    }
}

static CvmError seed(void *ctx, SnosRun *r, CvmRegs regs)
{
    SnosDispatch *d = ctx;
    if (!d || !r || !d->bound || d->running || regs.pc.seg ||
        regs.pc.off != d->map.plan.main_pc || regs.ap != 13 || regs.fp != 13)
        return CVM_HINT;
    CHECK(snos_index_hints(r, d->start, d->map.plan.words));
    d->running = 1;
    return CVM_OK;
}

static CvmError step(void *ctx, SnosRun *r, CvmRegs regs)
{
    SnosDispatch *d = ctx;
    if (!d || !r || !d->running) return CVM_HINT;
    if (regs.pc.seg || regs.pc.off >= d->map.plan.words) {
        d->running = 0;
        return CVM_HINT;
    }
    uint32_t begin = d->start[regs.pc.off], end = d->start[regs.pc.off+1];
    for (uint32_t i = begin; i != end; ++i) {
        d->progress.site = i;
        CvmError error = CVM_LIMIT;
        if (d->progress.executed < d->map.hint_limit) {
            ++d->progress.executed;
            error = invoke(d, r, d->sites+i, regs);
        }
        if (error) {
            d->running = 0;
            return error;
        }
    }
    return CVM_OK;
}

static const char *prepare(void *ctx, const SnosInput *s, const SnosDecoded *decoded,
                           const SnosCapture *c, SnosPlan *plan, SnosHints *h)
{
    SnosDispatch *d = ctx;
    if (!d) return "missing hint dispatcher";
    d->bound = d->running = 0;
    reset_tables(d);
    if (!s || !decoded || !c || !plan || !h) return "missing hint inputs";
    const SnosHostRequest *q = &decoded->request;
    if (!q->block || !q->version || strcmp(q->version,"0.14.4") ||
        s->height < 10 || q->block->number != s->height ||
        !q->old_hash || cmp(q->old_hash,&s->historical_hash) ||
        q->count != s->count || q->count != c->count ||
        (q->count && (!c->transactions || !q->inputs || !q->expected)) ||
        (c->nos && !c->os_reads) || (c->nwrites && !c->writes)) return "mismatched hint inputs";
    d->input = *q;
    d->capture = *c;
    d->hash = s->block_hash;
    d->progress = (SnosProgress){.depth=1, .site=SIZE_MAX};
    d->scopes[0] = (Scope){0};
    d->squash = (Squash){0};
    d->counter = NULL;
    d->state_id = d->class_id = 0;
    d->phase = STATE_UNOPENED;
    d->ids = d->started = d->loaded = d->checked_tx = d->checked_block = 0;
    d->bound = 1;
    *plan = d->map.plan;
    *h = (SnosHints){d, seed, step};
    return NULL;
}

static const char *finish(void *ctx, const SnosRun *r)
{
    SnosDispatch *d = ctx;
    if (!d || !r || !d->running) return "no active dispatch";
    d->bound = d->running = 0;
    if (!d->checked_block) return "block hash was not checked";
    if (d->progress.depth != 1 || d->squash.count) return "unfinished scope or squash";
    if (d->scopes[0].initial || (d->state_id && d->phase != CLASS_OPEN)) return "unfinished state dictionaries";
    if (d->loaded || d->progress.transactions != d->input.count)
        return "unfinished transaction sequence";
    if (FIRST_SEGMENT + d->progress.segments != d->map.plan.segments)
        return "unused reserved segments";
    return NULL;
}

SnosProvider snos_dispatch_provider(SnosDispatch *d)
{
    return (SnosProvider){d, prepare, finish};
}
