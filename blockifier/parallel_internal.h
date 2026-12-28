#ifndef BF_PARALLEL_INTERNAL_H
#define BF_PARALLEL_INTERNAL_H
#include "parallel.h"
#include "execute_internal.h"

/* One pinned candidate. Parallel workers share these slots under the
 * host callback lock, then the fallback loop owns them exclusively. */
enum { BF_CLASS_SLOTS = 16 };
typedef struct {
    const BfHost *host;
    unsigned used;
    Felt keys[BF_CLASS_SLOTS];
    BfClass values[BF_CLASS_SLOTS];
} BfClassCache;

int bf_pinned_class(void *ctx, const Felt *hash, BfClass *out);

enum { BF_HOT = 32, BF_DELAYS = 16 };
typedef struct { unsigned long tag; unsigned left; } BfHistory;

typedef struct {
    BfHistory *hot;
    BfParallelStats *stats;
    BfRevertSink revert;
    BfWitnessSink witness;
    BfScratch *scratch;
    BfClassCache classes;
} BfRunOptions;

BfStatus bf_serial(void *ctx, const CvmEngine *engine, const BfHost *host,
                   const BfBlock *block, const BfLimits *limits, BfState *state,
                   const BfInput *inputs, size_t count, size_t *index, BfWeight *totals);

/* Only for private transaction overlays on one pinned snapshot. Callers
 * serialize access to the parent. Validation never touches a parent leaf. */
void bf_overlay_clear(BfState *local);
int bf_overlay_read(BfState *parent, BfSpace space, const Felt *a,
                    const Felt *key, Felt *value);
int bf_overlay_current(const BfState *parent, const BfState *local);
BfTurn bf_overlay_check(const BfState *parent, const BfState *local, size_t validated);
unsigned long bf_read_tag(BfSpace space, const Felt *a, const Felt *key);
BfTurn bf_overlay_conflict(const BfState *parent, const BfState *local,
                           size_t validated, unsigned long *tag);
int bf_overlay_publish(BfState *parent, const BfState *local);

/* Membership stamps occupy the low two words of bouncer marks. */
int bf_state_stamp(BfState *s, BfSpace space, const Felt *address,
                   const Felt *key, unsigned limb, unsigned long tx,
                   unsigned long *previous);

/* Session slots own only idle, detached storage. Taking transfers it to
 * the dispatcher until all ordered work, callbacks and joins have ended.
 * A NULL slot keeps the one-shot create/destroy lifetime. */
BfState *bf_state_take(BfState **slot, BfRead read, void *ctx);
void bf_state_release(BfState **slot, BfState *s);
BfBouncer *bf_bouncer_take(BfBouncer **slot, const BfBouncerConfig *config);
void bf_bouncer_release(BfBouncer **slot, BfBouncer *b);

/* Shared candidate boundaries. A runner owns the ordered transaction
 * loop. The caller owns the disposable state and bouncer. */
typedef BfStatus (*BfRun)(void *, const CvmEngine *, const BfHost *,
                          const BfBlock *, const BfLimits *, BfState *,
                          const BfInput *, size_t, size_t *, BfWeight *);
BfStatus bf_run_block(const CvmEngine *engine, const BfHost *host,
                      const BfBlock *block, const Felt *old_hash,
                      const BfBouncerConfig *config,
                      const BfInput *inputs, size_t count, BfSummary *out,
                      BfRun run, BfRunOptions *ctx, BfVisit capture);
#endif
