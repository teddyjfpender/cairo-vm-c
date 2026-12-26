#ifndef CVM_BORROW_H
#define CVM_BORROW_H

/* Subtract with a single bit of incoming and outgoing borrow. */
static unsigned long cvm_sub_word(unsigned long a, unsigned long b,
                                  unsigned long borrow, unsigned long *out)
{
#if defined(__has_builtin) && !defined(CVM_PORTABLE_CARRY)
#if __has_builtin(__builtin_subcl)
    return __builtin_subcl(a, b, borrow, out);
#endif
#endif
    *out = (a < b) | (a-b < borrow);
    return a-b-borrow;
}

#endif
