#ifndef CVM_BORROW_H
#define CVM_BORROW_H

/* Add a carry bit. At most one of the additions can carry. */
static unsigned long cvm_add_word(unsigned long a, unsigned long b,
                                  unsigned long carry, unsigned long *out)
{
    unsigned long s;

#if defined(__has_builtin) && !defined(CVM_PORTABLE_CARRY)
#if __has_builtin(__builtin_addcl)
    return __builtin_addcl(a, b, carry, out);
#endif
#endif
    s = a + b;
    *out = (s < a) | (s + carry < s);
    s += carry;
    return s;
}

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
