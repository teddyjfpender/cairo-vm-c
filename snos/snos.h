#ifndef SNOS_H
#define SNOS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "host_json.h"
#include "os.h"
#include "account.h"

/* BfRead for contract storage, class hashes and nonces. The context is
 * a SnosParent. Delegate declared and compiled maps to a class registry. */
int snos_parent_read(void *parent, BfSpace space, const Felt *address,
                     const Felt *key, Felt *value);

/* Verify a BF_COMPILED_HASH leaf with the class registry at the same
 * authenticated parent. Return exactly 1 on success, including a proven
 * zero. This callback is never used for contract metadata or storage. */
typedef int (*SnosClassCheck)(void *context, const SnosInput *input,
                             const Felt *class_hash, const Felt *compiled_hash);

/* Optional audit of an unmodified snos_host_run capture. Requires the
 * complete hydrated OS read set, including reads from reverted calls.
 * Missing verifier rejects any compiled hash. On error, *failed_row is
 * the zero-based index in os_reads or SIZE_MAX for a non-row error.
 * Success returns NULL and sets *failed_row to SIZE_MAX. Output optional.
 * Run snos_parent_check separately to check the child commitment. */
const char *snos_parent_check_reads(const SnosParent *parent, const SnosInput *input,
                                   const SnosCapture *capture, SnosClassCheck check_class,
                                   void *context, size_t *failed_row);

/* Transition callback for storage and nonce updates to existing accounts.
 * Context is the verified SnosParent bound to the input. */
const char *snos_parent_check(void *parent, const SnosInput *s, const SnosCapture *c);

const char *snos_parent_check_with_table(const SnosParent *parent, const SnosInput *s,
                                         const SnosCapture *c, const CvmPedersenTable *table);

/* As above, using up to six workers for independent account updates. */
const char *snos_parent_check_parallel(const SnosParent *parent, const SnosInput *s,
                                       const SnosCapture *c, const CvmPedersenTable *table,
                                       size_t workers);

/* Compose the mainnet parser, Blockifier capture and OS VM in one process.
 * Inputs and the two malloc arenas must be disjoint. The decoded envelopes
 * and capture are views into the arenas. Reuse them after this call. */
typedef struct {
    void *decode, *capture;
    size_t decode_size, capture_size;
} SnosWorkspace;

typedef struct {
    BfSession *session;
    BfRead read;
    BfResolve resolve;
    size_t workers;
    int keep_raw_reads;
    void *context;
    /* Check all openings and derive the child commitment from the parent
     * and the complete write set. Return NULL only on success. */
    const char *(*transition)(void *, const SnosInput *, const SnosCapture *);
    int keep_witness; /* copy committed call arguments and VM accesses */
} SnosState;

typedef struct {
    void *context;
    /* Supply a trusted compiled program, capacities and hint implementation
     * for exactly this OS version. No program or hint defaults are selected.
     * The six public boundary words are set by the caller of prepare. */
    const char *(*prepare)(void *, const SnosInput *, const SnosDecoded *,
                           const SnosCapture *, SnosPlan *, SnosHints *);
    /* Reject open scopes or incomplete hint consumption. Called on success
     * only. Host scratch remains caller-owned, including on failure. */
    const char *(*finish)(void *, const SnosRun *);
} SnosProvider;

typedef struct {
    size_t tx_index, decoded_bytes, capture_bytes;
    SnosHostStatus host;
    SnosHostError error;
    CvmError vm;
    SnosStats os;
} SnosReport;

/* Execute and validate the block without a hint provider. On success
 * these views borrow the two workspace arenas until overwritten. All
 * transaction, receipt, effect and transition checks match snos_block.
 * This is the input to OS hint generation, not a PIE or proof. */
typedef struct { SnosDecoded decoded; SnosCapture capture; } SnosPrepared;
const char *snos_prepare(const SnosInput *input, const SnosWorkspace *space,
                         const SnosState *state, SnosPrepared *out, SnosReport *report);

/* input must be an unmodified parse result anchored to a trusted header.
 * Empty blocks use the system proofs carried by snos_input_fetch_system.
 * For nonempty blocks the embedding node supplies state and class access.
 * This library does not yet include a mainnet OS hint provider.
 * Success transfers *out to caller. Free it using snos_free.
 * Any error returns a diagnostic and leaves *out NULL. */
const char *snos_block(const SnosInput *input, const SnosWorkspace *space,
                       const SnosState *state, const SnosProvider *provider,
                       SnosRun **out, SnosReport *report);

#ifdef __cplusplus
}
#endif
#endif
