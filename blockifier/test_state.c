#include "execute_internal.h"
#include <assert.h>
#include <string.h>

static const Felt zero = {{0, 0, 0, 0}}, one = {{1, 0, 0, 0}};
static const Felt two = {{2, 0, 0, 0}};
static const Felt wide = {{0, 0, 0, 1UL << 59}};
static const Felt invalid = {{0, 0, 0, ULONG_MAX}};

typedef struct {
    BfState *s;
    int calls, fail, visits[5];
} Backend;

static int reader(void *ctx, BfSpace space, const Felt *a,
                  const Felt *key, Felt *value)
{
    Backend *b = ctx;
    Felt ignore;
    ++b->calls;
    assert(!bf_state_get(b->s, space, a, key, &ignore));
    assert(!bf_state_begin(b->s));
    if (b->fail == 1) return 0;
    if (b->fail == 2) *value = invalid;
    if (b->fail == 3) return 1; /* falsely claiming success */
    if (!b->fail) *value = space == BF_DECLARED ? one : two;
    return 1;
}

static int visit_leaf(void *ctx, BfSpace space, const Felt *address,
                      const Felt *key, const Felt *before, const Felt *after)
{
    Backend *b = ctx;
    assert(!bf_state_set(b->s, space, address, key, &one));
    assert((key != NULL) == (space == BF_STORAGE));
    assert(!memcmp(before, after, sizeof(*before)));
    assert(before->limb[0] == (space == BF_DECLARED ? 1UL : 2UL));
    ++b->visits[space];
    return 1;
}

static int stop(void *ctx, BfSpace space, const Felt *a,
                const Felt *key, const Felt *old, const Felt *value)
{
    int *n = ctx;
    (void)space;
    (void)a;
    (void)key;
    (void)old;
    (void)value;
    ++*n;
    return 0;
}

static void backing_and_boundaries(void)
{
    Backend b;
    BfState *s;
    BfCounts d;
    Felt f = one;
    int n = 0;
    memset(&b, 0, sizeof(b));
    s = b.s = bf_state_create(reader, &b);
    assert(s);
    assert(!bf_state_commit(s) && !bf_state_rollback(s));
    assert(!bf_state_diff(s, 1, stop, &n));
    assert(!bf_state_counts(s, 1, &d));
    assert(!bf_state_get(s, BF_CLASS_HASH, NULL, NULL, &f));
    assert(!bf_state_get(s, BF_STORAGE, &wide, &zero, &f));
    assert(!bf_state_set(s, BF_STORAGE, &one, &wide, &one));
    assert(!bf_state_set(s, BF_STORAGE, &one, NULL, &one));
    assert(!bf_state_set(s, BF_CLASS_HASH, &zero, NULL, &one));
    assert(!bf_state_set(s, BF_NONCE, &one, &zero, &zero));
    assert(!bf_state_set(s, BF_DECLARED, &one, NULL, &two));
    assert(!bf_state_set(s, BF_COMPILED_HASH, &invalid, NULL, &one));
    assert(!bf_state_set(s, BF_NONCE, &one, NULL, &invalid));
    assert(!bf_state_set(s, (BfSpace)55, &one, NULL, &one));
    assert(b.calls == 0);
    assert(bf_state_seed(s, BF_NONCE, &two, NULL, &invalid) == 0);
    assert(bf_state_seed(s, BF_NONCE, &two, NULL, &two));
    assert(!bf_state_seed(s, BF_NONCE, &two, NULL, &one));
    b.fail = 1;
    assert(!bf_state_set(s, BF_STORAGE, &one, &zero, &one));
    b.fail = 2;
    assert(!bf_state_get(s, BF_STORAGE, &one, &zero, &f));
    b.fail = 3;
    assert(!bf_state_get(s, BF_STORAGE, &one, &zero, &f));
    assert(f.limb[0] == 1 && b.calls == 3);
    assert(bf_state_reads(s, stop, &n) && n == 0);
    b.fail = 0;
    assert(bf_state_begin(s));
    assert(!bf_state_seed(s, BF_NONCE, &one, NULL, &two));
    assert(bf_state_set(s, BF_STORAGE, &one, &zero, &one));
    assert(bf_state_get(s, BF_DECLARED, &wide, NULL, &f));
    assert(bf_state_rollback(s));
    assert(bf_state_get(s, BF_STORAGE, &one, &zero, &f));
    assert(f.limb[0] == 2 && b.calls == 5);
    assert(bf_state_set(s, BF_STORAGE, &one, &zero, &zero));
    assert(!bf_state_diff(s, 0, stop, &n) && n == 1);
    assert(bf_state_reads(s, visit_leaf, &b));
    assert(b.visits[BF_DECLARED] == 1 && b.visits[BF_STORAGE] == 1);
    assert(!b.visits[BF_COMPILED_HASH] && !b.visits[BF_NONCE]);
    memset(b.visits, 0, sizeof(b.visits));
    b.fail = 1;
    assert(!bf_state_os_reads(s, stop, &n) && n == 1);
    b.fail = 0;
    assert(bf_state_os_reads(s, visit_leaf, &b));
    assert(!b.visits[BF_DECLARED] && b.visits[BF_STORAGE] == 1);
    assert(b.visits[BF_COMPILED_HASH] == 1 && b.visits[BF_NONCE] == 1);
    assert(b.visits[BF_CLASS_HASH] == 1 && b.calls == 9);
    assert(bf_state_counts(s, 0, &d) && !d.allocated && d.storage_updates == 1);
    bf_state_destroy(s);
    bf_state_destroy(NULL);
}

static void hydration_retry(void)
{
    Backend b;
    BfState *s;
    Felt other = one, key = zero, value;
    int i;
    other.limb[3] = 1;
    memset(&b, 0, sizeof b);
    s = b.s = bf_state_create(reader, &b);
    assert(s);
    assert(bf_state_seed(s, BF_NONCE, &one, NULL, &two));
    assert(bf_state_seed(s, BF_CLASS_HASH, &other, NULL, &two));
    for (i = 0; i < 22; ++i) {
        key.limb[0] = (unsigned long)i;
        assert(bf_state_get(s, BF_STORAGE, i == 21 ? &other : &one, &key, &value));
    }
    /* Grow while filling metadata, fail before export, then retry.
     * Distinct high limbs must not share a hydration decision. */
    b.fail = 1;
    assert(!bf_state_os_reads(s, visit_leaf, &b) && b.calls == 23);
    for (i = 0; i < 5; ++i) assert(!b.visits[i]);
    b.fail = 0;
    for (i = 1; i <= 2; ++i) {
        assert(bf_state_os_reads(s, visit_leaf, &b) && b.calls == 25);
        assert(b.visits[BF_STORAGE] == 22*i);
        assert(b.visits[BF_NONCE] == 2*i && b.visits[BF_CLASS_HASH] == 2*i);
    }
    bf_state_destroy(s);
}

static void fee_changes(void)
{
    BfState *s = bf_state_create(NULL, NULL);
    BfCounts d;
    const Felt token = {{0x17, 0, 0, 0}};
    assert(s && bf_state_begin(s));
    assert(bf_state_set(s, BF_STORAGE, &one, &two, &one));
    assert(bf_state_set(s, BF_CLASS_HASH, &one, NULL, &one));
    assert(bf_state_set(s, BF_NONCE, &two, NULL, &one));
    assert(bf_state_set(s, BF_COMPILED_HASH, &wide, NULL, &two));
    assert(bf_state_set(s, BF_STORAGE, &two, &two, &zero));
    assert(bf_state_fee_counts(s, 1, &token, NULL, &d));
    assert(d.storage_updates == 1 && d.allocated == 1 && d.class_updates == 1);
    assert(d.compiled_updates == 1 && d.modified_contracts == 2);
    /* Another contract using the same slot does not pay for this slot. */
    assert(bf_state_fee_counts(s, 1, &token, &two, &d));
    assert(d.storage_updates == 2 && d.allocated == 1);
    assert(bf_state_begin(s));
    assert(bf_state_set(s, BF_STORAGE, &token, &two, &one));
    assert(bf_state_fee_counts(s, 1, &token, &two, &d));
    assert(d.storage_updates == 2 && d.allocated == 2 && d.modified_contracts == 2);
    assert(bf_state_counts(s, 1, &d) && d.modified_contracts == 3);
    assert(bf_state_commit(s) && bf_state_commit(s));
    assert(bf_state_begin(s));
    assert(bf_state_set(s, BF_STORAGE, &token, &two, &zero));
    assert(bf_state_set(s, BF_STORAGE, &one, &two, &two));
    assert(bf_state_counts(s, 1, &d) && d.storage_updates == 2 && !d.allocated);
    assert(bf_state_counts(s, 0, &d) && d.storage_updates == 1 && d.allocated == 1);
    assert(bf_state_rollback(s));
    assert(bf_state_counts(s, 0, &d) && d.storage_updates == 2 && d.allocated == 2);
    bf_state_destroy(s);
}

/* Independent snapshot model: no hash index, journal or shared count code.
 * Every leaf has the same low address bits. Slots differ in a high limb. */
#define CONTRACTS 41
#define WIDTH 7
#define LEAVES (CONTRACTS * WIDTH)
#define DEPTH 40
static unsigned long value[DEPTH + 2][LEAVES];
static Felt addresses[CONTRACTS], keys[3];
static const BfSpace spaces[WIDTH] = {
    BF_STORAGE, BF_STORAGE, BF_STORAGE, BF_NONCE, BF_CLASS_HASH,
    BF_COMPILED_HASH, BF_DECLARED
};

typedef struct {
    unsigned long *base, *current;
    int seen[LEAVES];
} Expected;

static int check_leaf(void *ctx, BfSpace space, const Felt *a,
                      const Felt *key, const Felt *before, const Felt *after)
{
    Expected *e = ctx;
    size_t i, j;
    assert(a->limb[2] < CONTRACTS);
    assert(!memcmp(a, &addresses[a->limb[2]], sizeof(*a)));
    j = space == BF_STORAGE ? key->limb[3] : (size_t)space + 2;
    assert(j < WIDTH && spaces[j] == space);
    if (key) assert(!memcmp(key, &keys[j], sizeof(*key)));
    i = a->limb[2] * WIDTH + j;
    assert(!e->seen[i] && e->base[i] != e->current[i]);
    assert(before->limb[0] == e->base[i] && after->limb[0] == e->current[i]);
    e->seen[i] = 1;
    return 1;
}

static void compare(BfState *s, size_t depth, size_t level)
{
    Expected e;
    BfCounts actual, d;
    size_t i, prev = CONTRACTS;
    memset(&e, 0, sizeof(e));
    memset(&d, 0, sizeof(d));
    e.base = value[level];
    e.current = value[depth + 1];
    assert(bf_state_depth(s) == depth);
    assert(bf_state_diff(s, level, check_leaf, &e));
    for (i = 0; i < LEAVES; i++) {
        BfSpace space = spaces[i % WIDTH];
        assert(e.seen[i] == (e.base[i] != e.current[i]));
        if (!e.seen[i]) continue;
        if (space == BF_STORAGE) {
            d.storage_updates++;
            d.allocated += !e.base[i];
        }
        d.class_updates += space == BF_CLASS_HASH;
        d.nonce_updates += space == BF_NONCE;
        d.compiled_updates += space == BF_COMPILED_HASH;
        d.declared += space == BF_DECLARED;
        if (space <= BF_CLASS_HASH && i / WIDTH != prev) {
            d.modified_contracts++;
            prev = i / WIDTH;
        }
    }
    assert(bf_state_counts(s, level, &actual));
    assert(!memcmp(&actual, &d, sizeof(d)));
}

static size_t draw(size_t limit)
{
    static unsigned long v = 23717481;
    v ^= v << 13;
    v ^= v >> 7;
    v ^= v << 17;
    return v % limit;
}

static void model(void)
{
    size_t i, j, depth = 0;
    BfState *s = bf_state_create(NULL, NULL);
    assert(s);
    for (i = 0; i < CONTRACTS; i++) {
        addresses[i] = one;
        addresses[i].limb[2] = i;
    }
    for (j = 0; j < 3; j++) keys[j].limb[3] = j;
    for (i = 0; i < 100000; i++) {
        size_t op = draw(10);
        if (op < 2 && depth < DEPTH) {
            assert(bf_state_begin(s));
            memcpy(value[depth + 2], value[depth + 1], sizeof(value[0]));
            depth++;
        } else if (depth && op == 2) {
            assert(bf_state_commit(s));
            memcpy(value[depth], value[depth + 1], sizeof(value[0]));
            depth--;
        } else if (depth && op == 3) {
            assert(bf_state_rollback(s));
            depth--;
        } else {
            size_t k = draw(LEAVES);
            const Felt *a = &addresses[k / WIDTH];
            const Felt *key = k % WIDTH < 3 ? &keys[k % WIDTH] : NULL;
            BfSpace space = spaces[k % WIDTH];
            Felt f = zero;
            assert(bf_state_get(s, space, a, key, &f));
            assert(f.limb[0] == value[depth + 1][k]);
            f.limb[0] = draw(space == BF_DECLARED ? 2 : 5);
            assert(bf_state_set(s, space, a, key, &f));
            value[depth + 1][k] = f.limb[0];
        }
        if (i % 43 == 0) {
            compare(s, depth, draw(depth + 1));
            compare(s, depth, 0);
        }
    }
    for (i = 0; i <= depth; i++) compare(s, depth, i);
    bf_state_destroy(s);
}

static int compressed_leaf(void *ctx, BfSpace space, const Felt *a,
                           const Felt *key, const Felt *old, const Felt *value)
{
    int *n = ctx;
    unsigned long addr = a->limb[0];
    (void)old;
    (void)value;
    if (space == BF_NONCE) assert(addr == 0x80);
    else if (space == BF_CLASS_HASH) assert(addr == 0x85);
    else if (space == BF_COMPILED_HASH) assert(addr == 0x202);
    else if (addr == 0x84)
        assert(key->limb[0] >= 0x81 && key->limb[0] <= 0x83);
    else if (addr == 15) assert(key->limb[0] == 0x301);
    else assert(addr == 2);
    ++*n;
    return 1;
}

static void aliases_and_system(void)
{
    /* Blockifier stateful_compression_test::test_iterate_aliases. */
    static const unsigned long order[] = {0x200, 0x304, 0x307, 0x309, 0x201, 0x202, 0};
    BfState *s = bf_state_create(NULL, NULL);
    Felt a = {{0x201, 0, 0, 0}}, k = {{0x307, 0, 0, 0}}, out;
    int n = 0;
    size_t i;
    assert(s && bf_state_begin(s));
    assert(bf_state_preprocess(s, 9, NULL));
    assert(!bf_state_preprocess(s, 10, NULL));
    assert(bf_state_preprocess(s, 10, &one));
    assert(bf_state_preprocess(s, 10, &one));
    assert(bf_state_get(s, BF_STORAGE, &one, &zero, &out) && out.limb[0] == 1);
    assert(bf_state_rollback(s));
    assert(bf_state_set(s, BF_STORAGE, &a, &k, &one));
    k.limb[0] = 0x309;
    assert(bf_state_set(s, BF_STORAGE, &a, &k, &two));
    k.limb[0] = 0x304;
    assert(bf_state_set(s, BF_STORAGE, &a, &k, &one));
    k.limb[0] = 0x301;
    a.limb[0] = 15;
    assert(bf_state_set(s, BF_STORAGE, &a, &k, &one));
    a.limb[0] = 0x202;
    assert(bf_state_set(s, BF_CLASS_HASH, &a, NULL, &one));
    assert(bf_state_set(s, BF_COMPILED_HASH, &a, NULL, &two));
    a.limb[0] = 0x200;
    assert(bf_state_set(s, BF_NONCE, &a, NULL, &one));
    assert(!bf_state_compressed_diff(s, compressed_leaf, &n) && n == 0);
    assert(bf_state_begin(s) && bf_state_allocate_aliases(s));
    assert(bf_state_allocate_aliases(s)); /* repeated allocation is idempotent */
    for (i = 0; i < sizeof(order) / sizeof(order[0]); ++i) {
        k.limb[0] = order[i];
        assert(bf_state_get(s, BF_STORAGE, &two, &k, &out));
        assert(out.limb[0] == 128 + i);
    }
    assert(bf_state_compressed_diff(s, compressed_leaf, &n) && n == 14);
    assert(bf_state_rollback(s));
    assert(bf_state_get(s, BF_STORAGE, &two, &zero, &out) && !out.limb[0]);
    bf_state_destroy(s);
}

/* Across the 0.13.4 boundary, compare every old/validated/executed triple,
 * including a transient write within each phase and an outer savepoint. */
static void phase_fees(void)
{
    const Felt *const values[] = {&zero,&one,&two};
    BfCounts d;
    BfState *s;
    unsigned long a,b,c,changed;
    for (a = 0; a < 3; ++a) for (b = 0; b < 3; ++b) for (c = 0; c < 3; ++c) {
        s = bf_state_create(NULL,NULL);
        assert(s && bf_state_begin(s));
        assert(bf_state_set(s,BF_STORAGE,&one,&zero,values[a]));
        assert(bf_state_begin(s));
        assert(bf_state_set(s,BF_STORAGE,&one,&zero,&two));
        assert(bf_state_set(s,BF_STORAGE,&one,&zero,values[b]));
        assert(!bf_split_fee_counts(s,2,&two,&one,&d));
        assert(bf_state_begin(s));
        assert(bf_state_set(s,BF_STORAGE,&one,&zero,&one));
        assert(bf_state_set(s,BF_STORAGE,&one,&zero,values[c]));
        assert(bf_split_fee_counts(s,2,&two,&one,&d));
        changed = a != b || b != c;
        assert(d.storage_updates == 1+changed && d.modified_contracts == changed);
        assert(d.allocated == (unsigned long)((!a && b) || (!b && c)));
        assert(bf_state_fee_counts(s,2,&two,&one,&d));
        changed = a != c;
        assert(d.storage_updates == 1+changed && d.modified_contracts == changed);
        assert(d.allocated == (unsigned long)(!a && c));
        assert(bf_state_rollback(s) && bf_state_rollback(s) && bf_state_rollback(s));
        bf_state_destroy(s);
    }
}

int main(void)
{
    aliases_and_system();
    backing_and_boundaries();
    hydration_retry();
    fee_changes();
    phase_fees();
    model();
    return 0;
}
