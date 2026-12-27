/* The production savepoint implementation, entered after one outer
 * write and two inner writes. Key A has a record in both frames, key B
 * only in the inner frame. These values include exact cancellations. */
#include "state.c"

extern unsigned long nondet_word(void);
static Felt any_value(void)
{
    Felt x;
    x.limb[0] = nondet_word();
    x.limb[1] = nondet_word();
    x.limb[2] = nondet_word();
    x.limb[3] = nondet_word();
    return x;
}

static int same_word(Felt x, Felt y)
{
    return !((x.limb[0]^y.limb[0]) | (x.limb[1]^y.limb[1]) |
             (x.limb[2]^y.limb[2]) | (x.limb[3]^y.limb[3]));
}

void journal(void)
{
    BfState s = {0};
    Cell cells[2] = {0};
    Undo records[3] = {0};
    size_t marks[2] = {0,1};
    Felt a = any_value(), b = any_value(), x = any_value();
    Felt y = any_value(), z = any_value();
    int child = nondet_word() & 1;
    int keep_b = child && !same_word(b,z);
    Felt result_a = child ? y : x, result_b = child ? z : b;
    int ok;
    s.cells = cells;
    s.used = s.depth = 2;
    cells[1].key.limb[0] = 1;
    s.marks = marks;
    s.undo = records;
    s.length = 3;
    cells[0].value = y;
    cells[1].value = z;
    cells[0].last = 2;
    cells[1].last = 3;
    cells[0].touched = cells[1].touched = 1;
    records[0].old = a;
    records[1].old = x;
    records[1].prev = 1;
    records[2].cell = 1;
    records[2].old = b;
    ok = child ? bf_state_commit(&s) : bf_state_rollback(&s);
    __CPROVER_assert(ok && s.depth == 1 && s.length == 1U + keep_b,"child savepoint");
    __CPROVER_assert(same_word(cells[0].value,result_a) &&
                     same_word(cells[1].value,result_b),"child values");
    __CPROVER_assert(cells[0].last == 1 && records[0].cell == 0 &&
                     !records[0].prev && same_word(records[0].old,a),"original undo stays live");
    __CPROVER_assert(keep_b ? cells[1].last == 2 && records[1].cell == 1 &&
                     !records[1].prev && same_word(records[1].old,b) :
                     cells[1].last == 0,"compact promoted undo");
    __CPROVER_assert(cells[0].touched && cells[1].touched,"both reads survive rollback");
#ifdef HINT_COVER
    __CPROVER_cover(child && s.length == 2);
    __CPROVER_cover(!child && !same_word(x,y));
    __CPROVER_cover(child && s.length == 1 && !same_word(x,a));
#endif
}

/* Verify the parent independently at both possible journal lengths.
 * Separating the calls avoids relying on symbolic aliases across frames.
 * With one undo record B is unchanged. With two, both records may cancel. */
void parent_frame(void)
{
    BfState s = {0};
    Cell cells[2] = {0};
    Undo records[2] = {0};
    size_t mark = 0;
    Felt a = any_value(), b = any_value(), x = any_value();
#ifdef TWO
    Felt y = any_value();
#else
    Felt y = b;
#endif
    int outer = nondet_word() & 1;
    int keep_a = outer && !same_word(a,x);
    int keep_b = outer && !same_word(b,y);
    int ok;
    s.cells = cells;
    s.used = 2;
    cells[1].key.limb[0] = 1;
    s.depth = 1;
    s.marks = &mark;
    s.undo = records;
    cells[0].value = x;
    cells[1].value = y;
    cells[0].last = s.length = 1;
    cells[0].touched = cells[1].touched = 1;
    records[0].old = a;
#ifdef TWO
    cells[1].last = s.length = 2;
    records[1].cell = 1;
    records[1].old = b;
#endif
    ok = outer ? bf_state_commit(&s) : bf_state_rollback(&s);
    __CPROVER_assert(ok && !s.depth && cells[0].touched && cells[1].touched,
                     "parent savepoint preserves both reads");
    __CPROVER_assert(same_word(cells[0].value,outer ? x : a) &&
                     same_word(cells[1].value,outer ? y : b),"parent values");
    __CPROVER_assert(s.length == keep_a + keep_b,"only net writes remain");
    __CPROVER_assert(cells[0].last == keep_a && cells[1].last == (keep_b ? s.length : 0),
                     "live indices");
    __CPROVER_assert(!keep_a || (!records[0].cell && !records[0].prev &&
                     same_word(records[0].old,a)),"first undo targets A");
    __CPROVER_assert(!keep_b || (records[keep_a].cell == 1 && !records[keep_a].prev &&
                     same_word(records[keep_a].old,b)),"last undo targets B");
#ifdef HINT_COVER
    __CPROVER_cover(!outer && !same_word(a,x));
    __CPROVER_cover(outer && keep_a);
#ifdef TWO
    __CPROVER_cover(outer && keep_b && !keep_a);
    __CPROVER_cover(outer && keep_b && keep_a);
#endif
#endif
}

/* A read followed by rollback has no surviving writes. Seeding is not
 * itself a read. The ordered publisher must still promote this touch. */
void publish_seed(void)
{
    BfState parent = {0}, local = {0};
    Cell seed = {0}, read = {0};
    size_t buckets[32] = {0};
    Felt before = any_value(), current = any_value();
    int valid, ok;
    seed.address.limb[0] = 7;
    seed.key.limb[3] = 24;
    seed.initial = before;
    seed.value = current;
    read = seed;
    read.initial = any_value();
    read.value = read.initial;
    read.touched = 1;
    local.cells = &read;
    local.used = 1;
    parent.cells = &seed;
    parent.used = 1;
    parent.buckets = buckets;
    parent.capacity = 32;
    buckets[index_of(BF_STORAGE,&seed.address,&seed.key,31)] = 1;
    valid = bf_overlay_current(&parent,&local);
    __CPROVER_assert(!seed.touched && valid == same_word(current,read.initial),
                     "validation cannot publish a speculative dependency");
    if (valid) {
        ok = bf_overlay_publish(&parent,&local);
        __CPROVER_assert(ok && seed.touched && parent.used == 1 && !parent.length,
                         "accepted read touches an existing leaf once");
        __CPROVER_assert(same_word(seed.initial,before) && same_word(seed.value,current),
                         "a reverted write leaves both parent values unchanged");
    }
#ifdef HINT_COVER
    __CPROVER_cover(!valid && !seed.touched);
    __CPROVER_cover(valid && seed.touched && same_word(before,current));
    __CPROVER_cover(valid && seed.touched && !same_word(before,current));
#endif
}

/* Both measurements of one storage key can advance in either order.
 * Preserve their exact old stamps, including the repeat case. */
void membership(void)
{
    BfState s = {0};
    Cell c = {0};
    Undo u = {0};
    size_t buckets[32] = {0}, boundary = 0;
    unsigned first = nondet_word() & 1;
    unsigned long tx = nondet_word(), prev;
    Felt before = {{0,0,0,0}};
    int ok;
    __CPROVER_assume(tx > 0);
    before.limb[0] = nondet_word();
    before.limb[1] = nondet_word();
    c.value = before;
    s.cells = &c;
    s.buckets = buckets;
    s.capacity = 32;
    s.used = 1;
    s.undo = &u;
    s.undo_capacity = 1;
    s.marks = &boundary;
    s.depth = 1;
    buckets[index_of(BF_STORAGE,&c.address,&c.key,31)] = 1;
    ok = bf_state_stamp(&s,BF_STORAGE,&c.address,&c.key,first,tx,&prev);
    __CPROVER_assert(ok && prev == before.limb[first],"first stamp read");
    __CPROVER_assert(c.value.limb[first] == tx &&
                     c.value.limb[1-first] == before.limb[1-first],"update only one slot");
    ok = bf_state_stamp(&s,BF_STORAGE,&c.address,&c.key,1-first,tx,&prev);
    __CPROVER_assert(ok && prev == before.limb[1-first],"second stamp read");
    __CPROVER_assert(c.value.limb[0] == tx && c.value.limb[1] == tx &&
                     !c.value.limb[2] && !c.value.limb[3],"both stamps");
    __CPROVER_assert(s.length == (before.limb[0] != tx || before.limb[1] != tx),
                     "only one undo per changed key");
    ok = bf_state_rollback(&s);
    __CPROVER_assert(ok && !s.length && !c.last && same_word(c.value,before),
                     "admission refusal restores both stamps");
#ifdef HINT_COVER
    __CPROVER_cover(first && before.limb[0] == tx && before.limb[1] == tx);
    __CPROVER_cover(!first && before.limb[0] != tx && before.limb[1] != tx);
    __CPROVER_cover(before.limb[first] == tx && before.limb[1-first] == 0);
#endif
}
