/* Model the occupied portion of each table. Include the production
 * implementation to expose the private layout to the harness. */
#include "state.c"

extern unsigned long nondet_word(void);

static Felt symbolic(void)
{
    Felt x;
    x.limb[0] = nondet_word();
    x.limb[1] = nondet_word();
    x.limb[2] = nondet_word();
    x.limb[3] = nondet_word();
    return x;
}

/* Deliberately independent of state.c's equal(). No reduction into the
 * field is needed. Every bit pattern is allowed for comparisons. */
static int identical(const Felt *a, const Felt *b)
{
    return !((a->limb[0] ^ b->limb[0]) | (a->limb[1] ^ b->limb[1]) |
             (a->limb[2] ^ b->limb[2]) | (a->limb[3] ^ b->limb[3]));
}

/* A storage read absent in the parent must continue to use the pinned
 * snapshot, even if the initial probe hits an unrelated cached address. */
void absent(void)
{
    BfState parent = {0}, local = {0};
    Cell p = {0}, q = {0};
    size_t buckets[32] = {0};
    parent.cells = &p;
    parent.buckets = buckets;
    parent.used = 1;
    parent.capacity = 32;
    p.address = symbolic();
    p.key = symbolic();
    p.value = symbolic();
    /* The occupied bucket may be anywhere, a superset of the states
     * reachable when insertion starts at the key's actual hash. */
    buckets[nondet_word() % 32] = 1;
    q.address = symbolic();
    q.key = symbolic();
    q.initial = symbolic();
    q.value = symbolic();
    __CPROVER_assume(!identical(&p.address,&q.address) || !identical(&p.key,&q.key));
    local.cells = &q;
    local.used = 1;
    __CPROVER_assert(bf_overlay_current(&parent,&local) == 1,"unrelated key accepts");
}

/* Both parent leaves and the absent read start their probe at the final
 * bucket. Inserting in dense order places leaf 1 at bucket 0. */
#ifndef CAPACITY
#define CAPACITY 128
#endif

static size_t first(const Cell *c)
{
    const Felt *key = c->space == BF_STORAGE ? &c->key : NULL;
    return index_of(c->space,&c->address,key,CAPACITY-1);
}

void collision(void)
{
    BfState parent = {0}, local = {0};
    Cell cells[2] = {0}, reads[3] = {0};
    size_t buckets[CAPACITY] = {0};
    size_t any = nondet_word() % CAPACITY;
    int expected, actual;
    parent.cells = cells;
    parent.buckets = buckets;
    parent.capacity = CAPACITY;
    parent.used = 2;
#ifdef NONCE
    cells[0].space = cells[1].space = BF_NONCE;
    cells[0].address.limb[3] = 17913;
    cells[1].address.limb[3] = 362;
    reads[1].space = BF_CLASS_HASH;
    reads[1].address = cells[0].address;
#else
    cells[0].address.limb[0] = cells[1].address.limb[0] = 7;
    cells[0].key.limb[3] = 24;
    cells[1].key.limb[3] = 54;
    reads[1].address = cells[0].address;
    reads[1].key.limb[3] = 71;
#endif
    __CPROVER_assert(first(cells) == CAPACITY-1 && first(cells+1) == CAPACITY-1 &&
                     first(reads+1) == CAPACITY-1,"collision and wraparound");
    buckets[CAPACITY-1] = 1;
    buckets[0] = 2;
    cells[0].initial = symbolic();
    cells[1].initial = symbolic();
    cells[0].value = symbolic();
    cells[1].value = symbolic();
    local.used = 3;
    local.cells = reads;
    reads[0] = cells[0];
    reads[2] = cells[1];
    reads[0].initial = symbolic();
    reads[1].initial = symbolic();
    reads[2].initial = symbolic();
    reads[0].value = symbolic();
    reads[1].value = symbolic();
    /* The last read survives a rollback, but has no surviving write. */
    reads[2].value = reads[2].initial;
    expected = identical(&reads[0].initial,&cells[0].value) &&
               identical(&reads[2].initial,&cells[1].value);
    actual = bf_overlay_current(&parent,&local);
    __CPROVER_assert(actual == expected,"matches dense oracle");
#ifdef HINT_COVER
    __CPROVER_cover(actual && !identical(&reads[0].value,&reads[0].initial));
    __CPROVER_cover(!actual && identical(&reads[0].initial,&cells[0].value));
    __CPROVER_cover(!actual && identical(&reads[2].initial,&cells[1].value));
#endif

    /* Reuse this valid collision chain as a private overlay. */
    parent.depth = nondet_word();
    parent.length = nondet_word();
    bf_overlay_clear(&parent);
    __CPROVER_assert(!parent.used && !parent.depth && !parent.length,"empty overlay");
    __CPROVER_assert(parent.capacity == CAPACITY && parent.cells == cells &&
                     parent.buckets == buckets,"reuses table allocations");
    __CPROVER_assert(!buckets[any],"no stale bucket");
}
