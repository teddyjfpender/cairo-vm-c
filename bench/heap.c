/* Single-thread test counters for references resolved by the GNU linker.
 * Link into the test executable or route test library only. */
#include <stddef.h>

static size_t calls;

void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t width);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);

void *__wrap_malloc(size_t n)
{
    ++calls;
    return __real_malloc(n);
}

void *__wrap_calloc(size_t n, size_t width)
{
    ++calls;
    return __real_calloc(n,width);
}

void *__wrap_realloc(void *p, size_t n)
{
    ++calls;
    return __real_realloc(p,n);
}

void __wrap_free(void *p)
{
    ++calls;
    __real_free(p);
}

size_t cvm_heap_calls(void)
{
    return calls;
}
