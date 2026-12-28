/* Publication into a table that has to grow, and the reads for the OS when the host
 * fails between them. state.c is included as it is, with its hash and its probes. Only
 * the allocator is replaced: it can refuse, and it spoils the memory that it takes back. */
#include <stdlib.h>
#include <string.h>

extern unsigned long nondet_word(void);
static void *new_buckets(size_t n, size_t width);
static void *new_cells(void *old, size_t size);
static void take_back(void *old);
#define calloc new_buckets
#define realloc new_cells
#define free take_back
#include "state.c"
#undef calloc
#undef realloc
#undef free

static int below_prime(const Felt *a)
{
    const unsigned long top = 0x0800000000000011UL;
    return a->limb[3] < top || (a->limb[3] == top && !a->limb[2] && !a->limb[1] && !a->limb[0]);
}

/* felt.c is proven elsewhere. Every felt here is valid, which this checks. The answer is
 * then a constant, and CBMC need not follow a refusal that cannot happen. */
int felt_valid(const Felt *a)
{
    __CPROVER_assert(below_prime(a),"only valid felts arrive");
    return 1;
}

static Felt any_felt(void)
{
    Felt x;
    x.limb[0] = nondet_word();
    x.limb[1] = nondet_word();
    x.limb[2] = nondet_word();
    x.limb[3] = nondet_word();
    __CPROVER_assume(below_prime(&x));
    return x;
}

static int alike(Felt x, Felt y)
{
    return !((x.limb[0]^y.limb[0]) | (x.limb[1]^y.limb[1]) |
             (x.limb[2]^y.limb[2]) | (x.limb[3]^y.limb[3]));
}

/* A table of four buckets is full with three cells. The next one makes it eight. */
static Cell cells[3], larger[6];
static size_t buckets[4], wider[8];
static int returned;
/* What the allocator refuses: 0 nothing, 1 the buckets, 2 the cells. One run for each,
 * so that the size of the table is a constant for CBMC. */
#ifndef REFUSE
#define REFUSE 0
#endif

static void *new_buckets(size_t n, size_t width)
{
    size_t i;
    __CPROVER_assert(n == 8 && width == sizeof(size_t),"twice the buckets");
    if (REFUSE == 1) return NULL;
    for (i = 0; i < 8; ++i) wider[i] = 0;
    return wider;
}

static void *new_cells(void *old, size_t size)
{
    size_t i;
    __CPROVER_assert(old == (void *)cells && size == sizeof larger,"three quarters of the buckets");
    if (REFUSE == 2) return NULL;
    for (i = 0; i < 3; ++i) {
        larger[i] = cells[i];
        cells[i].value = any_felt();
        cells[i].last = nondet_word();
    }
    return larger;
}

static void take_back(void *old)
{
    __CPROVER_assert(old == (void *)(REFUSE == 2 ? wider : buckets),"exactly the table that is not used");
    ++returned;
}

/* One contract. The slots differ in the highest limb only, and all four begin at the
 * last bucket before the growth. After it, three of them do, and the third leaf that was
 * there moves away: the free place that was found for the new leaf is not its place. */
static const unsigned long slots[4] = {4, 15, 6, 24};

static Cell leaf(size_t i)
{
    Cell c = {0};
    c.address.limb[0] = 7;
    c.key.limb[3] = slots[i];
    return c;
}

static Felt read_leaf(BfState *s, size_t i)
{
    Cell c = leaf(i);
    Felt v;
    __CPROVER_assert(bf_overlay_read(s,BF_STORAGE,&c.address,&c.key,&v) == 1,"no host is asked");
    return v;
}

void grown(void)
{
    BfState parent = {0}, local = {0};
    Cell reads[2] = {0};
    Undo undo[4] = {0}, writes[2] = {0};
    size_t mark = 0, i;
    Felt initial[3], value[3], fresh = any_felt(), first = any_felt(), second = any_felt();
    int seen = nondet_word() & 1, ok, old_write, new_write;
    parent.capacity = 4;
    parent.buckets = buckets;
    parent.cells = cells;
    parent.undo = undo;
    parent.undo_capacity = 4;
    parent.marks = &mark;
    parent.depth = 1;
    for (i = 0; i < 3; ++i) {
        cells[i] = leaf(i);
        cells[i].initial = initial[i] = any_felt();
        cells[i].value = value[i] = any_felt();
        cells[i].touched = i != 1 || seen;
        buckets[probe(&parent,BF_STORAGE,&cells[i].address,&cells[i].key)] = i+1;
        parent.used = i+1;
    }
    /* The overlay read and wrote the second leaf, then one that the parent lacks. */
    reads[0] = leaf(1);
    reads[1] = leaf(3);
    reads[0].initial = value[1];
    reads[1].initial = fresh;
    reads[0].value = first;
    reads[1].value = second;
    reads[0].touched = reads[1].touched = 1;
    reads[0].last = 1;
    reads[1].last = 2;
    writes[0].old = value[1];
    writes[1].old = fresh;
    writes[1].cell = 1;
    local.cells = reads;
    local.used = 2;
    local.undo = writes;
    local.length = 2;
    old_write = !alike(first,value[1]);
    new_write = !alike(second,fresh);

    ok = bf_overlay_publish(&parent,&local);
    __CPROVER_assert(ok == !REFUSE,"fails exactly without memory");
#if defined HINT_COVER && REFUSE
    __CPROVER_cover(!ok && old_write && !seen);
#elif defined HINT_COVER
    __CPROVER_cover(ok && old_write && new_write);
    __CPROVER_cover(ok && new_write && second.limb[0] == fresh.limb[0] &&
                    second.limb[1] == fresh.limb[1] && second.limb[2] == fresh.limb[2]);
    __CPROVER_cover(ok && !old_write && !new_write && !seen);
#endif
    if (!ok) {
        /* The caller discards the candidate. The table is still whole. */
        __CPROVER_assert(parent.used == 3 && parent.capacity == 4 && !parent.length &&
                         parent.cells == cells && parent.buckets == buckets,"the old table stays");
        for (i = 0; i < 3; ++i)
            __CPROVER_assert(alike(read_leaf(&parent,i),value[i]),"values after a refusal");
        return;
    }
    __CPROVER_assert(returned == 1 && parent.used == 4 && parent.capacity == 8 &&
                     parent.cells == larger && parent.buckets == wider,"one growth");
    __CPROVER_assert(alike(read_leaf(&parent,0),value[0]) && alike(read_leaf(&parent,1),first) &&
                     alike(read_leaf(&parent,2),value[2]) && alike(read_leaf(&parent,3),second),
                     "each leaf by its key");
    __CPROVER_assert(larger[0].touched && larger[1].touched && larger[2].touched &&
                     larger[3].touched,"reads of the overlay count");
    __CPROVER_assert(alike(larger[1].initial,initial[1]) && alike(larger[3].initial,fresh),
                     "the values before the block");
    __CPROVER_assert(parent.length == (size_t)(old_write+new_write),"one undo per change");
    ok = bf_state_rollback(&parent);
    __CPROVER_assert(ok && !parent.depth && !parent.length,"the savepoint closes");
    __CPROVER_assert(alike(read_leaf(&parent,0),value[0]) && alike(read_leaf(&parent,1),value[1]) &&
                     alike(read_leaf(&parent,2),value[2]) && alike(read_leaf(&parent,3),fresh),
                     "every limb returns");
    __CPROVER_assert(!larger[1].last && !larger[3].last && larger[1].touched && larger[3].touched &&
                     parent.used == 4,"the reads stay");
}

/* A touched slot needs the class hash and the nonce of its contract. The host fails at
 * read number FAIL, after it wrote something into the answer. 2 is no failure. */
#ifndef FAIL
#define FAIL 0
#endif
static Felt slot, nonce, hash;
static unsigned asked, visits;
static int right = 1;

static int host(void *ctx, BfSpace space, const Felt *a, const Felt *key, Felt *out)
{
    (void)ctx;
    (void)a;
    (void)key;
    if (asked++ == FAIL) {
        *out = any_felt();
        return 0;
    }
    *out = space == BF_NONCE ? nonce : hash;
    return space == BF_NONCE || space == BF_CLASS_HASH;
}

static int visit(void *ctx, BfSpace space, const Felt *a, const Felt *key,
                 const Felt *before, const Felt *after)
{
    const Felt *want = space == BF_STORAGE ? &slot : space == BF_NONCE ? &nonce : &hash;
    (void)ctx;
    (void)a;
    right &= alike(*want,*before) && alike(*want,*after) && (key != NULL) == (space == BF_STORAGE);
    visits += space == BF_STORAGE ? 1 : space == BF_NONCE ? 16 : space == BF_CLASS_HASH ? 256 : 4096;
    return 1;
}

void witness(void)
{
    static Cell table[6];
    static size_t index[8];
    BfState s = {0};
    int ok;
    slot = any_felt();
    nonce = any_felt();
    hash = any_felt();
    s.read = host;
    s.capacity = 8;
    s.cells = table;
    s.buckets = index;
    s.used = 1;
    table[0] = leaf(0);
    table[0].initial = slot;
    table[0].value = any_felt();
    table[0].touched = 1;
    index[probe(&s,BF_STORAGE,&table[0].address,&table[0].key)] = 1;
    ok = bf_state_os_reads(&s,visit,NULL);
    __CPROVER_assert(ok == (FAIL == 2),"a failed read fails the call");
    __CPROVER_assert(ok || !visits,"no part of the witness escapes");
    __CPROVER_assert(s.used == 1+FAIL && !s.busy && !s.length,"no cell for the failed read");
    if (!ok) ok = bf_state_os_reads(&s,visit,NULL);
    __CPROVER_assert(ok && visits == 1+16+256 && right,"then each read once with its value");
    __CPROVER_assert(s.used == 3 && asked == 2+(FAIL != 2),"nothing is read twice");
#ifdef HINT_COVER
    __CPROVER_cover(ok && !alike(table[0].value,slot) && nonce.limb[3] && !hash.limb[0]);
#endif
}
