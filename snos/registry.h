#ifndef SNOS_REGISTRY_H
#define SNOS_REGISTRY_H

#ifdef __cplusplus
extern "C" {
#endif

#include "snos.h"

/* Existing Sierra classes with V2 commitments, for Invoke-only execution.
 * Use the same engine as the session. The caller independently pins the
 * full CASM (including hints), Sierra version and pricing profile. Only
 * the V2 compiled hash and class membership are checked by the proof.
 * This registry never authenticates a missing class or declaration. */
typedef struct SnosRegistry SnosRegistry;
SnosRegistry *snos_registry_new(const CvmEngine *engine, BfPricing pricing);
/* Feed one class at a time in ascending numeric class hash order. The
 * caller may release the JSON immediately. The registry owns the images.
 * See SNOS_MAX_KEYS for the upper bound on one class proof. */
const char *snos_registry_add(SnosRegistry *r, const Felt *hash,
                              struct json_object *casm, int sierra_gas);
/* Reuse authenticated images without retaining the original parent.
 * share appends one class from a bound source, in the same sorted order
 * as add. Engine and pricing must match. clone returns a new unbound
 * registry with all source classes, or NULL. Both preserve pinned hints,
 * version and metering. Use only if those artifacts remain trusted.
 * Each destination must pass bind with its own complete class proof.
 * The source need only outlive this call. Free either registry first.
 * The engine must outlive all registries and sessions using its images. */
const char *snos_registry_share(SnosRegistry *dst, const SnosRegistry *src, const Felt *hash);
SnosRegistry *snos_registry_clone(const SnosRegistry *src);

/* If the new authenticated parent has exactly the same class root,
 * share the existing class set, index and immutable execution images.
 * No class JSON or second opening is needed. The returned registry is
 * bound and borrows the new parent. NULL on any mismatch. When the root
 * changes, use clone plus bind with a new proof instead. */
SnosRegistry *snos_registry_rebase(const SnosRegistry *src, const SnosInput *input,
                                   SnosParent *parent);

/* Bind to a verified account index and the classes-only storage proof.
 * The registry borrows parent until freed. The JSON proof may be freed
 * after this call. Binding is irreversible on success. */
const char *snos_registry_bind(SnosRegistry *r, const SnosInput *input,
                               SnosParent *parent, const struct json_object *proof);
/* Return a state reader that checks every hydrated read and the complete
 * storage, nonce and deployment transition. The session and registry must outlive use.
 * A distinct session per worker pool allows sharing a bound registry. */
CvmError snos_registry_state(SnosRegistry *r, BfSession *session,
                             size_t workers, SnosState *out);
void snos_registry_free(SnosRegistry *r);

/* A single-writer chain borrows the bound registry, its initial parent
 * and engine. Prepare consecutive nonempty inputs only. The initial proof
 * must cover all future accesses, including deletion siblings and proven
 * absent deployment addresses. Restrict to unchanged classes and V2
 * commitments. Do not concurrently use the same chain or session. */
typedef struct SnosChain SnosChain;
SnosChain *snos_chain_new(SnosRegistry *r, const SnosInput *first);
/* Fork the committed position and witness setting in constant space.
 * NULL on pending work, a NULL source or allocation/retain failure.
 * Share the immutable state, never the arenas, pending job or session.
 * Free either chain first. Both still borrow the original registry and
 * its dependencies. Fork between calls. To advance forks concurrently,
 * use separate sessions, workspaces and independently parsed inputs. */
SnosChain *snos_chain_fork(const SnosChain *source);
/* Opt in between blocks to preserve nested calldata and ordered accesses
 * including reverted calls in the arena. Off by default. */
void snos_chain_set_witness(SnosChain *chain, int enabled);
/* Verify and execute the next block, advancing only on success. On any
 * failure retry with a corrected input/workspace. Results borrow the
 * arenas as in snos_prepare. The decoded request has no reader callbacks.
 * Raw reads are omitted. All hydrated reads and writes are retained. */
const char *snos_chain_prepare(SnosChain *chain, const SnosInput *input,
                               const SnosWorkspace *space, BfSession *session,
                               size_t workers, SnosPrepared *out, SnosReport *report);
/* Alternative to snos_chain_prepare. Run a supplied OS against that
 * capture without executing the block twice. The chain advances only
 * after successful provider finish. Publication is a separate step.
 * On success the caller owns *out. On failure it is NULL. */
const char *snos_chain_block(SnosChain *chain, const SnosInput *input,
                             const SnosWorkspace *space, BfSession *session,
                             size_t workers, const SnosProvider *provider,
                             SnosRun **out, SnosReport *report);
/* Two-phase option for a consumer that may fail or apply backpressure.
 * stage performs the same checks as prepare but retains both snapshots.
 * Until commit/discard/free, keep the input and both arenas alive and
 * unchanged. The const view and its snapshots are borrowed from chain.
 * There is at most one pending block. No reentrant calls from providers. */
typedef struct {
    SnosInput input;
    SnosPrepared job;
    const SnosParent *before, *after;
    const SnosClassIndex *classes;
} SnosPending;
const char *snos_chain_stage(SnosChain *chain, const SnosInput *input,
                             const SnosWorkspace *space, BfSession *session,
                             size_t workers, SnosReport *report);
const SnosPending *snos_chain_pending(const SnosChain *chain);
/* Optional. Retry the OS without re-decoding, re-executing Blockifier
 * or rehashing state. Each successful call returns a new owned run.
 * Once attempted, commit requires the latest attempt to have succeeded. */
const char *snos_chain_run(SnosChain *chain, const SnosProvider *provider,
                           SnosRun **out, SnosReport *report);
/* Acknowledge the exact pending block only after successful consumption.
 * A failed commit leaves it intact. discard releases the child and allows
 * a replacement input at the same height. Neither function frees arenas. */
CvmError snos_chain_commit(SnosChain *chain, const Felt *block_hash);
void snos_chain_discard(SnosChain *chain);
void snos_chain_free(SnosChain *chain);

#ifdef __cplusplus
}
#endif
#endif
