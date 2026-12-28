/* Typed subset of the Cairo 0 and Starknet OS hint processors. No Python
 * execution, source-string heuristics, per-step parsing or heap growth. */
#include "dispatch.h"
#include "contract_internal.h"
#include "registry_internal.h"
#include "snapshot_internal.h"
#include "../src/internal.h"
#include "../src/worker.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { CvmError code_ = (expr); if (code_) return code_; } while (0)
enum { FIRST_SEGMENT = 16, DICT_STRIDE = 3 };
typedef struct {
    size_t initial;
    CvmWord remaining;
    int loop;
    const Felt *revert_address;
    size_t revert_tx;
} Scope;
typedef struct { size_t id, cursor; CvmValue fallback; } Tracker;
typedef struct { uint32_t id, next; Felt key; CvmValue value; } Entry;
typedef struct { size_t count, first, pos, depth; } Squash;

/* Each cursor starts at a verified root. While traversing a compressed
 * edge keep its original hash and the number of bits already consumed. */
enum { TREE_HEIGHT = 251 };
typedef struct { Felt hash; unsigned skip; } Cursor;
typedef struct {
    Cursor side[2];
    CvmAddr rows;
    size_t scope;
    uint32_t count, left, visited;
    unsigned height, descent, decoded;
} Branch;
typedef struct {
    const SnosPending *pending;
    const SnosParent *parent[2];
    const SnosClassIndex *classes;
    Felt block_hash, contracts[2], class_root;
    uint32_t height;
} Binding;
typedef struct {
    Binding binding;
    SnosOp kind;
    const SnosAccount *account[2];
    unsigned optimized, depth, side, remaining;
    Branch root, branch[];
} Traversal;

typedef struct { const CvmClass *image; long segment; } Loaded;
typedef struct {
    const SnosRegistry *registry;
    const SnosIndex *reader;
    Loaded loaded[SNOS_MAX_KEYS];
    size_t count, steps;
    CvmAddr costs, target;
    CvmRegs caller;
    const CvmClass *active;
    const CvmEntry *entry;
    int returned;
} Contracts;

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
    uint32_t *storage;
    size_t storage_mask, changed;
    int history_written;
    enum { STATE_UNOPENED, STATE_OPEN, CLASS_PENDING, CLASS_OPEN } phase;
    Squash squash;
    SnosProgress progress;
    SnosHostRequest input;
    SnosCapture capture;
    Felt hash;
    size_t ids, calls, accesses;
    CvmAddr syscall;
    size_t syscall_call, child, events, messages, packets, opened;
    int strict_syscalls;
    Traversal *tree;
    Contracts *contracts;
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
    [SNOS_CALL_INFO] = "rwwww", [SNOS_NEXT_ACCESS] = "rrrrw", [SNOS_ACCESS_FLAGS] = "ww",
    [SNOS_LOAD_COMMON_TX_FIELDS] = "wwwwww", [SNOS_PREPARE_CONSTRUCTOR] = "wwww",
    [SNOS_DECLARE_TX_FIELDS] = "wwwww", [SNOS_INITIAL_GE_REQUIRED_GAS] = "rrw",
    [SNOS_GAS_LT_INITIAL_BUDGET] = "rw", [SNOS_BLOCK_HASH_IN_BUFFER] = "rrw",
    [SNOS_DUMMY_OUTPUTS] = "w", [SNOS_WRITE_OLD_BLOCK] = "rr",
    [SNOS_CACHE_STORAGE_READ] = "rrr", [SNOS_WRITE_STORAGE] = "rrrrww",
    [SNOS_PREPARE_REVERT] = "rrw", [SNOS_READ_REVERT] = "rw",
    [SNOS_WRITE_REVERT] = "rr", [SNOS_READ_ALIAS] = "rw", [SNOS_WRITE_ALIAS] = "rr",
    [SNOS_INITIALIZE_ALIAS_COUNTER] = "", [SNOS_UPDATE_ALIAS_COUNTER] = "r",
    [SNOS_SET_SYSCALL_PTR] = "rr", [SNOS_STORAGE_SYSCALL] = "r",
    [SNOS_CHECK_SYSCALL_END] = "r", [SNOS_REMAINING_GAS_GT_MAX] = "rrw",
    [SNOS_FILL_RC96] = "r", [SNOS_STATE_ROOTS] = "ww", [SNOS_CLASS_ROOTS] = "ww",
    [SNOS_STORAGE_ROOTS] = "rww", [SNOS_READ_OPTIMIZED] = "w",
    [SNOS_BUILD_DESCENT_MAP] = "rrrrr", [SNOS_ENTER_NODE] = "",
    [SNOS_BINARY_OR_LEAF] = "rrw", [SNOS_LOAD_EDGE] = "rrw",
    [SNOS_LOAD_BOTTOM] = "rr", [SNOS_PREPARE_BINARY] = "rrw",
    [SNOS_DECODE_NODE] = "w", [SNOS_SET_BIT] = "rrw", [SNOS_CASE_RIGHT_XOR] = "rw",
    [SNOS_CASE_NOT_LEFT] = "w", [SNOS_ASSERT_RIGHT] = "",
    [SNOS_ENTER_LEFT] = "", [SNOS_ENTER_RIGHT] = "", [SNOS_ENTER_NEW_NODE] = "w",
    [SNOS_ENTER_BIT_0] = "r", [SNOS_ENTER_BIT_1] = "r", [SNOS_DESCEND] = "rrw",
    [SNOS_SPLIT_DESCEND] = "ww", [SNOS_ENTER_DESCEND] = "rr",
    [SNOS_SYSTEM_CALL] = "r",
    [SNOS_LOAD_CALL_CODE] = "rrw", [SNOS_FINISH_CALL_CODE] = ""
};

static int valid_site(const SnosSite *s)
{
    if ((unsigned)s->kind >= SNOS_OP_END || !roles[s->kind]) return 0;
    const char *spec = roles[s->kind];
    size_t n = strlen(spec);
    if (n > SNOS_MAX_REFS) return 0;
    for (size_t i = 0; i < SNOS_MAX_REFS; ++i) {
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
    free(d->storage);
    free(d->tree);
    free(d->contracts);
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
    int storage = 0, tree = 0, contracts = 0, strict = 0;
    for (size_t i = 0; i < m->count; ++i) {
        if (m->sites[i].pc >= m->plan.words ||
            (i && m->sites[i-1].pc > m->sites[i].pc) || !valid_site(m->sites+i))
            return CVM_HINT;
        if (m->sites[i].kind >= SNOS_WRITE_OLD_BLOCK &&
            m->sites[i].kind <= SNOS_UPDATE_ALIAS_COUNTER) storage = 1;
        SnosOp op = m->sites[i].kind;
        if (op >= SNOS_STATE_ROOTS && op <= SNOS_ENTER_DESCEND) tree = 1;
        if (op == SNOS_SYSTEM_CALL) strict = 1;
        if (op == SNOS_LOAD_CALL_CODE) {
            if (i+1 == m->count || m->sites[i+1].pc != m->sites[i].pc+1 ||
                m->sites[i+1].kind != SNOS_FINISH_CALL_CODE) return CVM_HINT;
            tree = contracts = strict = 1;
        }
        if (op == SNOS_FINISH_CALL_CODE && (!i || m->sites[i-1].kind != SNOS_LOAD_CALL_CODE))
            return CVM_HINT;
    }
    SnosDispatch *d = calloc(1, sizeof *d);
    if (!d) return CVM_LIMIT;
    d->map = *m;
    d->strict_syscalls = strict;
    if (contracts) d->contracts = calloc(1,sizeof *d->contracts);
    if (tree) {
        size_t depth = m->scope_limit < TREE_HEIGHT+1 ? m->scope_limit : TREE_HEIGHT+1;
        d->tree = calloc(1,sizeof *d->tree + depth*sizeof(Branch));
    }
    d->sites = malloc(m->count * sizeof *d->sites);
    d->start = malloc((m->plan.words+1)*sizeof *d->start);
    d->scopes = calloc(m->scope_limit, sizeof *d->scopes);
    d->trackers = calloc(m->plan.segments, sizeof *d->trackers);
    size_t n = 1;
    while (n < 2*m->key_limit) n *= 2;
    d->mask = n-1;
    d->slots = calloc(n, sizeof *d->slots);
    if (storage) {
        n = 1;
        while (n < 2*m->read_limit) n *= 2;
        d->storage = malloc(n*sizeof *d->storage);
    }
    /* Each id owns one segment or a pending initial_dict. The class
     * dictionary has one extra reservation until InitializeClassHashes. */
    d->heads = malloc((m->plan.segments+m->scope_limit+2)*sizeof *d->heads);
    if (m->key_limit) d->entries = malloc(m->key_limit*sizeof *d->entries);
    size_t rows = m->squash_limit > m->read_limit ? m->squash_limit : m->read_limit;
    if (rows) d->order = malloc(rows*sizeof *d->order);
    if (m->squash_limit) d->keys = malloc(m->squash_limit*sizeof *d->keys);
    if ((contracts && !d->contracts) || !d->sites || !d->start || !d->scopes || !d->trackers || !d->slots || !d->heads ||
        (m->key_limit && !d->entries) || (rows && !d->order) ||
        (m->squash_limit && !d->keys) || (storage && !d->storage) || (tree && !d->tree)) {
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

static int identities_match(const SnosPending *p)
{
    if (p->input.height == UINT32_MAX) return 0;
    const SnosInput child = {.parent_hash=p->input.block_hash,.old_root=p->input.new_root,
                             .height=p->input.height+1};
    return snos_parent_matches(p->before,&p->input) && snos_parent_matches(p->after,&child);
}

CvmError snos_dispatch_bind_pending(SnosDispatch *d, const SnosPending *p)
{
    if (!d || !d->tree) return CVM_OPERAND;
    d->bound = d->running = 0;
    memset(d->tree,0,sizeof *d->tree);
    if (d->contracts) memset(d->contracts,0,sizeof *d->contracts);
    if (!p || !p->before || !p->after || (p->input.count && !p->classes))
        return CVM_OPERAND;
    Binding b = {.pending=p,.parent={p->before,p->after},.classes=p->classes,
                 .height=p->input.height,.block_hash=p->input.block_hash};
    Felt after;
    if (!identities_match(p) || p->before == p->after ||
        !snos_parent_roots(p->before,b.contracts,&b.class_root) ||
        !snos_parent_roots(p->after,b.contracts+1,&after) || cmp(&b.class_root,&after) ||
        (b.classes && cmp(snos_class_root(b.classes),&b.class_root))) return CVM_IDENTITY;
    d->tree->binding = b;
    return CVM_OK;
}

CvmError snos_dispatch_bind_contracts(SnosDispatch *d, const SnosPending *p,
                                       const SnosRegistry *registry)
{
    CHECK(snos_dispatch_bind_pending(d,p));
    if (!d->contracts || !p->classes || p->classes != snos_registry_opening(registry)) {
        d->tree->binding.pending = NULL;
        return CVM_IDENTITY;
    }
    d->contracts->registry = registry;
    return CVM_OK;
}

CvmError snos_dispatch_bind_index(SnosDispatch *d, const SnosIndex *reader)
{
    CHECK(snos_dispatch_bind_pending(d,snos_index_pending(reader)));
    if (d->contracts) d->contracts->reader = reader;
    return CVM_OK;
}

static int consume_binding(Traversal *t, const SnosInput *s, const SnosDecoded *decoded,
                           const SnosCapture *capture)
{
    Binding *b = &t->binding;
    const SnosPending *p = b->pending;
    b->pending = NULL;
    /* A pending view can be reused at the same address for the next
     * block. Check the block identity as well as the exact job. */
    return p && s == &p->input && decoded == &p->job.decoded && capture == &p->job.capture &&
           s->height == b->height && !cmp(&s->block_hash,&b->block_hash) &&
           b->parent[0] == p->before && b->parent[1] == p->after && b->classes == p->classes &&
           identities_match(p);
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

static uint64_t hash_key(uint64_t h, const Felt *key)
{
    for (size_t i = 0; i < 4; ++i) {
        h = (h ^ key->limb[i]) * UINT64_C(0x9e3779b97f4a7c15);
        h ^= h >> 31;
    }
    return h;
}

/* A slot stores index + 1. Compare every key limb before accepting a hit. */
static size_t slot_for(const SnosDispatch *d, size_t id, const Felt *key)
{
    size_t slot = hash_key(id,key) & d->mask;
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

/* State entry hints read the tracker without appending a DictAccess.
 * Entry addresses stay stable for the duration of this invocation. */
static CvmError state_entry(SnosDispatch *d, SnosRun *r, const CvmValue *v,
                            CvmAddr dst, const Felt **address)
{
    if (v[0].kind != CVM_PTR || v[1].kind != CVM_FELT) return CVM_OPERAND;
    CvmAddr p = v[0].as.p;
    if ((size_t)p.seg >= d->map.plan.segments) return CVM_ADDRESS;
    const Tracker *t = d->trackers+p.seg;
    if (!t->id || t->id != d->state_id || p.off != t->cursor) return CVM_HINT;
    const Entry *e = lookup(d,t->id,&v[1].as.f,NULL);
    if (!e) return CVM_MISSING;
    if (e->value.kind != CVM_PTR) return CVM_OPERAND;
    CHECK(snos_assign(r,dst,e->value));
    if (address) *address = &e->key;
    return CVM_OK;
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

/* Unchanged slots borrow the captured row, without copying 3 felts.
 * On the first write switch the bucket to dictionary zero, keyed by
 * that same row index. Both indices are < 2^31 by construction. */
#define DIRTY (UINT32_C(1) << 31)
typedef struct {
    uint32_t *bucket;
    const SnosRead *parent;
    const Felt *current;
} StorageSlot;

static size_t storage_hash(const SnosDispatch *d, const Felt *address, const Felt *key)
{
    return hash_key(hash_key(0,address),key) & d->storage_mask;
}

static CvmError storage_get(const SnosDispatch *d, const Felt *address, const Felt *key,
                            StorageSlot *out)
{
    if (address->limb[3] >> 59 || key->limb[3] >> 59) return CVM_OPERAND;
    size_t j = storage_hash(d,address,key);
    while (d->storage[j]) {
        uint32_t tag = d->storage[j];
        const Entry *e = tag & DIRTY ? d->entries + ((tag & ~DIRTY)-1) : NULL;
        const SnosRead *row = d->capture.os_reads + (e ? e->key.limb[0] : tag-1);
        if (!cmp(&row->key,key) && !cmp(&row->address,address)) {
            *out = (StorageSlot){d->storage+j,row,e ? &e->value.as.f : &row->value};
            return CVM_OK;
        }
        j = (j+1) & d->storage_mask;
    }
    return CVM_MISSING;
}

static CvmError storage_put(SnosDispatch *d, StorageSlot slot, Felt value)
{
    if (!cmp(slot.current,&value)) return CVM_OK;
    uint32_t tag = *slot.bucket;
    Entry *e;
    if (tag & DIRTY) e = d->entries + ((tag & ~DIRTY)-1);
    else {
        Felt index = {{tag-1}};
        CvmValue initial = {.kind=CVM_FELT,.as.f=slot.parent->value};
        e = lookup(d,0,&index,&initial);
        if (!e) return CVM_LIMIT;
        *slot.bucket = DIRTY | (uint32_t)(e-d->entries+1);
    }
    if (!cmp(slot.current,&slot.parent->value)) ++d->changed;
    if (!cmp(&value,&slot.parent->value)) --d->changed;
    e->value.as.f = value;
    return CVM_OK;
}

/* check_writes already established uniqueness and matched parent values.
 * Count net changes too so an extra write cannot disappear at finish. */
static int storage_complete(const SnosDispatch *d)
{
    if (!d->history_written) return 0;
    size_t expected = 0;
    for (size_t i = 0; i < d->capture.nwrites; ++i) {
        const SnosWrite *w = d->capture.writes+i;
        if (w->space != BF_STORAGE) continue;
        StorageSlot slot;
        if (storage_get(d,&w->address,&w->key,&slot) || cmp(slot.current,&w->after))
            return 0;
        ++expected;
    }
    return expected == d->changed;
}

static CvmError initial_state(SnosDispatch *d, SnosRun *r)
{
    const SnosRead *rows = d->capture.os_reads;
    const Felt aliases = {{2}}, zero = {{0}};
    uint32_t *order = d->order;
    size_t n = d->capture.nos;
    if (!n) return CVM_MISSING;
    if (n > d->map.read_limit) return CVM_LIMIT;
    if (d->storage) {
        size_t slots = 1;
        while (slots < 2*n) slots *= 2;
        d->storage_mask = slots-1;
        memset(d->storage,0,slots*sizeof *d->storage);
        d->heads[0] = 0;
    }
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
            else {
                if (!cmp(address, &aliases) && !cmp(&v->key, &zero)) d->counter = &v->value;
                if (d->storage) {
                    size_t j = storage_hash(d,address,&v->key);
                    while (d->storage[j]) j = (j+1) & d->storage_mask;
                    d->storage[j] = (uint32_t)(v-rows+1);
                }
            }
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

/* Cairo checks selector, reserved field and gas, writes the storage access
 * log and updates the dict. Both storage ABIs lower to these same fields. */
static CvmError storage_hint(SnosDispatch *d, SnosRun *r, SnosOp op,
                             const CvmValue *v, const CvmAddr *a)
{
    if (d->phase != CLASS_OPEN) return CVM_HINT;
    const Felt history = {{1}}, aliases = {{2}}, zero = {{0}}, first = {{128}};
    StorageSlot slot;
    if (op == SNOS_WRITE_OLD_BLOCK) {
        if (d->history_written || d->loaded || d->progress.transactions) return CVM_HINT;
        if (!same(v[0],number(d->input.block->number-10)) ||
            !matches(v[1],d->input.old_hash)) return CVM_IDENTITY;
        CHECK(storage_get(d,&history,&v[0].as.f,&slot));
        if (cmp(slot.current,&zero)) return CVM_IDENTITY;
        CHECK(storage_put(d,slot,v[1].as.f));
        d->history_written = 1;
        return CVM_OK;
    }
    if (op == SNOS_ALIAS_COUNTER || op >= SNOS_READ_ALIAS) {
        if (d->loaded || d->progress.transactions != d->input.count) return CVM_HINT;
        if (op == SNOS_READ_ALIAS || op == SNOS_WRITE_ALIAS) {
            if (v[0].kind != CVM_FELT || cmp(&v[0].as.f,&first) < 0) return CVM_OPERAND;
            CHECK(storage_get(d,&aliases,&v[0].as.f,&slot));
            if (op == SNOS_READ_ALIAS) return put_felt(r,a[1],*slot.current);
            if (v[1].kind != CVM_FELT || cmp(&v[1].as.f,&first) < 0 ||
                cmp(slot.current,&zero)) return CVM_ASSERT;
            return storage_put(d,slot,v[1].as.f);
        }
        CHECK(storage_get(d,&aliases,&zero,&slot));
        if (op == SNOS_ALIAS_COUNTER) return put_felt(r,a[0],*slot.current);
        if (op == SNOS_INITIALIZE_ALIAS_COUNTER) {
            if (cmp(slot.current,&zero)) return CVM_ASSERT;
            return storage_put(d,slot,first);
        }
        if (v[0].kind != CVM_FELT || cmp(&v[0].as.f,&first) < 0 ||
            cmp(&v[0].as.f,slot.current) < 0) return CVM_ASSERT;
        return storage_put(d,slot,v[0].as.f);
    }
    if (!d->started || !d->checked_tx) return CVM_HINT;
    Scope *s = d->scopes + d->progress.depth-1;
    switch (op) {
    case SNOS_CACHE_STORAGE_READ:
        if (v[0].kind != CVM_FELT || v[1].kind != CVM_FELT) return CVM_OPERAND;
        CHECK(storage_get(d,&v[0].as.f,&v[1].as.f,&slot));
        return matches(v[2],slot.current) ? CVM_OK : CVM_IDENTITY;
    case SNOS_WRITE_STORAGE: {
        if (v[1].kind != CVM_FELT || v[2].kind != CVM_FELT || v[3].kind != CVM_FELT)
            return CVM_OPERAND;
        CHECK(storage_get(d,&v[1].as.f,&v[2].as.f,&slot));
        CHECK(put_felt(r,a[4],*slot.current));
        CHECK(state_entry(d,r,v,a[5],NULL));
        return storage_put(d,slot,v[3].as.f);
    }
    case SNOS_PREPARE_REVERT:
        CHECK(state_entry(d,r,v,a[2],&s->revert_address));
        s->revert_tx = d->progress.transactions;
        return CVM_OK;
    case SNOS_READ_REVERT:
    case SNOS_WRITE_REVERT:
        if (!s->revert_address || s->revert_tx != d->progress.transactions) return CVM_HINT;
        if (v[0].kind != CVM_FELT) return CVM_OPERAND;
        CHECK(storage_get(d,s->revert_address,&v[0].as.f,&slot));
        if (op == SNOS_READ_REVERT) return put_felt(r,a[1],*slot.current);
        if (v[1].kind != CVM_FELT) return CVM_OPERAND;
        return storage_put(d,slot,v[1].as.f);
    default: return CVM_HINT;
    }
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

static Felt short_string(const char *name);

/* Cairo 1 requests are in VM memory. Spans are checked even on the
 * out-of-gas path. Never allocate a host array proportional to a request. */
typedef struct { CvmAddr first; size_t count; } Words;

static CvmValue take_cell(SnosRun *r, CvmAddr *p)
{
    CvmValue v = snos_read(r,*p);
    ++p->off;
    return v;
}

static CvmError take_words(SnosDispatch *d, SnosRun *r, CvmAddr *p, Words *out)
{
    CvmValue a = take_cell(r,p);
    CvmValue b = take_cell(r,p);
    *out = (Words){0};
    if (a.kind == CVM_FELT && same(a,b)) return CVM_OK;
    if (a.kind != CVM_PTR || b.kind != CVM_PTR ||
        a.as.p.seg != b.as.p.seg || a.as.p.seg < 0 ||
        (size_t)a.as.p.seg >= FIRST_SEGMENT+d->progress.segments ||
        a.as.p.off > b.as.p.off || b.as.p.off > d->map.plan.capacity[a.as.p.seg])
        return CVM_ADDRESS;
    out->first = a.as.p;
    out->count = b.as.p.off-a.as.p.off;
    for (CvmAddr i = out->first; i.off < b.as.p.off; ++i.off)
        if (snos_read(r,i).kind != CVM_FELT) return CVM_OPERAND;
    return CVM_OK;
}

static int equal_words(SnosRun *r, Words view, const Felt *data, size_t count)
{
    if (view.count != count || (count && !data)) return 0;
    for (size_t i = 0; i < count; ++i)
        if (!matches(take_cell(r,&view.first),data+i)) return 0;
    return 1;
}

static CvmError response(SnosDispatch *d, SnosRun *r, CvmAddr p, CvmWord gas,
                         int failed, const Felt *value)
{
    CHECK(snos_assign(r,p,number(gas)));
    ++p.off;
    CHECK(snos_assign(r,p,number(failed)));
    ++p.off;
    if (value) {
        CHECK(put_felt(r,p,*value));
        ++p.off;
    }
    d->syscall = p;
    return CVM_OK;
}

static CvmError response_span(SnosDispatch *d, SnosRun *r, CvmAddr p, CvmWord gas,
                              const Felt *data, size_t n, const char *error)
{
    CvmAddr at;
    if ((n && !data) || n == SIZE_MAX) return CVM_OPERAND;
    CHECK(segment(d,n+!!error,&at));
    CHECK(response(d,r,p,gas,!!error,NULL));
    CHECK(put_pointer(r,d->syscall,at));
    ++d->syscall.off;
    for (size_t i = 0; i < n; ++i, ++at.off) CHECK(put_felt(r,at,data[i]));
    if (error) {
        CHECK(put_felt(r,at,short_string(error)));
        ++at.off;
    }
    CHECK(put_pointer(r,d->syscall,at));
    ++d->syscall.off;
    return CVM_OK;
}

/* Calls are in preorder. There is no searching ahead for a child with
 * matching arguments. Skip only the previous child's descendants. */
static size_t next_child(const SnosDispatch *d, const BfReceipt *rc)
{
    for (size_t i = d->child; i < rc->ncalls; ++i) {
        size_t parent = rc->calls[i].parent;
        if (parent == BF_ROOT || parent < d->syscall_call) break;
        if (parent == d->syscall_call) return i;
    }
    return BF_ROOT;
}

static CvmError child_response(SnosDispatch *d, SnosRun *r, const BfReceipt *rc,
                               const BfWitness *w, CvmAddr p, CvmWord gas, int library,
                               const Felt *target, const Felt *selector, Words args)
{
    static const Felt execute = {{ /* sn_keccak("__execute__") */
        0x5e85627ee876e5adUL,0xb056fef9bb7357acUL,0x0f4031e42be28da9UL,0x015d40a3d6ca2ac3UL}};
    const BfCall *parent = rc->calls+d->syscall_call;
    if (!library && parent->phase == BF_VALIDATE && cmp(target,&parent->contract))
        return CVM_HINT;
    if (!library && !cmp(selector,&execute))
        return response_span(d,r,p,gas,NULL,0,"Invalid argument");
    size_t k = next_child(d,rc);
    if (k == BF_ROOT) return CVM_MISSING;
    const BfCall *c = rc->calls+k;
    if (c->phase != parent->phase || c->kind != CVM_EXTERNAL || c->delegate != library ||
        cmp(&c->caller,library ? &parent->caller : &parent->contract) ||
        cmp(&c->contract,library ? &parent->contract : target) ||
        (library && cmp(&c->class_hash,target)) || cmp(&c->selector,selector) ||
        !equal_words(r,args,w->calldata[k].args,w->calldata[k].count) ||
        (c->sierra ? (!parent->sierra || gas != c->gas || c->gas_left > gas)
                   : c->gas_left != c->gas)) return CVM_IDENTITY;
    d->child = k+1;
    return response_span(d,r,p,c->sierra ? c->gas_left : gas,c->result,c->count,
                         c->failed ? "ENTRYPOINT_FAILED" : NULL);
}

/* No state mutation here. The OS later applies the actual updates via
 * storage_hint. The VM witness is consumed once in execution order. */
static CvmError system_call(SnosDispatch *d, SnosRun *r, const BfWitness *w,
                            const BfReceipt *rc, int storage_only)
{
    static const struct { const char *name; BfSyscall kind; } supported[] = {
        {"StorageRead",BF_SYS_STORAGE_READ}, {"StorageWrite",BF_SYS_STORAGE_WRITE},
        {"GetBlockHash",BF_SYS_GET_BLOCK_HASH}, {"GetClassHashAt",BF_SYS_GET_CLASS_HASH_AT},
        {"EmitEvent",BF_SYS_EMIT_EVENT}, {"SendMessageToL1",BF_SYS_SEND_MESSAGE_TO_L1},
        {"CallContract",BF_SYS_CALL_CONTRACT}, {"LibraryCall",BF_SYS_LIBRARY_CALL}
    };
    const BfCall *call = rc->calls+d->syscall_call;
    CvmAddr p = d->syscall;
    CvmValue selector = take_cell(r,&p);
    BfSyscall kind = BF_SYS_COUNT;
    for (size_t i = 0; i < sizeof supported/sizeof *supported; ++i) {
        Felt name = short_string(supported[i].name);
        if (matches(selector,&name)) { kind = supported[i].kind; break; }
    }
    int writing = kind == BF_SYS_STORAGE_WRITE;
    if (kind == BF_SYS_COUNT || (storage_only && !writing && kind != BF_SYS_STORAGE_READ))
        return CVM_HINT;
    CvmWord gas, debit, height = 0;
    CHECK(word(take_cell(r,&p),&gas));
    if (gas > call->gas) return CVM_HINT;
    Words a = {0}, b = {0};
    CvmValue x = {0}, y = {0};
    if (kind == BF_SYS_EMIT_EVENT) {
        CHECK(take_words(d,r,&p,&a));
        CHECK(take_words(d,r,&p,&b));
    } else {
        if ((writing || kind == BF_SYS_STORAGE_READ) && !same(take_cell(r,&p),number(0)))
            return CVM_OPERAND;
        x = take_cell(r,&p);
        if (x.kind != CVM_FELT) return CVM_OPERAND;
        if (kind == BF_SYS_GET_BLOCK_HASH) {
            CHECK(word(x,&height));
        } else if (kind != BF_SYS_LIBRARY_CALL && kind != BF_SYS_SEND_MESSAGE_TO_L1 &&
                   x.as.f.limb[3] >> 59) return CVM_OPERAND;
        if (writing || kind == BF_SYS_CALL_CONTRACT || kind == BF_SYS_LIBRARY_CALL) {
            y = take_cell(r,&p);
            if (y.kind != CVM_FELT) return CVM_OPERAND;
        }
        if (kind == BF_SYS_SEND_MESSAGE_TO_L1 || kind == BF_SYS_CALL_CONTRACT ||
            kind == BF_SYS_LIBRARY_CALL) CHECK(take_words(d,r,&p,&a));
    }
    size_t items = kind == BF_SYS_SEND_MESSAGE_TO_L1 ? a.count : 0;
    if (bf_fee_syscall_at(bf_schedule(d->input.version),NULL,kind,items,&debit) != BF_FEE_OK)
        return CVM_LIMIT;
    ++d->packets;
    if (gas < debit) return response_span(d,r,p,gas,NULL,0,"Out of gas");
    gas -= debit;
    switch (kind) {
    case BF_SYS_CALL_CONTRACT: case BF_SYS_LIBRARY_CALL:
        return child_response(d,r,rc,w,p,gas,kind == BF_SYS_LIBRARY_CALL,&x.as.f,&y.as.f,a);
    case BF_SYS_EMIT_EVENT: {
        if (d->events >= rc->nevents || !rc->events) return CVM_MISSING;
        const BfEvent *e = rc->events+d->events;
        if (e->call != d->syscall_call || cmp(&e->contract,&call->contract) ||
            !equal_words(r,a,e->keys,e->nkeys) || !equal_words(r,b,e->data,e->ndata))
            return CVM_IDENTITY;
        ++d->events;
        return response(d,r,p,gas,0,NULL);
    }
    case BF_SYS_SEND_MESSAGE_TO_L1: {
        if (x.as.f.limb[3] || x.as.f.limb[2] >> 32) return CVM_OPERAND;
        if (d->messages >= rc->nmessages || !rc->messages) return CVM_MISSING;
        const BfMessage *m = rc->messages+d->messages;
        if (m->call != d->syscall_call || cmp(&m->from,&call->contract) ||
            !matches(x,&m->to) || !equal_words(r,a,m->payload,m->count)) return CVM_IDENTITY;
        ++d->messages;
        return response(d,r,p,gas,0,NULL);
    }
    default: break;
    }
    const Felt zero = {{0}};
    const Felt *contract = &call->contract, *key = &x.as.f, *expected = NULL;
    CvmWord access = writing ? CVM_ACCESS_WRITE : CVM_ACCESS_READ;
    if (kind == BF_SYS_GET_CLASS_HASH_AT) {
        if (call->phase == BF_VALIDATE) return CVM_HINT;
        access = CVM_ACCESS_CLASS_HASH;
        contract = &x.as.f;
        key = &zero;
    } else if (kind == BF_SYS_GET_BLOCK_HASH) {
        CvmWord last = d->input.block->number-10;
        if (height > last) {
            if (call->phase == BF_VALIDATE) return CVM_HINT;
            return response_span(d,r,p,gas,NULL,0,"Block number out of range");
        }
        access = CVM_ACCESS_BLOCK_HASH;
        contract = &zero;
        if (height == last) expected = d->input.old_hash;
    }
    if (d->accesses >= w->naccesses) return CVM_MISSING;
    const CvmAccess *row = w->accesses+d->accesses;
    if (row->call != d->syscall_call || row->kind != access ||
        cmp(contract,&row->contract) || cmp(key,&row->key) ||
        (writing && !matches(y,&row->value)) || (expected && cmp(expected,&row->value)))
        return CVM_IDENTITY;
    ++d->accesses;
    return response(d,r,p,gas,0,writing ? NULL : &row->value);
}

/* A registry image is immutable. Copy the bytecode and its canonical
 * extra RET once per VM, then append the shared 0.14.4 builtin costs
 * pointer. The class opening commits to code, not to untrusted hints. */
static CvmError load_image(SnosDispatch *d, SnosRun *r, const CvmClass *image, long *seg)
{
    Contracts *c = d->contracts;
    for (size_t i = 0; i < c->count; ++i)
        if (c->loaded[i].image == image) {
            *seg = c->loaded[i].segment;
            return CVM_OK;
        }
    if (c->count == SNOS_MAX_KEYS) return CVM_LIMIT;
    if (!c->costs.seg) {
        static const CvmWord prices[] = {4050,583,4085,491,230,604,3334};
        size_t n = sizeof prices/sizeof *prices;
        CHECK(segment(d,n,&c->costs));
        for (size_t i = 0; i < n; ++i)
            CHECK(snos_assign(r,(CvmAddr){c->costs.seg,i},number(prices[i])));
    }
    CvmAddr base;
    const CvmProgram *p = image->program;
    CHECK(segment(d,p->count+1,&base));
    for (size_t i = 0; i < p->count; ++i)
        CHECK(snos_assign(r,(CvmAddr){base.seg,i},p->image[i]));
    CHECK(put_pointer(r,(CvmAddr){base.seg,p->count},c->costs));
    *seg = base.seg;
    c->loaded[c->count++] = (Loaded){image,*seg};
    return CVM_OK;
}

static int is_pointer(CvmValue v, CvmAddr p)
{
    return v.kind == CVM_PTR && SAME(v.as.p,p);
}

/* Match every selected builtin to the corresponding OS segment.
 * The OS owns the start offsets. Return pointers cannot retreat or
 * split an instance. SegmentArena has a different ABI and is refused. */
static CvmError selected_builtins(SnosDispatch *d, SnosRun *r, CvmWord end)
{
    static const CvmBuiltin kinds[] = {
        CVM_PEDERSEN,CVM_RANGE128,CVM_ECDSA,CVM_BITWISE,CVM_EC_OP,
        CVM_KECCAK,CVM_POSEIDON,CVM_RANGE96,CVM_ADD_MOD,CVM_MUL_MOD
    };
    static const size_t widths[] = {3,1,2,5,7,16,6,1,7,7};
    const Contracts *c = d->contracts;
    const CvmEntry *e = c->entry;
    if (c->caller.ap < 13+4+e->count || (end && end < c->caller.ap+2+5+e->count))
        return CVM_ADDRESS;
    for (size_t i = 0; i < e->count; ++i) {
        CvmValue a = snos_read(r,(CvmAddr){1,c->caller.ap-4-e->count+i});
        if (a.kind != CVM_PTR || a.as.p.seg < 3 || a.as.p.seg > 12 ||
            kinds[a.as.p.seg-3] != e->builtins[i] ||
            a.as.p.off > d->map.plan.capacity[a.as.p.seg] ||
            a.as.p.off % widths[a.as.p.seg-3]) return CVM_BUILTIN;
        if (end) {
            CvmValue b = snos_read(r,(CvmAddr){1,end-5-e->count+i});
            if (b.kind != CVM_PTR || b.as.p.seg != a.as.p.seg || b.as.p.off < a.as.p.off ||
                b.as.p.off > d->map.plan.capacity[a.as.p.seg] ||
                b.as.p.off % widths[a.as.p.seg-3]) return CVM_BUILTIN;
        }
    }
    return CVM_OK;
}

static CvmError load_call(SnosDispatch *d, SnosRun *r, CvmRegs regs,
                          const CvmValue *v, CvmAddr dst)
{
    Contracts *c = d->contracts;
    if (!d->syscall.seg || c->active || c->returned || d->syscall.off ||
        !same(v[0],number(d->syscall_call))) return CVM_HINT;
    size_t tx = d->progress.transactions;
    const BfCall *call = d->capture.transactions[tx].receipt.calls+d->syscall_call;
    const BfCalldata *args = d->capture.witnesses[tx].calldata+d->syscall_call;
    const SnosClassIndex *opening = d->tree->binding.classes;
    const BfClass *code = c->reader ? snos_index_code(c->reader,opening,&call->class_hash)
                                    : snos_registry_code(c->registry,opening,&call->class_hash);
    if (!code || !matches(v[1],&code->compiled_hash)) return CVM_IDENTITY;
    const CvmClass *image = code->image;
    if (!image || image->legacy || !call->steps || call->gas < 10000 ||
        (call->sierra && !code->sierra)) return CVM_HINT;
    const CvmEntry *entry = NULL;
    for (size_t i = 0; i < image->count; ++i) {
        const CvmEntry *e = image->entries+i;
        if (e->kind == call->kind && !cmp(&e->selector,&call->selector)) {
            if (entry) return CVM_IDENTITY;
            entry = e;
        }
    }
    if (!entry) return CVM_MISSING;
    c->caller = regs;
    c->entry = entry;
    CHECK(selected_builtins(d,r,0));
    CvmAddr p = {1,regs.ap-4};
    if (!same(take_cell(r,&p),number(call->gas-10000)) ||
        !is_pointer(take_cell(r,&p),d->syscall)) return CVM_IDENTITY;
    Words calldata;
    if (snos_read(r,p).kind != CVM_PTR) return CVM_ADDRESS;
    CHECK(take_words(d,r,&p,&calldata));
    if (!equal_words(r,calldata,args->args,args->count)) return CVM_IDENTITY;
    CHECK(load_image(d,r,image,&c->target.seg));
    c->target.off = entry->pc;
    CHECK(put_pointer(r,dst,c->target));
    c->active = image;
    c->steps = 0;
    return snos_contract_mode(r,1);
}

static CvmError finish_call(SnosDispatch *d, SnosRun *r, CvmRegs regs)
{
    Contracts *c = d->contracts;
    if (!c->active || !c->steps || regs.pc.off != c->caller.pc.off+1 ||
        regs.fp != c->caller.fp || regs.ap < 5) return CVM_HINT;
    const BfReceipt *rc = &d->capture.transactions[d->progress.transactions].receipt;
    const BfCall *call = rc->calls+d->syscall_call;
    if (c->steps != call->steps) return CVM_IDENTITY;
    CHECK(selected_builtins(d,r,regs.ap));
    CvmAddr p = {1,regs.ap-5};
    CvmWord gas;
    CHECK(word(take_cell(r,&p),&gas));
    if (gas > call->gas || (call->sierra && gas != call->gas_left) ||
        !is_pointer(take_cell(r,&p),d->syscall) ||
        !same(take_cell(r,&p),number(!!call->failed))) return CVM_IDENTITY;
    Words result;
    if (snos_read(r,p).kind != CVM_PTR) return CVM_ADDRESS;
    CHECK(take_words(d,r,&p,&result));
    if (!equal_words(r,result,call->result,call->count)) return CVM_IDENTITY;
    c->active = NULL;
    c->returned = 1;
    return snos_contract_mode(r,0);
}

typedef struct { SnosDispatch *dispatch; SnosRun *run; } Callback;

static CvmError contract_syscall(void *context, Cvm *vm, CvmAddr at)
{
    (void)vm;
    Callback *cb = context;
    SnosDispatch *d = cb->dispatch;
    size_t i = d->progress.transactions;
    if (!SAME(at,d->syscall)) return CVM_IDENTITY;
    return system_call(d,cb->run,d->capture.witnesses+i,&d->capture.transactions[i].receipt,0);
}

static CvmError contract_step(SnosDispatch *d, SnosRun *r, CvmRegs regs)
{
    Contracts *c = d->contracts;
    if (!c || !c->active || regs.pc.seg != c->target.seg ||
        regs.pc.off >= c->active->program->count) return CVM_HINT;
    if (!c->steps) {
        CvmAddr saved = {1,c->caller.ap}, fp = {1,c->caller.fp}, ret = {0,c->caller.pc.off+1};
        if (!SAME(regs.pc,c->target) || regs.ap != saved.off+2 || regs.fp != regs.ap ||
            !is_pointer(take_cell(r,&saved),fp) || !is_pointer(take_cell(r,&saved),ret))
            return CVM_IDENTITY;
    }
    ++c->steps;
    const CvmHints *hints = c->active->hints;
    size_t end = hints->bounds[regs.pc.off+1];
    for (size_t i = hints->bounds[regs.pc.off]; i < end; ++i) {
        if (d->progress.executed >= d->map.hint_limit) return CVM_LIMIT;
        ++d->progress.executed;
        Callback cb = {d,r};
        CvmHost host = {FIRST_SEGMENT+d->progress.segments,contract_syscall,&cb};
        CHECK(snos_contract_hint(r,hints->hints+i,&host));
        if (hints->hints[i].kind == CVM_ALLOC) {
            if (host.next_segment != FIRST_SEGMENT+d->progress.segments+1 ||
                host.next_segment > d->map.plan.segments) return CVM_LIMIT;
            ++d->progress.segments;
        }
    }
    return CVM_OK;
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
    if (op == SNOS_STORAGE_SYSCALL || op == SNOS_SYSTEM_CALL || op == SNOS_CHECK_SYSCALL_END) {
        if (!d->syscall.seg || v[0].kind != CVM_PTR ||
            v[0].as.p.seg != d->syscall.seg || v[0].as.p.off != d->syscall.off)
            return CVM_IDENTITY;
        if (d->contracts && (op != SNOS_CHECK_SYSCALL_END || !d->contracts->returned))
            return CVM_HINT;
        if (op != SNOS_CHECK_SYSCALL_END)
            return system_call(d,r,w,rc,op == SNOS_STORAGE_SYSCALL);
        if (d->strict_syscalls && next_child(d,rc) != BF_ROOT) return CVM_HINT;
        d->syscall = (CvmAddr){0};
        return CVM_OK;
    }
    if (d->syscall.seg && op != SNOS_ACCESS_FLAGS) return CVM_HINT;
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
        if (d->strict_syscalls) return CVM_HINT;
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
    case SNOS_SET_SYSCALL_PTR:
        if (v[1].kind != CVM_PTR || v[1].as.p.seg < FIRST_SEGMENT ||
            (size_t)v[1].as.p.seg >= FIRST_SEGMENT+d->progress.segments ||
            v[1].as.p.off) return CVM_ADDRESS;
        if (d->strict_syscalls && k != d->opened) return CVM_IDENTITY;
        if (d->contracts) d->contracts->returned = 0;
        ++d->opened;
        d->child = k+1;
        d->syscall_call = k;
        d->syscall = v[1].as.p;
        return CVM_OK;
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

/* Only fixed protocol tags shorter than 32 bytes. */
static Felt short_string(const char *name)
{
    Felt value = {{0}};
    size_t len = strlen(name);
    for (size_t j = 0; j < len; ++j)
        value.limb[j/8] |= (CvmWord)(unsigned char)name[len-1-j] << (8*(j%8));
    return value;
}

static CvmError common_fields(SnosDispatch *d, SnosRun *r, const BfTx *tx, const CvmAddr *a)
{
    if (tx->l1_only || tx->nonce_da_mode > 1 || tx->fee_da_mode > 1) return CVM_OPERAND;
    const char *const name[] = {"L1_GAS","L2_GAS","L1_DATA"};
    const CvmWord amount[] = {tx->bounds.l1,tx->bounds.l2,tx->bounds.data};
    const Felt *price[] = {&tx->max_prices.l1,&tx->max_prices.l2,&tx->max_prices.data};
    /* LoadCommonTxFields allocates paymaster data (even empty) before
     * the contiguous [resource, max_amount, max_price_per_unit] array. */
    CHECK(span(d,r,a+1,tx->paymaster_data,tx->paymaster_data_len));
    CvmAddr bounds;
    CHECK(segment(d,9,&bounds));
    CvmAddr p = bounds;
    for (size_t j = 0; j < 3; ++j) {
        if (price[j]->limb[2] || price[j]->limb[3]) return CVM_OPERAND;
        CHECK(put_felt(r,p,short_string(name[j])));
        ++p.off;
        CHECK(snos_assign(r,p,number(amount[j])));
        ++p.off;
        CHECK(put_felt(r,p,*price[j]));
        ++p.off;
    }
    CHECK(snos_assign(r,a[0],number(tx->tip)));
    CHECK(snos_assign(r,a[3],number(tx->nonce_da_mode)));
    CHECK(snos_assign(r,a[4],number(tx->fee_da_mode)));
    return put_pointer(r,a[5],bounds);
}

static CvmError tx_hint(SnosDispatch *d, SnosRun *r, SnosOp op,
                        const CvmValue *v, const CvmAddr *a)
{
    size_t i = d->progress.transactions;
    if (i >= d->input.count) return CVM_HINT;
    const BfTx *tx = &d->input.inputs[i].tx;
    const BfReceipt *rc = &d->capture.transactions[i].receipt;
    if (op == SNOS_LOAD_NEXT_TX) {
        if (d->loaded || tx->version != 3 || tx->query || tx->l1_only) return CVM_HINT;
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
        d->calls = d->accesses = 0;
        d->events = d->messages = d->packets = d->opened = 0;
        d->loaded = 1;
        return put_felt(r, a[0], short_string(name));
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
        if (!d->started || !d->checked_tx || d->syscall.seg) return CVM_HINT;
        if (d->strict_syscalls && (!d->capture.witnesses || d->packets != rc->syscalls ||
            d->opened != rc->ncalls || d->events != rc->nevents || d->messages != rc->nmessages)) return CVM_HINT;
        if (d->capture.witnesses) {
            const BfWitness *w = d->capture.witnesses+i;
            if (w->ncalls != rc->ncalls || d->calls != w->ncalls ||
                d->accesses != w->naccesses) return CVM_HINT;
        }
        d->started = d->loaded = d->checked_tx = 0;
        ++d->progress.transactions;
        return CVM_OK;
    case SNOS_TX_VERSION: return snos_assign(r, a[0], number(tx->version));
    case SNOS_LOAD_COMMON_TX_FIELDS: return common_fields(d,r,tx,a);
    case SNOS_PREPARE_CONSTRUCTOR:
        if (tx->kind != BF_DEPLOY_ACCOUNT) return CVM_HINT;
        CHECK(put_felt(r,a[0],tx->salt));
        CHECK(put_felt(r,a[1],tx->class_hash));
        return span(d,r,a+2,tx->calldata,tx->calldata_len);
    case SNOS_DECLARE_TX_FIELDS: {
        if (tx->kind != BF_DECLARE) return CVM_HINT;
        CHECK(put_felt(r,a[0],tx->sender));
        CHECK(span(d,r,a+1,tx->account_deployment_data,tx->account_deployment_data_len));
        CvmAddr hash;
        CHECK(segment(d,1,&hash));
        CHECK(put_felt(r,hash,tx->class_hash));
        CHECK(put_pointer(r,a[3],hash));
        return put_felt(r,a[4],tx->compiled_class_hash);
    }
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

/* Patricia traversal uses ranges of the already sorted Cairo DictAccess
 * rows. No layer maps, copied leaf arrays or per-node allocations. */
static unsigned path_bit(const Felt *key, unsigned i)
{
    return (unsigned)(key->limb[i/64] >> (i%64)) & 1;
}

/* All callers maintain offset + length <= TREE_HEIGHT. */
static Felt path_slice(const Felt *key, unsigned offset, unsigned length)
{
    Felt out = {{0}};
    unsigned first = offset/64, shift = offset%64;
    for (unsigned i = 0; 64*i < length; ++i) {
        CvmWord x = key->limb[first+i] >> shift;
        if (shift && first+i < 3) x |= key->limb[first+i+1] << (64-shift);
        unsigned n = length-64*i;
        out.limb[i] = n < 64 ? x & ((1UL << n)-1) : x;
    }
    return out;
}

static int empty_hash(const Felt *h)
{
    return !(h->limb[0] | h->limb[1] | h->limb[2] | h->limb[3]);
}

/* Compare from bit width-1 down to bit zero. The keys are known to
 * share their prefix above width. A full edge takes at most four word
 * comparisons, even when only the last bit differs. */
static unsigned common_prefix(const Felt *a, const Felt *b, unsigned width)
{
    for (int i = 3; i >= 0; --i) {
        CvmWord diff = a->limb[i] ^ b->limb[i];
        if (!diff) continue;
#ifdef __GNUC__
        unsigned bits = 64-(unsigned)__builtin_clzl(diff);
#else
        unsigned bits = 0;
        while (diff) { ++bits; diff >>= 1; }
#endif
        bits += 64*(unsigned)i;
        return bits >= width ? 0 : width-bits;
    }
    return width;
}

static CvmError facts(Traversal *t, unsigned i, const Felt *hash, SnosPreimage *out)
{
    int ok;
    switch (t->kind) {
    case SNOS_STATE_ROOTS: ok = snos_parent_preimage(t->binding.parent[i],hash,out); break;
    case SNOS_STORAGE_ROOTS: ok = snos_storage_preimage(t->account[i],hash,out); break;
    case SNOS_CLASS_ROOTS: ok = snos_class_preimage(t->binding.classes,hash,out); break;
    default: return CVM_HINT;
    }
    return ok ? CVM_OK : CVM_MISSING;
}

static CvmError commitments(SnosDispatch *d, SnosRun *r, SnosOp op,
                            const CvmValue *v, const CvmAddr *a)
{
    Traversal *t = d->tree;
    if (d->loaded || d->progress.transactions != d->input.count || t->depth || t->remaining)
        return CVM_HINT;
    if (op == SNOS_READ_OPTIMIZED) {
        if (t->kind != SNOS_STORAGE_ROOTS) return CVM_HINT;
        t->optimized = 1;
        return snos_assign(r,a[0],number(1));
    }
    if (op == SNOS_STORAGE_ROOTS) {
        if (v[0].kind != CVM_FELT || v[0].as.f.limb[3] >> 59) return CVM_OPERAND;
        ++a;
    }
    t->kind = op;
    t->optimized = 0;
    for (unsigned i = 0; i < 2; ++i) {
        const Felt *root;
        if (op == SNOS_STATE_ROOTS) root = t->binding.contracts+i;
        else if (op == SNOS_CLASS_ROOTS) root = &t->binding.class_root;
        else {
            t->account[i] = snos_parent_get(t->binding.parent[i],&v[0].as.f);
            const SnosLeaf *leaf = snos_leaf(t->account[i]);
            if (!leaf) return CVM_MISSING;
            root = &leaf->storage_root;
        }
        t->root.side[i] = (Cursor){.hash=*root};
        CHECK(put_felt(r,a[i],*root));
    }
    return CVM_OK;
}

static CvmError build_tree(SnosDispatch *d, SnosRun *r, const CvmValue *v)
{
    Traversal *t = d->tree;
    if (!t->kind || t->depth || t->remaining) return CVM_HINT;
    if (v[0].kind != CVM_PTR || !same(v[2],number(TREE_HEIGHT))) return CVM_OPERAND;
    if (!matches(v[3],&t->root.side[0].hash) || !matches(v[4],&t->root.side[1].hash))
        return CVM_IDENTITY;
    CvmWord n;
    CHECK(word(v[1],&n));
    if (!n || n > d->map.squash_limit) return CVM_LIMIT;
    CvmAddr p = v[0].as.p;
    if ((size_t)p.seg >= d->map.plan.segments ||
        p.off > d->map.plan.capacity[p.seg] ||
        DICT_STRIDE*n > d->map.plan.capacity[p.seg]-p.off) return CVM_ADDRESS;
    t->root.rows = p;
    t->root.count = (uint32_t)n;
    t->root.height = TREE_HEIGHT;
    Felt last = {{0}};
    int reads = 0, writes = 0;
    for (size_t i = 0; i < n; ++i) {
        CvmValue key = snos_read(r,p);
        ++p.off;
        CvmValue before = snos_read(r,p);
        ++p.off;
        CvmValue after = snos_read(r,p);
        ++p.off;
        if (key.kind != CVM_FELT || key.as.f.limb[3] >> 59 ||
            before.kind != CVM_FELT || after.kind != CVM_FELT) return CVM_OPERAND;
        if (i && cmp(&last,&key.as.f) >= 0) return CVM_IDENTITY;
        last = key.as.f;
        if (same(before,after)) reads = 1;
        else writes = 1;
    }
    /* patricia_update_read_optimized splits reads and writes before
     * calling traverse_prev_tree. A read list has only one traversal. */
    if ((t->optimized && reads && writes) || (t->kind == SNOS_CLASS_ROOTS && writes))
        return CVM_IDENTITY;
    t->remaining = t->optimized && reads ? 1 : 2;
    t->side = 0;
    return CVM_OK;
}

static Felt update_key(SnosRun *r, const Branch *b, uint32_t i)
{
    CvmAddr p = b->rows;
    p.off += DICT_STRIDE*i;
    /* build_tree checked the complete range. VM memory is write-once. */
    return snos_read(r,p).as.f;
}

static CvmError enter_branch(SnosDispatch *d, SnosRun *r, Branch b)
{
    Traversal *t = d->tree;
    if (!b.count || t->depth > TREE_HEIGHT) return CVM_HINT;
    if (!b.height) {
        if (b.count != 1) return CVM_ASSERT;
        CvmAddr p = b.rows;
        for (unsigned i = 0; i < 2; ++i) {
            ++p.off;
            if (b.side[i].skip || !matches(snos_read(r,p),&b.side[i].hash)) return CVM_IDENTITY;
        }
        b.visited = 1;
    }
    CHECK(push(d,0,0));
    b.scope = d->progress.depth;
    t->branch[t->depth++] = b;
    return CVM_OK;
}

/* Move both roots along the chosen update path. The empty cursor stays
 * empty. A divergent edge also leads to an empty subtree. Descents are
 * allowed only for a common prefix, so they cannot skip a binary node. */
static CvmError follow(Traversal *t, const Branch *b, const Felt *key, unsigned length,
                       Branch *child)
{
    child->height = b->height-length;
    for (unsigned i = 0; i < 2; ++i) {
        const Cursor *c = b->side+i;
        if (empty_hash(&c->hash)) continue;
        SnosPreimage p;
        CHECK(facts(t,i,&c->hash,&p));
        if (p.kind == SNOS_PATRICIA_BINARY) {
            if (c->skip || length != 1) return CVM_ASSERT;
            child->side[i].hash = path_bit(key,b->height-1) ? p.binary.right : p.binary.left;
            continue;
        }
        if (p.edge.length <= c->skip) return CVM_ASSERT;
        unsigned left = p.edge.length-c->skip;
        if (left > b->height || length > left) return CVM_ASSERT;
        Felt want = path_slice(&p.edge.path,left-length,length);
        Felt got = path_slice(key,child->height,length);
        if (cmp(&want,&got)) {
            if (length != 1) return CVM_ASSERT;
            continue;
        }
        if (length == left) child->side[i].hash = p.edge.child;
        else child->side[i] = (Cursor){c->hash,c->skip+length};
    }
    return CVM_OK;
}

static CvmError decode_node(SnosRun *r, Branch *b, CvmAddr dst)
{
    if (!b->height || b->decoded) return CVM_HINT;
    uint32_t lo = 0, hi = b->count;
    while (lo < hi) {
        uint32_t mid = lo+(hi-lo)/2;
        Felt key = update_key(r,b,mid);
        if (path_bit(&key,b->height-1)) hi = mid;
        else lo = mid+1;
    }
    b->left = lo;
    b->decoded = 1;
    return snos_assign(r,dst,number(!lo || lo == b->count));
}

/* For sorted updates, the first and last keys bound every path in the
 * range. Clip their common prefix to the matching edge in each nonempty
 * snapshot. This computes only the descent Cairo is about to consume. */
static CvmError descent(Traversal *t, SnosRun *r, Branch *b,
                         const CvmValue *v, CvmAddr dst)
{
    Felt first = update_key(r,b,0), last = update_key(r,b,b->count-1);
    Felt path = path_slice(&first,b->height,TREE_HEIGHT-b->height);
    if (!b->height || !same(v[0],number(b->height)) || !matches(v[1],&path))
        return CVM_IDENTITY;
    unsigned n = common_prefix(&first,&last,b->height);
    for (unsigned i = 0; i < 2 && n > 1; ++i) {
        const Cursor *c = b->side+i;
        if (empty_hash(&c->hash)) continue;
        SnosPreimage p;
        CHECK(facts(t,i,&c->hash,&p));
        if (p.kind == SNOS_PATRICIA_BINARY) { n = 0; break; }
        if (p.edge.length <= c->skip || p.edge.length-c->skip > b->height) return CVM_ASSERT;
        unsigned length = p.edge.length-c->skip;
        if (length < n) n = length;
        Felt a = path_slice(&first,b->height-n,n);
        Felt edge = path_slice(&p.edge.path,length-n,n);
        n = common_prefix(&a,&edge,n);
    }
    b->descent = n > 1 ? n : 0;
    return snos_assign(r,dst,number(b->descent != 0));
}

static CvmError child_branch(SnosDispatch *d, SnosRun *r, Branch *b, int right)
{
    if (!b->decoded || (right ? b->visited != b->left : b->visited != 0)) return CVM_HINT;
    uint32_t n = right ? b->count-b->left : b->left;
    if (!n) return CVM_HINT;
    Branch child = {.rows=b->rows,.count=n};
    child.rows.off += DICT_STRIDE*b->visited;
    Felt key = update_key(r,&child,0);
    CHECK(follow(d->tree,b,&key,1,&child));
    b->visited += n;
    return enter_branch(d,r,child);
}

static CvmError open_node(SnosDispatch *d, SnosRun *r, Branch *b, SnosOp op,
                          const CvmValue *v, const CvmAddr *a)
{
    Traversal *t = d->tree;
    const Cursor *c = b->side+t->side;
    if (empty_hash(&c->hash)) return CVM_IDENTITY;
    if (op == SNOS_BINARY_OR_LEAF) {
        if (c->skip || !same(v[0],number(b->height)) || !matches(v[1],&c->hash))
            return CVM_IDENTITY;
        if (!b->height) return snos_assign(r,a[2],number(1));
    } else if (!b->height) return CVM_HINT;
    SnosPreimage p;
    CHECK(facts(t,t->side,&c->hash,&p));
    if (op == SNOS_BINARY_OR_LEAF)
        return snos_assign(r,a[2],number(p.kind == SNOS_PATRICIA_BINARY));
    if (op == SNOS_LOAD_BOTTOM) {
        /* The non-updated sibling may be the bottom of a length-one
         * edge in the new tree. Cairo verifies that it is binary. */
        if (!t->side || b->height <= 1 || p.kind != SNOS_PATRICIA_EDGE ||
            p.edge.length != c->skip+1 || !matches(v[0],&p.edge.child)) return CVM_IDENTITY;
        CHECK(facts(t,t->side,&v[0].as.f,&p));
    } else if (c->skip || !matches(v[0],&c->hash)) return CVM_IDENTITY;
    /* HashBuiltin(x,y,result) and SpongeHashBuiltin(x,y,c_in,result,...).
     * Never suppress the VM builtin consistency check. */
    int sponge = t->kind == SNOS_CLASS_ROOTS;
    long seg = sponge ? 9 : 3;
    size_t width = sponge ? 6 : 3;
    if (v[1].kind != CVM_PTR || v[1].as.p.seg != seg || v[1].as.p.off % width ||
        v[1].as.p.off + width > d->map.plan.capacity[seg]) return CVM_ADDRESS;
    CvmAddr hash = v[1].as.p;
    if (op == SNOS_LOAD_EDGE) {
        if (p.kind != SNOS_PATRICIA_EDGE || p.edge.length > b->height) return CVM_ASSERT;
        CvmAddr edge;
        CHECK(segment(d,3,&edge));
        CHECK(put_pointer(r,a[2],edge));
        const Felt length = {{p.edge.length}};
        CHECK(put_felt(r,edge,length));
        ++edge.off;
        CHECK(put_felt(r,edge,p.edge.path));
        ++edge.off;
        CHECK(put_felt(r,edge,p.edge.child));
        Felt result;
        felt_sub(&result,&c->hash,&length);
        hash.off += sponge ? 3 : 2;
        return put_felt(r,hash,result);
    }
    if (p.kind != SNOS_PATRICIA_BINARY) return CVM_ASSERT;
    CHECK(put_felt(r,hash,p.binary.left));
    ++hash.off;
    CHECK(put_felt(r,hash,p.binary.right));
    return op == SNOS_PREPARE_BINARY ? decode_node(r,b,a[2]) : CVM_OK;
}

static CvmError traversal_hint(SnosDispatch *d, SnosRun *r, SnosOp op,
                               const CvmValue *v, const CvmAddr *a)
{
    Traversal *t = d->tree;
    if (op <= SNOS_READ_OPTIMIZED) return commitments(d,r,op,v,a);
    if (op == SNOS_BUILD_DESCENT_MAP) return build_tree(d,r,v);
    if (op == SNOS_ENTER_NODE) {
        if (t->depth || !t->remaining) return CVM_HINT;
        return enter_branch(d,r,t->root);
    }
    if (!t->depth) return CVM_HINT;
    Branch *b = t->branch+(t->depth-1);
    if (b->scope != d->progress.depth) return CVM_HINT;
    if (op >= SNOS_BINARY_OR_LEAF && op <= SNOS_PREPARE_BINARY)
        return open_node(d,r,b,op,v,a);
    if (op == SNOS_DECODE_NODE) return decode_node(r,b,a[0]);
    if (op == SNOS_SET_BIT) {
        CvmWord bit;
        CHECK(word(v[1],&bit));
        if (v[0].kind != CVM_FELT || bit >= b->height) return CVM_OPERAND;
        return snos_assign(r,a[2],number(path_bit(&v[0].as.f,(unsigned)bit)));
    }
    if (op == SNOS_DESCEND) return descent(t,r,b,v,a[2]);
    if (op == SNOS_SPLIT_DESCEND || op == SNOS_ENTER_DESCEND) {
        if (!b->descent || b->visited) return CVM_HINT;
        Felt first = update_key(r,b,0);
        Felt path = path_slice(&first,b->height-b->descent,b->descent);
        if (op == SNOS_SPLIT_DESCEND) {
            CHECK(snos_assign(r,a[0],number(b->descent)));
            return put_felt(r,a[1],path);
        }
        if (!same(v[0],number(b->descent)) || !matches(v[1],&path)) return CVM_IDENTITY;
        Branch child = {.rows=b->rows,.count=b->count};
        CHECK(follow(t,b,&first,b->descent,&child));
        b->visited = b->count;
        return enter_branch(d,r,child);
    }
    if (!b->decoded) return CVM_HINT;
    int right = b->left == 0;
    int both = !right && b->left != b->count;
    switch (op) {
    case SNOS_CASE_NOT_LEFT: return snos_assign(r,a[0],number(right || both));
    case SNOS_ASSERT_RIGHT: return right ? CVM_OK : CVM_ASSERT;
    case SNOS_ENTER_LEFT: return child_branch(d,r,b,0);
    case SNOS_ENTER_RIGHT: return child_branch(d,r,b,1);
    case SNOS_ENTER_NEW_NODE:
        if (both) return CVM_ASSERT;
        CHECK(snos_assign(r,a[0],number(right)));
        return child_branch(d,r,b,right);
    case SNOS_ENTER_BIT_0:
    case SNOS_ENTER_BIT_1:
    case SNOS_CASE_RIGHT_XOR: {
        CvmWord bit;
        CHECK(word(v[0],&bit));
        if (bit > 1) return CVM_OPERAND;
        if (op == SNOS_CASE_RIGHT_XOR) return snos_assign(r,a[1],number(bit != (CvmWord)right));
        return child_branch(d,r,b,(int)bit ^ (op == SNOS_ENTER_BIT_1));
    }
    default: return CVM_HINT;
    }
}

static CvmError invoke(SnosDispatch *d, SnosRun *r, const SnosSite *site, CvmRegs regs)
{
    SnosOp op = site->kind;
    const char *spec = roles[op];
    CvmValue v[SNOS_MAX_REFS];
    CvmAddr a[SNOS_MAX_REFS], ap = {1, regs.ap}, p;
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
    if (op == SNOS_LOAD_CALL_CODE) return load_call(d,r,regs,v,a[2]);
    if (op == SNOS_FINISH_CALL_CODE) return finish_call(d,r,regs);
    if (op >= SNOS_STATE_ROOTS && op <= SNOS_ENTER_DESCEND) return traversal_hint(d,r,op,v,a);
    if (op == SNOS_STATE_ENTRY) return state_entry(d,r,v,a[2],NULL);
    if (op >= SNOS_DEFAULT_DICT_NEW && op <= SNOS_DICT_UPDATE_PTR)
        return dictionary(d, r, op, v, a, ap);
    if (op >= SNOS_SQUASH && op <= SNOS_SQUASH_DONE)
        return squash(d, r, op, v, a);
    if (op == SNOS_SYSTEM_CALL || (op >= SNOS_CHECK_CALL && op <= SNOS_ACCESS_FLAGS) ||
        (op >= SNOS_SET_SYSCALL_PTR && op <= SNOS_CHECK_SYSCALL_END))
        return witness_hint(d, r, op, v, a);
    if ((op >= SNOS_LOAD_NEXT_TX && op <= SNOS_FEE) ||
        (op >= SNOS_LOAD_COMMON_TX_FIELDS && op <= SNOS_DECLARE_TX_FIELDS))
        return tx_hint(d, r, op, v, a);
    if ((op >= SNOS_WRITE_OLD_BLOCK && op <= SNOS_UPDATE_ALIAS_COUNTER) ||
        (op == SNOS_ALIAS_COUNTER && d->storage))
        return storage_hint(d,r,op,v,a);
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
        if (d->tree && d->tree->depth) {
            Traversal *t = d->tree;
            Branch *b = t->branch+(t->depth-1);
            if (b->scope == d->progress.depth) {
                if (b->visited != b->count) return CVM_HINT;
                if (!--t->depth) { ++t->side; --t->remaining; }
            }
        }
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
    case SNOS_INITIAL_GE_REQUIRED_GAS:
    case SNOS_REMAINING_GAS_GT_MAX: {
        if (v[0].kind != CVM_FELT || v[1].kind != CVM_FELT) return CVM_OPERAND;
        int order = cmp(&v[0].as.f,&v[1].as.f);
        return snos_assign(r,a[2],number(op == SNOS_REMAINING_GAS_GT_MAX ? order > 0 : order >= 0));
    }
    case SNOS_FILL_RC96:
        /* Builtin order is fixed by os.c. Do not let a mislabeled pointer
         * turn this operation into a fill of another segment. */
        if (v[0].kind != CVM_PTR || v[0].as.p.seg != 10 ||
            v[0].as.p.off > d->map.plan.capacity[10]) return CVM_ADDRESS;
        for (p = (CvmAddr){10,0}; p.off < v[0].as.p.off; ++p.off)
            if (snos_read(r,p).kind == CVM_EMPTY) CHECK(snos_assign(r,p,number(0)));
        return CVM_OK;
    case SNOS_GAS_LT_INITIAL_BUDGET: {
        const Felt budget = {{10000}};
        if (v[0].kind != CVM_FELT) return CVM_OPERAND;
        return snos_assign(r,a[1],number(cmp(&v[0].as.f,&budget) < 0));
    }
    case SNOS_BLOCK_HASH_IN_BUFFER:
        CHECK(word(v[0],&n));
        if (!same(v[1],number(b->number))) return CVM_IDENTITY;
        return snos_assign(r,a[2],number(n > b->number-10));
    case SNOS_DUMMY_OUTPUTS: {
        CvmAddr messages;
        if (!d->started || !d->checked_tx) return CVM_HINT;
        CHECK(segment(d,3,&p));
        CHECK(segment(d,0,&messages));
        CHECK(put_pointer(r,a[0],p));
        CHECK(put_pointer(r,p,messages));
        ++p.off;
        CHECK(snos_assign(r,p,number(0)));
        ++p.off;
        return snos_assign(r,p,number(0));
    }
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
    if (regs.pc.seg) {
        CvmError error = contract_step(d,r,regs);
        if (error) d->running = 0;
        return error;
    }
    if (regs.pc.off >= d->map.plan.words ||
        (d->contracts && d->contracts->active && regs.pc.off != d->contracts->caller.pc.off+1)) {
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
    if (d->tree && !consume_binding(d->tree,s,decoded,c)) return "missing or stale pending state";
    if (d->contracts && !d->contracts->registry && !d->contracts->reader) return "missing contract registry";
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
    d->changed = d->history_written = 0;
    d->syscall = (CvmAddr){0};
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
    if (d->storage && !storage_complete(d)) return "inconsistent storage updates";
    if (d->tree && (d->tree->remaining || d->tree->depth)) return "incomplete Patricia traversal";
    if (FIRST_SEGMENT + d->progress.segments != d->map.plan.segments)
        return "unused reserved segments";
    return NULL;
}

SnosProvider snos_dispatch_provider(SnosDispatch *d)
{
    return (SnosProvider){d, prepare, finish};
}
