#ifndef CVM_BORROW_H
#define CVM_BORROW_H

/* Only for GCC. Clang keeps the carry in the flags by itself, and its code from
 * the builtins below is shorter than with this assembly. */
#if defined(CVM_USE_INT128) && defined(__x86_64__) && defined(__GNUC__) && \
    !defined(__clang__) && defined(__OPTIMIZE__) && !defined(CVM_PORTABLE_CARRY) && !defined(CVM_NO_ASM)
#define CVM_X86_CARRY 1
#endif
/* Some translation units, e.g. modulo.c, only need the single-word pair. */
#if defined(__GNUC__)
#define CVM_WORD_HELPER static __inline__
#else
#define CVM_WORD_HELPER static
#endif

/* Add a carry bit. At most one of the additions can carry. */
CVM_WORD_HELPER unsigned long cvm_add_word(unsigned long a, unsigned long b,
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
CVM_WORD_HELPER unsigned long cvm_sub_word(unsigned long a, unsigned long b,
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

/* Compute mod 2^256. Keep the carry in flags on compilers that might
   otherwise materialize it for each limb. Each early clobber excludes
   registers needed by later inputs, including memory base registers.
   Delay all stores until both operands have been consumed. */
CVM_WORD_HELPER void cvm_add4(unsigned long *x, unsigned long *y,
                              unsigned long *z, unsigned long *h,
                              const unsigned long *a, const unsigned long *b)
{
    unsigned long u, v, w, t;
#ifdef CVM_X86_CARRY
    u = a[0]; v = a[1]; w = a[2]; t = a[3];
    if (__builtin_constant_p(a == b) && a == b) {
        __asm__("addq %0, %0\n\tadcq %1, %1\n\t"
                "adcq %2, %2\n\tadcq %3, %3"
                : "+&r"(u), "+&r"(v), "+&r"(w), "+r"(t) : : "cc");
    } else {
        __asm__("addq %4, %0\n\tadcq %5, %1\n\t"
                "adcq %6, %2\n\tadcq %7, %3"
                : "+&r"(u), "+&r"(v), "+&r"(w), "+r"(t)
                : "rm"(b[0]), "rm"(b[1]), "rm"(b[2]), "rm"(b[3]) : "cc");
    }
#else
    unsigned long c;

    u = cvm_add_word(a[0], b[0], 0, &c);
    v = cvm_add_word(a[1], b[1], c, &c);
    w = cvm_add_word(a[2], b[2], c, &c);
    t = a[3] + b[3] + c;
#endif
    *x = u; *y = v; *z = w; *h = t;
}

CVM_WORD_HELPER void cvm_sub4(unsigned long *x, unsigned long *y,
                              unsigned long *z, unsigned long *h,
                              const unsigned long *a, const unsigned long *b)
{
    unsigned long u, v, w, t;
#ifdef CVM_X86_CARRY
    u = a[0]; v = a[1]; w = a[2]; t = a[3];
    __asm__("subq %4, %0\n\tsbbq %5, %1\n\t"
            "sbbq %6, %2\n\tsbbq %7, %3"
            : "+&r"(u), "+&r"(v), "+&r"(w), "+r"(t)
            : "rm"(b[0]), "rm"(b[1]), "rm"(b[2]), "rm"(b[3]) : "cc");
#else
    unsigned long c;

    u = cvm_sub_word(a[0], b[0], 0, &c);
    v = cvm_sub_word(a[1], b[1], c, &c);
    w = cvm_sub_word(a[2], b[2], c, &c);
    t = a[3] - b[3] - c;
#endif
    *x = u; *y = v; *z = w; *h = t;
}
#undef CVM_X86_CARRY
#undef CVM_WORD_HELPER

#endif
