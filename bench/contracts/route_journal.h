#ifndef CVM_ROUTE_JOURNAL_H
#define CVM_ROUTE_JOURNAL_H
/* Private C89 journal and Sierra call policy. VeriFast checks the contracts
 * on these definitions directly. See formal/Calls.md for the boundary. */
#include <stddef.h>
#include "route_slot.h"
typedef struct { RouteSlot slot; int used; int dirty; } Bucket;
typedef struct { size_t index; Felt value; int used; } Undo;

/*@
predicate bucket(Bucket *b; int used, list<unsigned long> value) =
 pointer_within_limits(&b->slot) == true &*& pointer_within_limits(&b->slot.value) == true &*&
 b->used |-> used &*& b->slot.value.limb[..4] |-> value;
predicate history(Undo *a; size_t index, int used, list<unsigned long> v) =
 pointer_within_limits(&a->value) == true &*& a->index |-> index &*&
 a->used |-> used &*& a->value.limb[..4] |-> v;

lemma void four(unsigned long *p)
    requires ulongs(p,4,?v);
    ensures ulongs(p,4,v) &*& v == cons(nth(0,v), cons(nth(1,v), cons(nth(2,v), cons(nth(3,v), nil))));
{
    open ulongs(p,4,_);
    open ulongs(p+1,3,_);
    open ulongs(p+2,2,_);
    open ulongs(p+3,1,_);
    open ulongs(p+4,0,_);
    close ulongs(p+4,0,nil);
    close ulongs(p+3,1,_);
    close ulongs(p+2,2,_);
    close ulongs(p+1,3,_);
    close ulongs(p,4,_);
}
@*/
static void route_value(Felt *dst, const Felt *src)
/*@ requires ulongs(dst->limb,4,?old) &*& ulongs(src->limb,4,?v); @*/
/*@ ensures ulongs(dst->limb,4,v) &*& ulongs(src->limb,4,v); @*/
{
    /*@ four(dst->limb); @*/
    /*@ four(src->limb); @*/
    dst->limb[0] = src->limb[0];
    dst->limb[1] = src->limb[1];
    dst->limb[2] = src->limb[2];
    dst->limb[3] = src->limb[3];
}

static void record_before(Bucket *p, Undo *u, size_t i, const Felt *v)
/*@ requires bucket(p,?live,?before) &*& history(u,_,_,_) &*& ulongs(v->limb,4,?x); @*/
/*@ ensures bucket(p,1,x) &*& history(u,i,live,before) &*& ulongs(v->limb,4,x); @*/
{
    /*@ open bucket(p,_,_); @*/
    /*@ open history(u,_,_,_); @*/
    u->index = i;
    u->used = p->used;
    route_value(&u->value,&p->slot.value);
    p->used = 1;
    route_value(&p->slot.value,v);
    /*@ close bucket(p,1,x); @*/
    /*@ close history(u,i,live,before); @*/
}

static void restore_row(Bucket *p, Undo *u)
/*@ requires bucket(p,?old,?before) &*& history(u,?i,?x,?v); @*/
/*@ ensures bucket(p,x,v) &*& history(u,i,x,v); @*/
{
    /*@ open bucket(p,_,_); @*/
    /*@ open history(u,_,_,_); @*/
    route_value(&p->slot.value,&u->value);
    p->used = u->used;
    /*@ close bucket(p,x,v); @*/
    /*@ close history(u,i,x,v); @*/
}

/*@
inductive cell = cell(int present, list<unsigned long> value);
inductive row = row(int index, cell previous);

fixpoint list<cell> undo_all(list<row> entries, list<cell> slots) {
    switch (entries) {
        case nil: return slots;
        case cons(e, es): return undo_all(es, update(e.index, e.previous, slots));
    }
}

predicate cells(Bucket *data, int n; list<cell> xs) =
    n >= 0 &*& (n == 0 ? xs == nil :
      pointer_within_limits(data) == true &*& bucket(data, ?u, ?x) &*&
      cells(data+1,n-1,?tail) &*& xs == cons(cell(u,x),tail));

predicate hole(Bucket *data, int n, int i, list<cell> xs) =
    0 <= i &*& i < n &*& xs != nil &*& pointer_within_limits(data) == true &*&
    (i == 0 ? cells(data+1,n-1,tail(xs)) :
      bucket(data,head(xs).present,head(xs).value) &*& hole(data+1,n-1,i-1,tail(xs)));

lemma void split_cell(Bucket *data, int i)
    requires cells(data,?n,?xs) &*& 0 <= i &*& i < n;
    ensures hole(data,n,i,xs) &*& pointer_within_limits(data+i) == true &*&
        bucket(data+i,nth(i,xs).present,nth(i,xs).value);
{
    open cells(data,n,xs);
    if (i > 0) split_cell(data+1,i-1);
    close hole(data,n,i,xs);
}

lemma void fill_cell(Bucket *data, int n, int i, list<cell> xs)
    requires hole(data,n,i,xs) &*& bucket(data+i,?u,?v);
    ensures cells(data,n,update(i,cell(u,v),xs));
{
    open hole(data,n,i,xs);
    if (i > 0) fill_cell(data+1,n-1,i-1,tail(xs));
    switch(xs) {
        case nil:
        case cons(h,t):
            switch (h) { case cell(p,w): close cells(data,n,update(i,cell(u,v),xs)); }
    }
}

predicate logrows(Undo *base, int limit, int start, int end; list<row> rows) =
   start <= end &*& (end == start ? rows == nil :
      pointer_within_limits(base+(end-1)) == true &*&
      history(base+(end-1),?i,?u,?x) &*& 0 <= i &*& i < limit &*&
      logrows(base,limit,start,end-1,?rest) &*& rows == cons(row(i,cell(u,x)),rest));

lemma_auto void log_bounds()
    requires logrows(?a,?limit,?lo,?hi,?rs);
    ensures logrows(a,limit,lo,hi,rs) &*& lo <= hi &*& (lo == hi) == (rs == nil);
{
    open logrows(a,limit,lo,hi,rs);
    close logrows(a,limit,lo,hi,rs);
}
@*/

/* The concrete buffer is oldest first. The ghost log exposes its last
 * entry as the head. The decreasing loop folds that list, as in CCalls.restore. */
static void undo_rows(Bucket *data, Undo *base, size_t start, size_t end)
/*@ requires cells(data,?limit,?slots) &*& logrows(base,limit,start,end,?rows); @*/
/*@ ensures cells(data,limit,undo_all(rows,slots)) &*& logrows(base,limit,start,end,rows); @*/
{
    while (end > start)
        /*@ requires cells(data,limit,?bs) &*& logrows(base,limit,start,end,?rs); @*/
        /*@ ensures cells(data,limit,undo_all(rs,bs)) &*& logrows(base,limit,start,old_end,rs); @*/
        /*@ decreases end - start; @*/
    {
        Undo *u;
        size_t index;
        /*@ open logrows(base,limit,start,end,rs); @*/
        --end;
        u = base+end;
        /*@ assert history(u,?i,?prev,?v); @*/
        /*@ open history(u,i,prev,v); @*/
        index = u->index;
        /*@ split_cell(data,i); @*/
        /*@ close history(u,i,prev,v); @*/
        restore_row(data+index,u);
        /*@ fill_cell(data,limit,i,bs); @*/
        /*@ recursive_call(); @*/
        /*@ close logrows(base,limit,start,old_end,rs); @*/
    }
}

typedef struct { size_t written; size_t emitted; size_t returned; size_t consumed; size_t sent; } Mark;

static Mark checkpoint(size_t w, size_t e, size_t r, size_t c, size_t s)
/*@ requires true; @*/
/*@ ensures result.written == w && result.emitted == e && result.returned == r &&
          result.consumed == c && result.sent == s; @*/
{
    Mark m;
    m.written = w;
    m.emitted = e;
    m.returned = r;
    m.consumed = c;
    m.sent = s;
    return m;
}

static void restore_effects(Bucket *data, Undo *base, size_t *written, size_t *events,
                            size_t *returns, size_t *words, size_t *sent, Mark m)
/*@ requires *written |-> ?n &*& *events |-> ?e &*& *returns |-> ?r &*& *words |-> ?w &*&
      (sent == 0 ? m.sent == 0 : *sent |-> ?s &*& m.sent <= s) &*&
      m.emitted <= e &*& m.returned <= r &*& m.consumed <= w &*&
      cells(data,?limit,?slots) &*& logrows(base,limit,m.written,n,?rows); @*/
/*@ ensures *written |-> m.written &*& *events |-> m.emitted &*& *returns |-> m.returned &*&
      *words |-> m.consumed &*& (sent == 0 ? emp : *sent |-> m.sent) &*&
      cells(data,limit,undo_all(rows,slots)) &*& logrows(base,limit,m.written,n,rows); @*/
{
    undo_rows(data,base,m.written,*written);
    *written = m.written;
    *events = m.emitted;
    *returns = m.returned;
    *words = m.consumed;
    if (sent) *sent = m.sent;
}

/* 0: syscall OOG, 1: entry OOG, 2: entered. Child precharge is the
 * extra 10,000. In either failure case gas is the counter returned. */
static int route_budget(unsigned long request, unsigned long *gas)
/*@ requires *gas |-> _; @*/
/*@ ensures *gas |-> ?amount &*&
       (request < 81360 ? result == 0 && amount == request :
        request < 91360 ? result == 1 && amount+81360 == request :
        result == 2 && amount+91360 == request); @*/
{
    if (request < 81360) {
        *gas = request;
        return 0;
    }
    if (request < 91360) {
        *gas = request-81360;
        return 1;
    }
    *gas = request-91360;
    return 2;
}

static int valid_counter(unsigned long raw, unsigned long left)
/*@ requires true; @*/
/*@ ensures result == (left <= raw+10000 ? 1 : 0); @*/
{
    return left <= raw || left-raw <= 10000;
}

/*@
lemma void table_length(Bucket *p)
    requires cells(p,?limit,?slots);
    ensures cells(p,limit,slots) &*& length(slots) == limit;
{
    open cells(p,limit,slots);
    if (limit > 0) table_length(p+1);
    close cells(p,limit,slots);
}

lemma void replace_previous(int i, list<cell> xs, cell v)
    requires 0 <= i && i < length(xs);
    ensures update(i,nth(i,xs),update(i,v,xs)) == xs;
{
    switch(xs) {
        case nil:
        case cons(x,tail):
            if (i > 0) replace_previous(i-1,tail,v);
    }
}
@*/

/* Pair a write with the exact preimage of this slot. The last
 * conjunct is the inductive conservation law for arbitrary suffixes. */
static void journal_store(Bucket *data, Undo *base, size_t *cursor, size_t i, const Felt *v)
/*@ requires *cursor |-> ?prior &*& prior < 512 &*& cells(data,?limit,?slots) &*& i < limit &*& logrows(base,limit,?lo,prior,?rows) &*&
    pointer_within_limits(base+prior) == true &*& history(base+prior,_,_,_) &*& ulongs(v->limb,4,?x); @*/
/*@ ensures *cursor |-> prior+1 &*& cells(data,limit,update(i,cell(1,x),slots)) &*&
      logrows(base,limit,lo,prior+1,cons(row(i,nth(i,slots)),rows)) &*& ulongs(v->limb,4,x) &*&
      undo_all(cons(row(i,nth(i,slots)),rows),update(i,cell(1,x),slots)) == undo_all(rows,slots); @*/
{
    size_t n;
    n = *cursor;
    /*@ table_length(data); @*/
    /*@ split_cell(data,i); @*/
    record_before(data+i,base+n,i,v);
    /*@ fill_cell(data,limit,i,slots); @*/
    /*@ switch (nth(i,slots)) { case cell(p,ls): } @*/
    /*@ close logrows(base,limit,lo,n+1,cons(row(i,nth(i,slots)),rows)); @*/
    /*@ replace_previous(i,slots,cell(1,x)); @*/
    *cursor = n+1;
}

/* Catch a contract panic only. A CPU assertion is fatal. A successful
 * child keeps its entire suffix. No work or gas counter is writable here. */
static int catch_child(int assertion, int *panic, size_t *count, Mark m, Bucket *data,
                       Undo *base, size_t *written, size_t *events, size_t *returns,
                       size_t *words, size_t *sent)
/*@ requires *panic |-> ?p &*& *count |-> ?c &*&
      *written |-> ?n &*& *events |-> ?e &*& *returns |-> ?r &*& *words |-> ?w &*&
      *sent |-> ?s &*& m.sent <= s &*& m.emitted <= e &*& m.returned <= r &*& m.consumed <= w &*&
      cells(data,?limit,?slots) &*& logrows(base,limit,m.written,n,?rows); @*/
/*@ ensures logrows(base,limit,m.written,n,rows) &*&
    (assertion != 0 && p != 0 ?
      result == 1 &*& *panic |-> 0 &*& *count |-> 0 &*& *written |-> m.written &*&
      *events |-> m.emitted &*& *returns |-> m.returned &*& *words |-> m.consumed &*&
      *sent |-> m.sent &*& cells(data,limit,undo_all(rows,slots))
    :
      result == 0 &*& *panic |-> p &*& *count |-> c &*& *written |-> n &*& *events |-> e &*&
      *returns |-> r &*& *words |-> w &*& *sent |-> s &*& cells(data,limit,slots)); @*/
{
    if (!assertion || !*panic) return 0;
    restore_effects(data,base,written,events,returns,words,sent,m);
    *panic = 0;
    *count = 0;
    return 1;
}

static unsigned long message_debit(size_t n)
/*@ requires n <= 96; @*/
/*@ ensures result == (127 + 6*n)*100 + 70 - 10000; @*/
{
    return 2770 + 600*n;
}

/* Publication indices are separate for events, messages and returns. */
static int reserve_item(size_t *cursor, size_t cap, size_t *index)
/*@ requires *cursor |-> ?old &*& *index |-> ?prev; @*/
/*@ ensures old < cap ?
      result == 1 &*& *cursor |-> old+1 &*& *index |-> old
    :
      result == 0 &*& *cursor |-> old &*& *index |-> prev; @*/
{
    size_t n;
    n = *cursor;
    if (n >= cap) return 0;
    *index = n;
    *cursor = n+1;
    return 1;
}
#endif
