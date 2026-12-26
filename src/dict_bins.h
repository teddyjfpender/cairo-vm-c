#ifndef CVM_DICT_BINS_H
#define CVM_DICT_BINS_H
#include <stddef.h>
#include "felt.h"

/* Shared by the ordinary and byte-key paths. In the latter the upper
 * limbs are zero and the input position is the original index. */
typedef struct DictAccess {
    Felt key;
    size_t index;
} Access;

/*@
fixpoint int total(list<size_t> xs) {
    switch (xs) {
        case nil: return 0;
        case cons(x,tl): return x + total(tl);
    }
}

fixpoint bool histogram(list<size_t> xs) {
    switch (xs) {
        case nil: return true;
        case cons(x,tl): return x >= 0 && histogram(tl);
    }
}

lemma void ge_zero(list<size_t> xs)
    requires histogram(xs) == true;
    ensures total(xs) >= 0;
{
    switch (xs) {
        case nil:
        case cons(x,tl): ge_zero(tl);
    }
}

fixpoint list<size_t> offsets(list<size_t> xs, int base) {
    switch (xs) {
        case nil: return nil;
        case cons(x,tl): return cons(base, offsets(tl,base+x));
    }
}
@*/

/* Exclusive prefix sums convert counts into start positions. */
static void dict_prefix(size_t *next)
/*@ requires uintptrs(next,256,?xs) &*& histogram(xs) == true &*& total(xs) <= UINTPTR_MAX; @*/
/*@ ensures uintptrs(next,256,offsets(xs,0)); @*/
{
    size_t i, count, sum;

    sum = 0;
    for (i = 0; ; ++i)
    /*@ requires 0 <= sum &*& 0 <= i &*& i <= 256 &*& uintptrs(next+i,256-i,?tail0) &*&
                 histogram(tail0) == true &*& sum + total(tail0) <= UINTPTR_MAX; @*/
    /*@ ensures uintptrs(next+old_i,256-old_i,offsets(tail0,old_sum)); @*/
    {
        /*@ open uintptrs(next+i,256-i,tail0); @*/
        if (i == 256) break;
        /*@ ge_zero(tail(tail0)); @*/
        count = next[i];
        next[i] = sum;
        sum += count;
    }
}

static size_t dict_slot(size_t *next, size_t k)
/*@ requires uintptrs(next,256,?xs) &*& k < 256 &*& k >= 0 &*& 0 <= nth(k,xs) &*& nth(k,xs) < UINTPTR_MAX; @*/
/*@ ensures uintptrs(next,256,update(k,nth(k,xs)+1,xs)) &*& result == nth(k,xs); @*/
{
    size_t result;
    result = next[k];
    next[k] = result+1;
    return result;
}
/*@
predicate input_rows(Access *p, int n; list<size_t> keys) =
    n == 0 ? keys == nil :
    pointer_within_limits(p) == true &*& pointer_within_limits(&p->key) == true &*&
    p->key.limb[..4] |-> ?ls &*&
    nth(1,ls) == 0 &*& nth(2,ls) == 0 &*& nth(3,ls) == 0 &*&
    0 <= nth(0,ls) &*& nth(0,ls) < 256 &*&
    input_rows(p+1,n-1,?rest) &*& keys == cons(nth(0,ls),rest);

fixpoint list<size_t> add_all(list<size_t> xs, list<size_t> keys) {
    switch(keys) {
        case nil: return xs;
        case cons(k,ks): return add_all(update(k, nth(k,xs)+1, xs), ks);
    }
}

lemma void bin_bound(list<size_t> xs, int i)
    requires histogram(xs) == true &*& 0 <= i &*& i < length(xs);
    ensures 0 <= nth(i,xs) &*& nth(i,xs) <= total(xs) &*&
            histogram(update(i,nth(i,xs)+1,xs)) == true &*&
            total(update(i,nth(i,xs)+1,xs)) == total(xs)+1;
{
    switch (xs) {
        case nil:
        case cons(x,tl):
            if (i == 0) ge_zero(tl);
            else bin_bound(tl,i-1);
    }
}
@*/

static void dict_count(size_t *next, const Access *a, size_t n)
/*@ requires uintptrs(next,256,?xs) &*& length(xs) == 256 &*& histogram(xs) == true &*&
    total(xs) + n <= UINTPTR_MAX &*& input_rows(a,n,?keys); @*/
/*@ ensures uintptrs(next,256,add_all(xs,keys)) &*& input_rows(a,n,keys) &*&
    total(add_all(xs,keys)) == total(xs)+n &*& histogram(add_all(xs,keys)) == true; @*/
{
    size_t i;
    for (i = 0; ; ++i)
    /*@ requires i <= n &*& uintptrs(next,256,?bins) &*& histogram(bins) == true &*& length(bins) == 256 &*&
                 total(bins) + n-i <= UINTPTR_MAX &*& input_rows(a+i,n-i,?rest); @*/
    /*@ ensures uintptrs(next,256,add_all(bins,rest)) &*& input_rows(a+old_i,n-old_i,rest) &*&
                total(add_all(bins,rest)) == total(bins)+n-old_i &*& histogram(add_all(bins,rest)) == true; @*/
    {
        /*@ open input_rows(a+i,n-i,rest); @*/
        if (i == n) break;
        /*@ bin_bound(bins,head(rest)); @*/
        dict_slot(next,a[i].key.limb[0]);
    }
}

/*@
inductive cell = data(list<option<unsigned long> >, option<size_t>);

predicate row(Access *p; cell v) =
    pointer_within_limits(p) == true &*& pointer_within_limits(&p->key) == true &*&
    ulongs_(p->key.limb,4,?words) &*& uintptr_(&p->index, ?i) &*& v == data(words,i);

predicate output(Access *p, int n; list<cell> ys) =
    n == 0 ? ys == nil :
    row(p,?v) &*& output(p+1,n-1,?vs) &*& ys == cons(v,vs);

predicate vacant(Access *p, int n, int i, list<cell> ys) =
    i == 0 ? output(p+1,n-1,tail(ys)) :
      row(p,head(ys)) &*& vacant(p+1,n-1,i-1,tail(ys));

lemma void expose(Access *p, int i)
    requires output(p,?n,?ys) &*& 0 <= i &*& i < n;
    ensures vacant(p,n,i,ys) &*& row(p+i, nth(i,ys));
{
    open output(p,n,ys);
    if (i > 0) expose(p+1,i-1);
    close vacant(p,n,i,ys);
}

lemma void restore(Access *p, int i)
    requires vacant(p,?n,i,?ys) &*& 0 <= i &*& i < n &*& row(p+i,?v) &*& length(ys) == n;
    ensures output(p,n,update(i,v,ys));
{
    open vacant(p,n,i,ys);
    switch (ys) {
        case nil:
        case cons(x,xs):
            if (i > 0) restore(p+1,i-1);
            close output(p,n,update(i,v,ys));
    }
}
@*/

/* Copy the four limbs together so the compiler may vectorize the stores. */
static void dict_put(Access *p, size_t n, size_t slot, size_t key, size_t index,
                     size_t limb1, size_t limb2, size_t limb3)
/*@ requires output(p,n,?ys) &*& length(ys) == n &*& slot < n &*& 0 <= slot &*&
             limb1 == 0 &*& limb2 == 0 &*& limb3 == 0 &*& 0 <= key &*& key < 256 &*& 0 <= index &*& index < n; @*/
/*@ ensures output(p,n,update(slot,data(cons(some(key),cons(some(0),cons(some(0),cons(some(0),nil)))),some(index)),ys)); @*/
{
    /*@ expose(p,slot); @*/
    /*@ open row(p+slot,_); @*/
    /*@ open ulongs_(p[slot].key.limb,4,_); @*/
    /*@ open ulongs_(p[slot].key.limb+1,3,_); @*/
    /*@ open ulongs_(p[slot].key.limb+2,2,_); @*/
    /*@ open ulongs_(p[slot].key.limb+3,1,_); @*/
    /*@ open ulongs_(p[slot].key.limb+4,0,_); @*/
    p[slot].key.limb[0] = key;
    p[slot].key.limb[1] = limb1;
    p[slot].key.limb[2] = limb2;
    p[slot].key.limb[3] = limb3;
    p[slot].index = index;
    /*@ close ulongs_(p[slot].key.limb+4,0,_); @*/
    /*@ close ulongs_(p[slot].key.limb+3,1,_); @*/
    /*@ close ulongs_(p[slot].key.limb+2,2,_); @*/
    /*@ close ulongs_(p[slot].key.limb+1,3,_); @*/
    /*@ close ulongs_(p[slot].key.limb,4,_); @*/
    /*@ close row(p+slot,_); @*/
    /*@ restore(p,slot); @*/
    (void)n;
}

/*@
fixpoint bool legal(list<size_t> ks) {
    switch (ks) {
        case nil: return true;
        case cons(k,ts): return k >= 0 && k < 256 && legal(ts);
    }
}

fixpoint bool bounded(list<size_t> xs, int n) {
    switch (xs) {
        case nil: return true;
        case cons(x,tl): return x <= n && bounded(tl,n);
    }
}

lemma void bin_limit(list<size_t> xs, int n, int k)
    requires bounded(xs,n) == true &*& 0 <= k &*& k < length(xs);
    ensures nth(k,xs) <= n;
{
    switch (xs) {
        case nil:
        case cons(x,tl): if (k > 0) bin_limit(tl,n,k-1);
    }
}

fixpoint int occurrences(int k, list<size_t> keys) {
    switch (keys) {
        case nil: return 0;
        case cons(x,tl): return (k == x ? 1 : 0) + occurrences(k,tl);
    }
}

lemma void tally(list<size_t> xs, list<size_t> keys, int k)
    requires length(xs) == 256 &*& 0 <= k &*& k < 256 &*& legal(keys) == true;
    ensures nth(k,add_all(xs,keys)) == nth(k,xs) + occurrences(k,keys) &*&
            length(add_all(xs,keys)) == 256 &*& 0 <= occurrences(k,keys);
{
    switch (keys) {
        case nil:
        case cons(x,tl): tally(update(x,nth(x,xs)+1,xs),tl,k);
    }
}

fixpoint cell access_word(size_t k, int i) {
    return data(cons(some(k),cons(some(0),cons(some(0),cons(some(0),nil)))),some(i));
}

fixpoint list<cell> scatter(list<size_t> bins, list<size_t> ks, list<cell> out, int i) {
    switch (ks) {
        case nil: return out;
        case cons(k,tail0): return scatter(update(k,nth(k,bins)+1,bins),tail0,
              update(nth(k,bins),access_word(k,i),out),i+1);
    }
}
@*/

/* The end of each bucket bounds every intermediate slot. */
static void dict_scatter(size_t *next, const Access *a, Access *dest, size_t n)
/*@ requires uintptrs(next,256,?xs) &*& length(xs) == 256 &*& histogram(xs) == true &*&
    input_rows(a,n,?keys) &*& legal(keys) == true &*& bounded(add_all(xs,keys),n) == true &*&
    output(dest,n,?ys) &*& length(ys) == n; @*/
/*@ ensures uintptrs(next,256,add_all(xs,keys)) &*& input_rows(a,n,keys) &*&
    output(dest,n,scatter(xs,keys,ys,0)); @*/
{
    size_t i, k, slot;
    for (i = 0; ; ++i)
    /*@ requires i <= n &*& 0 <= i &*& uintptrs(next,256,?bins) &*& histogram(bins) == true &*&
        length(bins) == 256 &*& input_rows(a+i,n-i,?rest) &*& legal(rest) == true &*&
        bounded(add_all(bins,rest),n) == true &*& output(dest,n,?out) &*& length(out) == n; @*/
    /*@ ensures uintptrs(next,256,add_all(bins,rest)) &*& input_rows(a+old_i,n-old_i,rest) &*&
        output(dest,n,scatter(bins,rest,out,old_i)); @*/
    {
        /*@ open input_rows(a+i,n-i,rest); @*/
        if (i == n) break;
        k = a[i].key.limb[0];
        /*@ tally(bins,rest,k); @*/
        /*@ tally(bins,tail(rest),k); @*/
        /*@ bin_limit(add_all(bins,rest),n,k); @*/
        /*@ bin_bound(bins,k); @*/
        slot = dict_slot(next,k);
        dict_put(dest,n,slot,k,i,a[i].key.limb[1],a[i].key.limb[2],a[i].key.limb[3]);
    }
}

/*@
lemma void prefix_bound(list<size_t> xs, int start, int k)
    requires histogram(xs) == true &*& 0 <= start &*& 0 <= k &*& k < length(xs);
    ensures nth(k,offsets(xs,start)) + nth(k,xs) <= start + total(xs) &*&
            length(offsets(xs,start)) == length(xs) &*& histogram(offsets(xs,start)) == true;
{
    switch(xs) {
        case nil:
        case cons(x,tl):
            if (k == 0) {
                ge_zero(tl);
                switch(tl) {
                    case nil:
                    case cons(y,ys): prefix_bound(tl,start+x,0);
                }
            } else prefix_bound(tl,start+x,k-1);
    }
}

lemma void scatter_limit(list<size_t> zero, list<size_t> ks, list<size_t> xs, int n, int k, list<size_t> tail0)
    requires length(zero) == 256 &*& all_eq(zero,0) == true &*& legal(ks) == true &*&
        xs == add_all(zero,ks) &*& length(xs) == 256 &*& histogram(xs) == true &*& total(xs) == n &*&
        0 <= k &*& k <= 256 &*& tail0 == drop(k,add_all(offsets(xs,0),ks));
    ensures bounded(tail0,n) == true;
{
    switch (tail0) {
        case nil:
        case cons(t,ts):
            prefix_bound(xs,0,0);
            tally(offsets(xs,0),ks,0);
            drop_n_plus_one(k,add_all(offsets(xs,0),ks));
            prefix_bound(xs,0,k);
            tally(zero,ks,k);
            all_eq_nth(zero,0,k);
            tally(offsets(xs,0),ks,k);
            scatter_limit(zero,ks,xs,n,k+1,ts);
    }
}
@*/

/* Called only after both output cells have passed the VM commit. */
static void dict_distribute(size_t *next, const Access *a, Access *dest, size_t n)
/*@ requires uintptrs(next,256,?xs) &*& length(xs) == 256 &*& histogram(xs) == true &*&
    input_rows(a,n,?keys) &*& legal(keys) == true &*& total(xs) == n &*&
    exists<list<size_t> >(?zero) &*& length(zero) == 256 &*& all_eq(zero,0) == true &*&
    xs == add_all(zero,keys) &*& output(dest,n,?ys) &*& length(ys) == n; @*/
/*@ ensures uintptrs(next,256,add_all(offsets(xs,0),keys)) &*& input_rows(a,n,keys) &*&
    output(dest,n,scatter(offsets(xs,0),keys,ys,0)); @*/
{
    /*@ open exists(zero); @*/
    /*@ prefix_bound(xs,0,0); @*/
    /*@ scatter_limit(zero,keys,xs,n,0,add_all(offsets(xs,0),keys)); @*/
    dict_prefix(next);
    dict_scatter(next,a,dest,n);
}

/*@
fixpoint int minimum_bin(list<size_t> xs) {
    switch (xs) {
        case nil: return 0;
        case cons(x,tl): return x != 0 ? 0 : 1 + minimum_bin(tl);
    }
}

lemma_auto void min_nonnegative(list<size_t> xs)
    requires true;
    ensures 0 <= minimum_bin(xs);
{
    switch (xs) {
        case nil:
        case cons(x,tl): min_nonnegative(tl);
    }
}

lemma void bin_minimum(list<size_t> xs, int i)
    requires 0 <= i &*& i <= minimum_bin(xs) &*& total(xs) > 0;
    ensures minimum_bin(xs) < length(xs) &*& (nth(i,xs) != 0) == (i == minimum_bin(xs));
{
    switch (xs) {
        case nil:
        case cons(x,tl):
            if (x == 0) bin_minimum(tl,i == 0 ? 0 : i-1);
    }
}
@*/

static size_t dict_minimum(const size_t *next)
/*@ requires uintptrs(next,256,?xs) &*& length(xs) == 256 &*& total(xs) > 0; @*/
/*@ ensures uintptrs(next,256,xs) &*& result == minimum_bin(xs); @*/
{
    size_t i;
    for (i = 0; ; ++i)
    /*@ invariant uintptrs(next,256,xs) &*& 0 <= i &*& i <= minimum_bin(xs); @*/
    {
        /*@ bin_minimum(xs,i); @*/
        if (next[i] || i == 255) return i;
    }
}

/* No writes to the active cursor or input. */
static size_t dict_prepare(size_t *next, const Access *a, size_t n)
/*@ requires uintptrs(next,256,?zero) &*& length(zero) == 256 &*& total(zero) == 0 &*&
    histogram(zero) == true &*& all_eq(zero,0) == true &*& n > 0 &*&
    input_rows(a,n,?keys) &*& legal(keys) == true; @*/
/*@ ensures uintptrs(next,256,?xs) &*& xs == add_all(zero,keys) &*& length(xs) == 256 &*&
    histogram(xs) == true &*& total(xs) == n &*& input_rows(a,n,keys) &*&
    result == minimum_bin(xs); @*/
{
    dict_count(next,a,n);
    /*@ tally(zero,keys,0); @*/
    return dict_minimum(next);
}
#endif
