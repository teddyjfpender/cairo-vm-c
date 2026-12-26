#include "cvm.h"

/* The source is fixed, or AP[-1] feeds the same value forward. The
 * caller proves every destination fresh, and cuts at observable edges.
 * Snapshot once to remove the loop-carried 40-byte load dependency. */
/*@
predicate slots(CvmValue *a, int n) =
    0 <= n &*& (n == 0 ? emp : *a |-> _ &*& slots(a+1, n-1));

predicate filled(CvmValue *a, int n, CvmValue word) =
    0 <= n &*& (n == 0 ? emp : *a |-> word &*& filled(a+1, n-1, word));

lemma void extend(CvmValue *a, int n, CvmValue x)
    requires filled(a,n,x) &*& *(a+n) |-> x;
    ensures filled(a,n+1,x);
{
    open filled(a,n,x);
    if (n > 0) extend(a+1,n-1,x);
    else close filled(a+1,0,x);
    close filled(a,n+1,x);
}
@*/
void cvm_repeat(CvmValue *dst, const CvmValue *src, size_t n)
/*@ requires [?f]*src |-> ?word &*& slots(dst,n); @*/
/*@ ensures [f]*src |-> word &*& filled(dst,n,word); @*/
/*@ terminates; @*/
{
    CvmValue x;
    size_t i;
    x = *src;
    /*@ close filled(dst,0,word); @*/
    for (i = 0; i < n; ++i)
        /*@ invariant i <= n &*& [f]*src |-> word &*& x == word &*&
            filled(dst,i,word) &*& slots(dst+i,n-i); @*/
        /*@ decreases n-i; @*/
    {
        /*@ open slots(dst+i,n-i); @*/
        dst[i] = x;
        /*@ extend(dst,i,word); @*/
    }
    /*@ open slots(dst+n,0); @*/
}
