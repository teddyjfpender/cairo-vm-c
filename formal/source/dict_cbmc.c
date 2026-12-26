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
    __CPROVER_assume(pos <= 2 && op >= CVM_DICT_ACCESS && op <= CVM_DICT_NEXT);
    xs[0].index = nondet_word(); xs[0].key = any_key();
    xs[1].index = nondet_word(); xs[1].key = any_key();
    __CPROVER_assume(earlier(xs[0], xs[1]));
    v.segments = seg; v.count = 2; v.dict = &d;
    seg[1].data = &cell; seg[1].cap = 1; seg[1].used = conflict;
    if (conflict) cell.kind = CVM_PTR;
    d.active = xs; d.length = 2; d.pos = pos;

    same = pos == 0 && equal_key(xs[0].key,xs[1].key);
    advance = op == CVM_DICT_NEXT || op == CVM_DICT_DELTA;
    reject = pos == 2 || (op == CVM_DICT_DELTA && !same) ||
             (op == CVM_DICT_NEXT && (pos != 0 || same));
    if (!reject) {
        wanted.kind = CVM_FELT;
        if (op == CVM_DICT_ACCESS) wanted.as.f.limb[0] = xs[pos].index;
        if (op == CVM_DICT_SKIP) wanted.as.f.limb[0] = !same;
        if (op == CVM_DICT_CONTINUE) wanted.as.f.limb[0] = same;
        if (op == CVM_DICT_DELTA) wanted.as.f.limb[0] = xs[1].index - 1 - xs[0].index;
        if (op == CVM_DICT_NEXT) wanted.as.f = xs[1].key;
    }
    status = squash(&v,(CvmHintKind)op,dst);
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
    rc = entry(&v,CVM_DICT_INIT,ptr,&key,NULL);
    assert(rc == CVM_OK && cells[1].kind == CVM_FELT && equal_key(cells[1].as.f,old.as.f));
    rc = cvm_write(&v,ptr,key);
    assert(rc == CVM_OK);
    ptr.off = 3;
    rc = entry(&v,CVM_DICT_UPDATE,ptr,&value,NULL);
    assert(rc == CVM_OK && d.used == 1 && tr[2].root == &node);
    assert(equal_key(node.key,key.as.f) && equal_key(node.value.as.f,value.as.f));
    ptr.off = 2;
    rc = cvm_write(&v,ptr,value);
    assert(rc == CVM_OK);
    ptr.off = 3;
    if (nondet_bool()) key.as.f = any_key();
    rc = entry(&v,CVM_DICT_INIT,ptr,&key,NULL);
    assert(rc == CVM_OK && cells[4].kind == CVM_FELT);
    assert(equal_key(cells[4].as.f,
          equal_key(key.as.f,node.key) ? value.as.f : number(0).as.f));
}
