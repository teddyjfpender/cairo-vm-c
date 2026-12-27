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
