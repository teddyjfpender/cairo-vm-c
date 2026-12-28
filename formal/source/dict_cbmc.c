/* Source checks, compiled only by CBMC. The production dictionary, memory,
 * hint commit and felt readers run without replacement functions. */
#include <assert.h>
#include "../../src/dict.c"

extern unsigned long nondet_word(void);
extern _Bool nondet_bool(void);

static Felt any_key(void)
{
    Felt k;
    k.limb[0] = nondet_word();
    k.limb[1] = nondet_word();
    k.limb[2] = nondet_word();
    k.limb[3] = nondet_word();
    __CPROVER_assume(k.limb[3] < (1UL << 59) + 17 ||
        (k.limb[3] == (1UL << 59) + 17 && !k.limb[2] && !k.limb[1] && !k.limb[0]));
    return k;
}

/* Compute the reference order without calling compare or before. */
static int earlier(Access a, Access b)
{
    int i, lt = a.index < b.index;
    for (i = 0; i < 4; ++i)
        if (a.key.limb[i] != b.key.limb[i])
            lt = a.key.limb[i] < b.key.limb[i];
    return lt;
}

static int equal_key(Felt x, Felt y)
{
    return x.limb[0] == y.limb[0] && x.limb[1] == y.limb[1] &&
           x.limb[2] == y.limb[2] && x.limb[3] == y.limb[3];
}

enum { ACCESS, SKIP, DELTA, CONTINUE, NEXT };
static CvmError squash(Cvm *v, size_t op, CvmAddr dst)
{
    if (op == ACCESS) return cvm_squash_access(v,dst);
    if (op == SKIP) return cvm_squash_more(v,dst,0);
    if (op == DELTA) return cvm_squash_delta(v,dst);
    if (op == CONTINUE) return cvm_squash_more(v,dst,1);
    return cvm_squash_next(v,dst);
}

void check_cursor(void)
{
    Cvm v = {0};
    Segment seg[2] = {0};
    CvmDictScope d = {0};
    Access xs[2];
    CvmAddr dst = {1,0};
    CvmValue cell = {0}, wanted = {0};
    CvmError status;
    size_t op = nondet_word(), pos = nondet_word();
    int reject, advance, same;
    _Bool conflict = nondet_bool();
    __CPROVER_assume(pos <= 2 && op <= NEXT);
    xs[0].index = nondet_word(); xs[0].key = any_key();
    xs[1].index = nondet_word(); xs[1].key = any_key();
    __CPROVER_assume(earlier(xs[0], xs[1]));
    v.segments = seg; v.count = 2; v.dict = &d;
    seg[1].data = &cell; seg[1].cap = 1; seg[1].used = conflict;
    if (conflict) cell.kind = CVM_PTR;
    d.active = xs; d.length = 2; d.pos = pos;

    same = pos == 0 && equal_key(xs[0].key,xs[1].key);
    advance = op == NEXT || op == DELTA;
    reject = pos == 2 || (op == DELTA && !same) ||
             (op == NEXT && (pos != 0 || same));
    if (!reject) {
        wanted.kind = CVM_FELT;
        if (op == ACCESS) wanted.as.f.limb[0] = xs[pos].index;
        if (op == SKIP) wanted.as.f.limb[0] = !same;
        if (op == CONTINUE) wanted.as.f.limb[0] = same;
        if (op == DELTA) wanted.as.f.limb[0] = xs[1].index - 1 - xs[0].index;
        if (op == NEXT) wanted.as.f = xs[1].key;
    }
    status = squash(&v,op,dst);
    assert(status == (reject ? CVM_HINT : conflict ? CVM_CONFLICT : CVM_OK));
    assert(d.pos == pos + (!reject && !conflict && advance));
    assert(d.length == 2 && d.active == xs);
    if (!reject && !conflict) {
        assert(cell.kind == CVM_FELT && equal_key(cell.as.f, wanted.as.f));
        assert(seg[1].used == 1);
    } else {
        assert(cell.kind == (conflict ? CVM_PTR : CVM_EMPTY));
        assert(seg[1].used == conflict);
    }
}

/* All weak orders on four rows have representatives in 0..3. Check
 * strict key/index ordering and membership by immutable source index.
 * Equal length and no duplicates imply completeness (CDict.cursor_complete). */
void check_order(void)
{
    Access xs[4], src[4];
    const size_t n = 4;
    size_t i;
    for (i = 0; i < n; ++i) {
        xs[i].key = number(nondet_word() & 3).as.f;
        xs[i].index = i;
        src[i] = xs[i];
    }
    sort(xs,n);
    for (i = 0; i < n; ++i) {
        assert(xs[i].index < n);
        assert(equal_key(src[xs[i].index].key,xs[i].key));
        if (i > 0) assert(earlier(xs[i-1],xs[i]));
    }
}

void check_compare(void)
{
    Access a, b;
    a.key = any_key(); a.index = nondet_word();
    b.key = any_key(); b.index = nondet_word();
    assert(before(&a,&b) == earlier(a,b));
    assert((compare(&a.key,&b.key) == 0) == equal_key(a.key,b.key));
}

/* Felt252DictEntryInit as src/hints.c runs it. */
static CvmError init(Cvm *v, CvmAddr dict, const CvmValue *key)
{
    CvmAddr old = dict;
    ++old.off;
    return cvm_dict_read(v,dict,&key->as.f,old);
}

/* A source-level get/finalize pair followed by a second get. All keys
 * and values are canonical felts. A pre-existing node and a first
 * insertion are checked separately by a nondeterministic choice. */
void check_entry(void)
{
    Cvm v = {0};
    Segment seg[3] = {0};
    CvmDictScope d = {0};
    Tracker tr[3] = {0};
    Node node = {0};
    CvmValue cells[6] = {0}, key, value, old;
    CvmAddr ptr = {2,0};
    _Bool present = nondet_bool();
    CvmError rc;

    v.segments = seg; v.count = 3; v.dict = &d;
    seg[2].cap = 6; seg[2].data = cells;
    d.nodes = &node; d.trackers = tr; d.key_cap = 1; tr[2].ordinal = 1;
    key = number(0); key.as.f = any_key();
    value = number(0); value.as.f = any_key();
    old = number(0);
    if (present) {
        old.as.f = any_key();
        node.key = key.as.f;
        node.value = old;
        node.height = 1;
        d.used = 1; tr[2].root = &node;
    }
    rc = init(&v,ptr,&key);
    assert(rc == CVM_OK && cells[1].kind == CVM_FELT && equal_key(cells[1].as.f,old.as.f));
    rc = cvm_write(&v,ptr,key);
    assert(rc == CVM_OK);
    ptr.off = 3;
    rc = cvm_dict_update(&v,ptr,&value);
    assert(rc == CVM_OK && d.used == 1 && tr[2].root == &node);
    assert(equal_key(node.key,key.as.f) && equal_key(node.value.as.f,value.as.f));
    ptr.off = 2;
    rc = cvm_write(&v,ptr,value);
    assert(rc == CVM_OK);
    ptr.off = 3;
    if (nondet_bool()) key.as.f = any_key();
    rc = init(&v,ptr,&key);
    assert(rc == CVM_OK && cells[4].kind == CVM_FELT);
    assert(equal_key(cells[4].as.f,
          equal_key(key.as.f,node.key) ? value.as.f : number(0).as.f));
}

/* The two hints of the compilers before Cairo 1.0.0-rc0. One write to a tree
 * that is empty or holds one key, with or without room for another, then one
 * read. The cells of the old value and of the read may be taken before. */
void check_old_hints(void)
{
    Cvm v = {0};
    Segment seg[3] = {0};
    CvmDictScope d = {0};
    Tracker tr[3] = {0};
    Node nodes[2] = {0};
    CvmValue cells[3] = {0}, stack = {0}, value, first, seen;
    CvmAddr ptr = {2,0}, dst = {1,0};
    Felt key = any_key(), other = any_key(), wanted = any_key();
    _Bool present = nondet_bool(), room = nondet_bool(), old_taken = nondet_bool(),
        read_taken = nondet_bool(), known, reject;
    CvmError rc;

    v.segments = seg; v.count = 3; v.dict = &d;
    seg[1].cap = 1; seg[1].data = &stack;
    seg[2].cap = 3; seg[2].data = cells;
    d.nodes = nodes; d.trackers = tr; tr[2].ordinal = 1;
    d.key_cap = (size_t)present + room;
    first = number(0); first.as.f = any_key();
    /* The new value may be a pointer, as for a dictionary of boxes. */
    value = number(0); value.as.f = any_key();
    if (nondet_bool()) {
        value.kind = CVM_PTR;
        value.as.p.seg = 1;
        value.as.p.off = nondet_word();
    }
    if (present) {
        nodes[0].key = other; nodes[0].value = first; nodes[0].height = 1;
        d.used = 1; tr[2].root = nodes;
    }
    known = present && equal_key(key,other);
    if (old_taken) { cells[1].kind = CVM_FELT; cells[1].as.f = any_key(); seg[2].used = 2; }
    if (read_taken) { stack.kind = CVM_PTR; seg[1].used = 1; }

    reject = (!known && !room) ||
        (old_taken && !equal_key(cells[1].as.f,known ? first.as.f : number(0).as.f));
    rc = cvm_dict_write(&v,ptr,&key,&value);
    assert(rc == (!known && !room ? CVM_LIMIT : reject ? CVM_CONFLICT : CVM_OK));
    assert(d.used == (size_t)present + (!reject && !known));
    if (!reject) assert(cells[1].kind == CVM_FELT &&
        equal_key(cells[1].as.f,known ? first.as.f : number(0).as.f));
    else assert(cells[1].kind == (old_taken ? CVM_FELT : CVM_EMPTY));

    rc = cvm_dict_read(&v,ptr,&wanted,dst);
    assert(rc == (read_taken ? CVM_CONFLICT : CVM_OK));
    if (rc == CVM_OK) {
        if (!reject && equal_key(wanted,key)) seen = value;
        else if (present && equal_key(wanted,other)) seen = first;
        else seen = number(0);
        assert(stack.kind == seen.kind);
        assert(seen.kind == CVM_PTR ? stack.as.p.seg == seen.as.p.seg &&
               stack.as.p.off == seen.as.p.off : equal_key(stack.as.f,seen.as.f));
    }
    /* Reading an unknown key does not make it known. */
    assert(d.used == (size_t)present + (!reject && !known));
}

/* ---- The remembered nodes ------------------------------------------------
 *
 * lookup keeps 32 nodes that it found, each with the dictionary it found it in. These
 * checks start from any table that keeps one rule, whatever filled it: a remembered node
 * is in the tree of its dictionary now. They show the answer of one operation, and that
 * the rule holds after it. It holds in the empty table of a new scope, so it holds after
 * any number of reads, writes and resets, of trees with this many keys. */
#ifdef HINT_COVER
#define COVER(b) __CPROVER_cover(b)
#else
#define COVER(b) ((void)0)
#endif
extern size_t nondet_size(void);
enum { SLOTS = 32, NODES = 4 };
/* Dictionary 3 has the first of these nodes, dictionary 2 the other two. The code reaches
 * a node by its pointer only, so they need not lie in the array of the scope, which gives
 * the new ones. Three objects are much less work for the solver than one array. */
static Node alone, top, below;
static Node *const held[3] = {&alone, &top, &below};
static Node fresh[NODES];
static Tracker trackers[4];
static CvmDictScope scope;
static Cvm machine;
static size_t in_two;                   /* keys of dictionary 2, at most two */

static int in_tree(const Tracker *t, const Node *x)
{
    const Node *r = t->root;
    return r && (r == x || r->left == x || r->right == x);
}

static int slot_kept(size_t i)
{
    const Tracker *t = scope.recent[i].owner;
    const Node *n = scope.recent[i].node;
    if (!t) return 1;
    return (t == trackers+2 || t == trackers+3) && n && in_tree(t,n);
}

/* What a dictionary says of a key, read off the nodes one after the other. */
static const Node *truth(const Tracker *t, const Felt *key)
{
    if (t == trackers+3) return equal_key(alone.key,*key) ? &alone : NULL;
    if (in_two > 0 && equal_key(top.key,*key)) return &top;
    if (in_two > 1 && equal_key(below.key,*key)) return &below;
    if (scope.used > 1+in_two && equal_key(fresh[1+in_two].key,*key)) return fresh+1+in_two;
    return NULL;
}

static void any_scope(void)
{
    size_t i;
    unsigned char which[SLOTS];
    _Bool left = nondet_bool();
    __CPROVER_havoc_object(which);
    __CPROVER_havoc_object(fresh);      /* what an earlier dictionary left there */
    in_two = nondet_size();
    __CPROVER_assume(in_two <= 2);
#ifdef KEYS                             /* one part of a proof: this tree */
    in_two = KEYS;
    left = LEFT;
#endif
    for (i = 0; i < 3; ++i) {
        held[i]->key = any_key();
        held[i]->value = number(nondet_word());
        held[i]->left = held[i]->right = NULL;
        held[i]->height = 1;
    }
    trackers[2].ordinal = 1;
    trackers[3].ordinal = 2;
    trackers[3].root = &alone;
    if (in_two) trackers[2].root = &top;
    if (in_two == 2) {
        top.height = 2;
        if (left) top.left = &below;
        else top.right = &below;
        __CPROVER_assume(compare(&below.key,&top.key) == (left ? -1 : 1));
    }
    scope.trackers = trackers;
    scope.nodes = fresh;
    scope.key_cap = NODES;
    scope.used = 1+in_two;
    scope.count = 2;
    machine.dict = &scope;
    machine.count = 4;
    for (i = 0; i < SLOTS; ++i) {
        if (which[i] == 1) {
            scope.recent[i].owner = trackers+3;
            scope.recent[i].node = &alone;
        } else if (which[i] == 2 && in_two) {
            scope.recent[i].owner = trackers+2;
            scope.recent[i].node = &top;
        } else if (which[i] == 3 && in_two == 2) {
            scope.recent[i].owner = trackers+2;
            scope.recent[i].node = &below;
        }
    }
}

void check_remembered(void)
{
    Felt key = any_key();
    Tracker *t = trackers+(nondet_bool() ? 2 : 3);
    const Node *want, *old;
    size_t i = nondet_size(), slot = key.limb[0] & (SLOTS-1);
    __CPROVER_assume(i < SLOTS);
    any_scope();
    assert(slot_kept(i));               /* the table above covers the rule */
    want = truth(t,&key);
    old = scope.recent[slot].owner == t ? scope.recent[slot].node : NULL;
    assert(lookup(&scope,t,&key) == want);
    assert(slot_kept(i));
    COVER(want && old == want);
    COVER(want && old && old != want);
    COVER(want && !old && scope.recent[slot].node == want);
    COVER(!want && old);
    COVER(want == &alone && truth(trackers+2,&key));
    (void)old;
}

#ifndef LOOK
#define LOOK (nondet_bool() ? 2 : 3)
#endif
/* One write into dictionary 2, which may turn its tree, or find no room. */
void check_remembered_write(void)
{
    Felt key = any_key(), other = any_key();
    CvmValue value = number(nondet_word());
    Tracker *t = trackers+LOOK;         /* the dictionary that is read afterwards */
    const Node *was, *had;
    CvmWord before = 0;
    size_t i = nondet_size();
    CvmError rc;
    __CPROVER_assume(i < SLOTS);
    any_scope();
    if (nondet_bool()) scope.key_cap = scope.used;
    was = truth(trackers+2,&key);
    had = truth(t,&other);
    if (had) before = had->value.as.f.limb[0];
    rc = set(&machine,trackers+2,&key,&value,NULL);
    assert(rc == (was || scope.key_cap == NODES || scope.used > 1+in_two ? CVM_OK : CVM_LIMIT));
    assert(slot_kept(i));
    had = lookup(&scope,t,&other);
    if (!rc && t == trackers+2 && equal_key(other,key))
        assert(had && had->value.as.f.limb[0] == value.as.f.limb[0]);
    else assert(!had == !truth(t,&other) && (!had || had->value.as.f.limb[0] == before));
    assert(slot_kept(i));
    COVER(!rc && !was && in_two == 2 && trackers[2].root == &below);
    COVER(!rc && !was && in_two == 2 && trackers[2].root == fresh+3);
    COVER(rc);
}

/* A reset, and a new dictionary in the same segment that reuses the nodes. */
void check_remembered_reset(void)
{
    Felt key = any_key(), other = any_key();
    CvmValue value = number(nondet_word());
    const Node *n;
    size_t i = nondet_size();
    __CPROVER_assume(i < SLOTS);
    any_scope();
    cvm_dict_clear(&machine);
    assert(!scope.recent[i].owner && !scope.used && !scope.count && !scope.length);
    assert(!lookup(&scope,trackers+2,&key) && !lookup(&scope,trackers+3,&key));
    assert(!set(&machine,trackers+2,&key,&value,NULL));
    n = lookup(&scope,trackers+2,&other);
    assert(equal_key(other,key) ? n == fresh && n->value.as.f.limb[0] == value.as.f.limb[0] : !n);
    assert(!lookup(&scope,trackers+3,&other));
}
