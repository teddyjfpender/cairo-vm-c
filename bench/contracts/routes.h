#ifndef CVM_ROUTES_H
#define CVM_ROUTES_H
#include "hints.h"
#include "builtin.h"
#include "ec.h"
#include "route_slot.h"

/* Benchmark host for a fixed set of already deployed contracts. All class
 * descriptors, code, tables and hint indices must remain immutable
 * throughout the lifetime of the route VM. */
#define ROUTE_BUILTINS 8
#define ROUTE_EVENT_CELLS 96

typedef struct {
    Felt selector;
    size_t pc, count;
    CvmBuiltin builtins[ROUTE_BUILTINS];
} RouteEntry;

typedef struct {
    Felt address;
    const CvmProgram *code;
    const CvmHints *hints;
    size_t length;
    const RouteEntry *entries;
    size_t count;
} RouteContract;

typedef struct {
    Felt caller, address, selector;
    const Felt *args;
    size_t count;
} RouteCall;

typedef struct {
    Felt address, cells[ROUTE_EVENT_CELLS];
    size_t keys, total;
} RouteEvent;

typedef struct {
    Felt caller, address, selector;
    CvmWord gas;
    size_t steps, count;
    const Felt *data;
} RouteReturn;

typedef struct {
    size_t steps, calls, syscalls, written, emitted;
    const RouteSlot *writes;
    const RouteEvent *events;
    /* One entry per successful call, in return order. */
    size_t returned;
    const RouteReturn *results;
} RouteReceipt;

typedef struct RouteVM RouteVM;

/* Optional Cairo 1 transaction info prefix. For the version-3 fixtures,
 * max_fee is zero and resource bounds are not accessed. sender_version
 * permits the pinned v1-bound account to see its legacy version. The caller owns
 * all inputs until replaced, cleared with NULL, or the host is freed. */
typedef struct {
    Felt sender, version, sender_version, hash, chain_id, nonce;
    const Felt *signature;
    size_t count;
    const Felt *witnesses;
    size_t points;
} RouteTx;
void route_context(RouteVM *vm, const RouteTx *tx);

/* Storage is a complete local snapshot. An absent key is zero. */
RouteVM *route_new(const RouteContract *contracts, size_t count,
                   const RouteSlot *slots, size_t length,
                   const CvmPedersenTable *table, CvmCache *cache);
void route_free(RouteVM *vm);
/* Gas for each top-level call. Zero restores 1,110,000,000. */
void route_gas(RouteVM *vm, CvmWord gas);
/* Unlike route_gas, allow a literal zero budget. */
void route_gas_exact(RouteVM *vm, CvmWord gas);
/* Distinguish even an empty contract panic from an instruction assertion.
 * Returns one and writes the raw return gas only for a contract panic. */
int route_panic_gas(const RouteVM *vm, CvmWord *gas);
/* Optional EC_OP and square root tables. NULL selects the reference. */
void route_curve(RouteVM *vm, const CvmCurveTable *curve, CvmBases *bases);
/* Restore touched storage slots to their initial values. Decoded code
 * and validated address/entry identities remain installed. */
void route_rewind(RouteVM *vm);
CvmError route_read(const RouteVM *vm, RouteSlot *slot);
/* Borrow the last contract panic payload until the next route_execute.
 * An instruction-level assertion failure has no contract panic payload. */
const Felt *route_failure(const RouteVM *vm, size_t *count);
/* Execute a list of calls atomically, including nested callbacks.
 * On error, roll back all storage writes and discard all events. Receipt
 * pointers remain valid until the next transaction or route_free. */
CvmError route_execute(RouteVM *vm, const RouteCall *calls, size_t count,
                       RouteReceipt *receipt);

/* Opt-in Sierra-only handler profile. Same raw top-level gas as route_execute.
 * Nested CallContract packets pay the 0.14.4 handler and child entry costs.
 * A child panic returns a failure packet. VM errors still abort the batch.
 * Supply a disjoint caller-owned message buffer. Only [0,count) is public
 * on success. count is zero on transaction failure. See formal/Calls.md. */
typedef struct {
    Felt from, to, payload[ROUTE_EVENT_CELLS];
    size_t count;
} RouteMessage;
typedef struct {
    RouteMessage *data;
    size_t capacity, count;
} RouteMessages;
CvmError route_execute_effects(RouteVM *vm, const RouteCall *calls, size_t count,
                               RouteReceipt *receipt, RouteMessages *messages);
#endif
