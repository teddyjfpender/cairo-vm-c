/* Quantify over every LP64 span and every possible PC, including a
 * stop in immediate data. No bounded loop or assumed successful path. */
#include <assert.h>
#include <limits.h>
#include "copy_limit.h"

extern size_t nondet_word(void);
extern _Bool nondet_bool(void);

int main(void)
{
    size_t pc = nondet_word(), halt = nondet_word(), budget = nondet_word();
    size_t span = nondet_word(), index = nondet_word(), n;
    int immediate = nondet_bool();
    size_t width = immediate ? 2 : 1;
    /* cvm_prepare validated every instruction and run_class checked
     * equality with the halt offset before dispatch. */
    __CPROVER_assume(span <= (ULONG_MAX-pc)/width && pc != halt);
    n = cvm_copy_limit(pc,halt,span,budget,immediate);
    assert(n <= span && n <= budget);
    if (index < n) assert(pc + width * index != halt);
    /* Maximality matters too. Returning a safe empty prefix would
     * otherwise pass the safety obligations and inhibit progress. */
    assert(n == budget || n == span || pc + width * n == halt);
    if (budget && span) assert(n > 0);
    return 0;
}
