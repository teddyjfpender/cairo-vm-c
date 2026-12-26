#include "block.h"
#include <string.h>
#ifdef CVM_COUNT_BLOCK
#include <valgrind/callgrind.h>
#endif

CvmError route_block(RouteVM *vm, const BlockTx *tx, size_t n,
                     BlockCounts *counts, RouteReceipt *last, size_t *done,
                     BlockSink sink, void *user)
{
    size_t i;
    CvmError error;
    if (!done) return CVM_OPERAND;
    *done = 0;
    if (!vm || !last || (n && (!tx || !counts))) return CVM_OPERAND;
    memset(last,0,sizeof *last);
    error = CVM_OK;
#ifdef CVM_COUNT_BLOCK
    CALLGRIND_START_INSTRUMENTATION;
#endif
    for (i = 0; i < n; ++i) {
        route_context(vm,tx[i].context);
        error = route_execute(vm,tx[i].calls,tx[i].count,last);
        if (error) break;
        counts[i].steps = last->steps;
        counts[i].calls = last->calls;
        counts[i].syscalls = last->syscalls;
        counts[i].writes = last->written;
        counts[i].events = last->emitted;
        if (sink) sink(user,i,last);
    }
    route_context(vm,NULL);
    *done = i;
#ifdef CVM_COUNT_BLOCK
    CALLGRIND_STOP_INSTRUMENTATION;
#endif
    return error;
}
