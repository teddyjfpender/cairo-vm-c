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

/* The caller only lends its reader until completion. Reuse a table whose
 * live key must return a different value under the next parent. */
static int read_word(void *ctx, BfSpace space, const Felt *a, const Felt *k, Felt *out)
{
    (void)space;
    (void)a;
    (void)k;
    *out = *(const Felt *)ctx;
    return 1;
}

void rebind(void)
{
    BfState state = {0}, *slot = NULL, *active;
    Cell c = {0};
    size_t buckets[32] = {0};
    Felt previous = symbolic(), current = symbolic(), value;
    int ok;
    state.capacity = 32;
    state.buckets = buckets;
    state.cells = &c;
    state.used = 1;
    state.read = read_word;
    state.ctx = &previous;
    state.length = nondet_word();
    state.depth = nondet_word();
    c.touched = 1;
    c.initial = c.value = previous;
    buckets[index_of(BF_STORAGE,&c.address,&c.key,31)] = 1;
    bf_state_release(&slot,&state);
    __CPROVER_assert(slot == &state && !state.read && !state.ctx,
                     "the old parent cannot escape through the idle table");
    __CPROVER_assert(!state.used && !state.depth && !state.length,"all live ranges reset");
    active = bf_state_take(&slot,read_word,&current);
    __CPROVER_assert(active == &state && !slot,"one active owner");
    ok = bf_overlay_read(active,BF_STORAGE,&c.address,&c.key,&value);
    __CPROVER_assert(ok && identical(&value,&current),"fresh parent supplies the old key");
#ifdef HINT_COVER
    __CPROVER_cover(ok && !identical(&previous,&current));
    __CPROVER_cover(ok && identical(&previous,&current));
#endif
}

/* Three storage keys in insertion order. They collide at the last bucket,
 * so the two newest cells are displaced across the wraparound. */
static void chain(BfState *s, Cell *cells, size_t *buckets)
{
    s->cells = cells;
    s->buckets = buckets;
    s->capacity = CAPACITY;
    s->used = 3;
    cells[0].address.limb[0] = cells[1].address.limb[0] = cells[2].address.limb[0] = 7;
    cells[0].key.limb[3] = 24;
    cells[1].key.limb[3] = 54;
    cells[2].key.limb[3] = 71;
    cells[0].touched = cells[1].touched = cells[2].touched = 1;
    buckets[CAPACITY-1] = 1;
    buckets[0] = 2;
    buckets[1] = 3;
}

/* Independent oracle: compare the *sets* of validation and execution
 * observations, without scanning for the first conflicting read. */
void phase(void)
{
    BfState parent = {0}, local = {0};
    Cell cells[3] = {0}, reads[3] = {0};
    size_t buckets[CAPACITY] = {0};
    size_t i, keep = nondet_word() % 4;
    unsigned long saved = nondet_word(), tag = saved, tags[3];
    int a, b, c, valid;
    BfTurn turn, tagged;
    chain(&parent,cells,buckets);
    __CPROVER_assert(first(cells) == CAPACITY-1 && first(cells+1) == CAPACITY-1 &&
                     first(cells+2) == CAPACITY-1,"three-way collision");
    for (i = 0; i < 3; ++i) {
        tags[i] = bf_read_tag(BF_STORAGE,&cells[i].address,&cells[i].key);
        cells[i].value = symbolic();
        reads[i] = cells[i];
        reads[i].initial = symbolic();
        reads[i].value = symbolic();
    }
    local.cells = reads;
    local.used = 3;
    a = identical(&cells[0].value,&reads[0].initial);
    b = identical(&cells[1].value,&reads[1].initial);
    c = identical(&cells[2].value,&reads[2].initial);
    valid = keep && a && (keep < 2 || b) && (keep < 3 || c);
    turn = bf_overlay_check(&parent,&local,keep);
    __CPROVER_assert(turn == (a && b && c ? BF_CURRENT :
                     valid ? BF_RETRY_EXECUTE : BF_RESTART),"reuse exactly a current prefix");
    /* These keys collide in the probe and hot-key tables. Their full
     * tags differ, so every incorrect choice of a stale key is observable. */
    __CPROVER_assert(tags[0] && tags[1] && tags[2] &&
                     tags[0] != tags[1] && tags[0] != tags[2] && tags[1] != tags[2] &&
                     tags[0] % BF_HOT == tags[1] % BF_HOT && tags[1] % BF_HOT == tags[2] % BF_HOT,
                     "three distinct nonzero tags share one slot");
    tagged = bf_overlay_conflict(&parent,&local,keep,&tag);
    __CPROVER_assert(tagged == turn,"observing the tag preserves the decision");
    __CPROVER_assert(tag == (!a ? tags[0] : !b ? tags[1] : !c ? tags[2] : saved),
                     "only the first stale key changes the tag");
#ifdef HINT_COVER
    __CPROVER_cover(turn == BF_CURRENT && !identical(&reads[0].initial,&reads[0].value));
    __CPROVER_cover(turn == BF_CURRENT && saved == 0 && tag == 0);
    __CPROVER_cover(!a && !b && !c && tag == tags[0]);
    __CPROVER_cover(turn == BF_RESTART && keep == 0 && a && b && !c);
    __CPROVER_cover(turn == BF_RESTART && keep == 2 && a && !b && !c);
    __CPROVER_cover(turn == BF_RESTART && keep == 3 && a && b && !c);
    __CPROVER_cover(turn == BF_RETRY_EXECUTE && keep == 2 && !c);
    __CPROVER_cover(turn == BF_RETRY_EXECUTE && keep == 1 && b && !c);
#endif
}

/* On a table with no live undo, quantify over the full size_t cut and
 * the inspected bucket independently of the two framed cases below. */
void cuts(void)
{
    BfState s = {0};
    Cell cells[3] = {0};
    size_t buckets[CAPACITY] = {0};
    size_t keep = nondet_word(), any = nondet_word() % CAPACITY;
    size_t retained = keep > 3 ? 3 : keep;
    int ok;
    chain(&s,cells,buckets);
    ok = bf_overlay_discard_suffix(&s,keep);
    __CPROVER_assert(ok == (keep <= 3) && bf_overlay_size(&s) == retained,"all boundaries");
    __CPROVER_assert(buckets[any] == (any == CAPACITY-1 && retained ? 1 :
                    any == 0 && retained >= 2 ? 2 : any == 1 && retained == 3 ? 3 : 0),
                    "exact surviving buckets");
#ifdef HINT_COVER
    __CPROVER_cover(ok && keep == 0);
    __CPROVER_cover(ok && keep == 1);
    __CPROVER_cover(ok && keep == 2);
    __CPROVER_cover(ok && keep == 3);
    __CPROVER_cover(!ok && keep == (size_t)-1);
#endif
}

/* Validation wrote A. Execution overwrote A, read B, and wrote C. Roll
 * execution back before forgetting B and C. If B was already known at
 * validation, retain B too. The outer undo of A must remain usable. */
void discard(void)
{
    BfState s = {0};
    Cell cells[3] = {0};
    size_t buckets[CAPACITY] = {0}, marks[2] = {0,1};
    Undo undo[3] = {0};
    Felt initial = symbolic(), validated = symbolic(), fresh = symbolic(), answer;
    size_t any = nondet_word() % CAPACITY;
    /* Split the two boundaries so every probe of the production hash
     * has a concrete key. The values and inspected bucket stay symbolic. */
#ifdef TWO
    const size_t keep = 2;
#else
    const size_t keep = 1;
#endif
    int ok;
    chain(&s,cells,buckets);
    s.read = read_word;
    s.ctx = &fresh;
    s.undo = undo;
    s.marks = marks;
    s.length = 3;
    s.depth = 2;
    cells[0].initial = initial;
    cells[0].value = symbolic();
    cells[0].last = 2;
    cells[1].initial = cells[1].value = symbolic();
    cells[2].initial = symbolic();
    cells[2].value = symbolic();
    cells[2].last = 3;
    undo[0].old = initial;
    undo[1].old = validated;
    undo[1].prev = 1;
    undo[2].cell = 2;
    undo[2].old = cells[2].initial;

    ok = bf_overlay_discard_suffix(&s,keep);
    __CPROVER_assert(!ok && bf_overlay_size(&s) == 3 && buckets[CAPACITY-1] == 1 &&
                     buckets[0] == 2 && buckets[1] == 3,"no removal with a live suffix undo");
    ok = bf_state_rollback(&s);
    __CPROVER_assert(ok && !cells[2].last && s.depth == 1 && s.length == 1,
                     "execution rollback discharges suffix undo");
    ok = bf_overlay_discard_suffix(&s,keep);
    __CPROVER_assert(ok && bf_overlay_size(&s) == keep && s.length == 1 && s.depth == 1 &&
                     cells[0].last == 1 && cells[0].touched &&
                     identical(&cells[0].initial,&initial) && identical(&cells[0].value,&validated),
                     "keep validation value, dependency and undo");
    __CPROVER_assert(buckets[any] == (any == CAPACITY-1 ? 1 :
                     keep == 2 && any == 0 ? 2 : 0),"exact surviving probe chain");
    ok = bf_overlay_read(&s,BF_STORAGE,&cells[1].address,&cells[1].key,&answer);
    __CPROVER_assert(ok && identical(&answer,keep == 2 ? &cells[1].initial : &fresh),
                     "only a validation read is cached");
    ok = bf_overlay_read(&s,BF_STORAGE,&cells[2].address,&cells[2].key,&answer);
    __CPROVER_assert(ok && identical(&answer,&fresh),"discarded write gets the new parent value");
    ok = bf_state_rollback(&s);
    __CPROVER_assert(ok && !s.depth && !s.length && !cells[0].last &&
                     identical(&cells[0].value,&initial),"outer rollback still restores A");
    ok = bf_overlay_discard_suffix(&s,keep+1);
    __CPROVER_assert(!ok && bf_overlay_size(&s) == keep,"oversize boundary refused");
    s.busy = 1;
    ok = bf_overlay_discard_suffix(&s,0);
    __CPROVER_assert(!ok && bf_overlay_size(&s) == keep && buckets[CAPACITY-1] == 1,
                     "busy table refused");
#ifdef HINT_COVER
    __CPROVER_cover(!identical(&cells[1].initial,&fresh));
    __CPROVER_cover(!identical(&initial,&validated) && !identical(&cells[2].initial,&fresh));
#endif
}
