/* Private test bridge. Build the field code and the residue header as
 * separate translation units, as in the VM. No test hooks in the library. */
#ifdef TEST_CARRY
#include "../src/felt.c"

void check_carries(Word out[4], Word a, Word b, Word c)
{
    out[0] = cvm_add_word(a,b,c,out+1);
    out[2] = cvm_sub_word(a,b,c,out+3);
}

#else
#include <string.h>
#include "../src/residue.h"

int check_mode(void)
{
#ifndef CVM_USE_INT128
    return 0;
#elif defined(__x86_64__) && defined(__ADX__) && defined(__BMI2__) && \
      defined(__GNUC__) && !defined(CVM_NO_ASM)
    return 2;
#else
    return 1;
#endif
}

static int same_limbs(const Fe *a, const Fe *b)
{
    return !memcmp(a->limb,b->limb,sizeof a->limb);
}

/* Both source positions can alias the destination. Also compare the
 * dedicated square with the equal-operand multiply in the actual build. */
int check_product(Fe out[2], const Fe *a, const Fe *b)
{
    Fe t;

    fe_mul(out,a,b);
    fe_sqr(out+1,a);
#ifdef CVM_USE_INT128
    fe_mul_c(&t,a,b);
    if (!same_limbs(out,&t)) return 0;
#endif
    t = *a;
    fe_mul(&t,&t,b);
    if (!same_limbs(out,&t)) return 0;
    t = *b;
    fe_mul(&t,a,&t);
    if (!same_limbs(out,&t)) return 0;
    t = *a;
    fe_mul(&t,&t,&t);
    if (!same_limbs(out+1,&t)) return 0;
    t = *a;
    fe_sqr(&t,&t);
    return same_limbs(out+1,&t);
}

void check_field(Felt out[2], const Felt *a, const Felt *b)
{
    Fe x, y;

    fe_in(&x,a);
    fe_in(&y,b);
    fe_mul(&y,&x,&y);
    fe_out(out,&y);
    fe_sqr(&x,&x);
    fe_out(out+1,&x);
}

#ifdef CVM_USE_INT128
/* Check each side of the conversion independently. t can be any four
 * words, while x must be a canonical felt. */
int check_boundary(Fe out[2], const Felt *x, const Fe *t)
{
    Fe a, b;

    a = *x;
    b = *t;
    fe_in(out,x);
    fe_in(&a,&a);
    fe_out(out+1,t);
    fe_out(&b,&b);
    return same_limbs(&a,out) && same_limbs(&b,out+1);
}

/* a < 3p, b < 5p, t arbitrary. Check both borrow directions and all
 * four limbs of the deferred p correction, including aliasing. */
int check_linear(Fe out[3], const Fe *a, const Fe *b, const Fe *t)
{
    Fe x;

    out[0] = *a;
    fe_add(out,out,b);
    x = *b;
    fe_add(&x,a,&x);
    if (!same_limbs(&x,out)) return -1;
    out[1] = *b;
    fe_sub(out+1,a,out+1,5);
    x = *a;
    fe_sub(&x,&x,b,5);
    if (!same_limbs(&x,out+1)) return -1;
    out[2] = *t;
    fe_tidy(out+2);
    return fe_zero(t);
}
#endif
#endif
