#ifndef CVM_COPY_LIMIT_H
#define CVM_COPY_LIMIT_H
#include <stddef.h>

/* Identical, hint-free decoded copies with a validated code span.
 * Stop is checked before fetch. A PC inside immediate data cannot halt. */
static size_t cvm_copy_limit(size_t pc, size_t halt, size_t span,
                             size_t budget, int immediate)
{
    size_t distance, count;
    count = span < budget ? span : budget;
    if (halt <= pc) return count;
    distance = halt-pc;
    if (immediate) {
        if (distance & 1) return count;
        distance /= 2;
    }
    return distance < count ? distance : count;
}
#endif
