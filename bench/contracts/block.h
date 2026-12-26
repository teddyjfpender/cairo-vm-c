#ifndef CVM_BLOCK_H
#define CVM_BLOCK_H
#include "routes.h"

/* Prepared inputs are borrowed for the duration of the call. No mutable
 * state may be shared across simultaneous calls. */
typedef struct {
    const RouteCall *calls;
    size_t count;
    const RouteTx *context;
} BlockTx;

typedef struct {
    size_t steps, calls, syscalls, writes, events;
} BlockCounts;

/* Receipt arrays and their backing storage expire at the next transaction.
 * A consumer may copy the data. It must not mutate or re-enter the VM. */
typedef void (*BlockSink)(void *user, size_t index, const RouteReceipt *receipt);

/* Each successful transaction commits before the next starts. Stop on
 * the first failure and leave exactly the committed prefix visible. The
 * caller owns counts[n]. Only counts[0..*done) are initialized. The last
 * receipt is provided separately, including any failing transaction.
 * Caller manages cache and snapshot lifetime across blocks. */
CvmError route_block(RouteVM *vm, const BlockTx *tx, size_t n,
                     BlockCounts *counts, RouteReceipt *last, size_t *done,
                     BlockSink sink, void *user);
#endif
