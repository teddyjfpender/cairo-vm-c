#ifndef CVM_GAS_H
#define CVM_GAS_H
/* Gas checks around calls and syscalls. Private. VeriFast checks the
 * contracts on these definitions directly. See formal/Calls.md. */
/*@ #include "arith.gh" @*/

/* Take price from the counter, or leave it alone and say no. */
static int charge(unsigned long *gas, unsigned long price)
/*@ requires *gas |-> ?had; @*/
/*@ ensures had < price ? result == 0 &*& *gas |-> had :
       result == 1 &*& *gas |-> had-price; @*/
{
    unsigned long left;
    left = *gas;
    if (left < price) return 0;
    *gas = left-price;
    return 1;
}

/* A program starts with the counter raw, after the entry charge. It may give
 * back that charge too, but nothing beyond it. */
static int valid_counter(unsigned long raw, unsigned long entry, unsigned long left)
/*@ requires true; @*/
/*@ ensures result == (left <= raw+entry ? 1 : 0); @*/
{
    return left <= raw || left-raw <= entry;
}

/* What a syscall with n items still owes. The compiled code has paid prepaid.
 * The bounds are those of the rules and of a memory segment. */
static unsigned long syscall_debit(unsigned long base, unsigned long item,
                                   unsigned long prepaid, unsigned long n)
/*@ requires prepaid <= base &*& base <= 0xffffffff &*& item <= 0xffffffff &*&
      n <= 0x7fffffff; @*/
/*@ ensures result == base-prepaid+item*n; @*/
{
    /*@ mul_mono_l(0,item,n); @*/
    /*@ mul_mono_l(item,0xffffffff,n); @*/
    return base-prepaid+item*n;
}
#endif
