#ifndef SNOS_ACCOUNT_H
#define SNOS_ACCOUNT_H

#include "fresh.h"
#include "curve.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An authenticated account or proven absent address, owned and immutable.
 * The RPC contract, parent hash, old state root and requested storage paths
 * are bound together. Unknown keys do not read as zero. */
typedef struct SnosAccount SnosAccount;
typedef struct { Felt address, class_hash, nonce, storage_root; } SnosLeaf;
/* A single RPC request and deletion probe remain limited to 256 keys.
 * Offline openings can merge multiple responses from the same parent. */
enum { SNOS_MAX_KEYS = 256, SNOS_MAX_OPEN_KEYS = 1024 };
const SnosLeaf *snos_leaf(const SnosAccount *account);
/* Borrow the terminal contract digest, zero for a proven absence. */
const Felt *snos_leaf_hash(const SnosAccount *account);
int snos_account_exists(const SnosAccount *account);
int snos_storage(const SnosAccount *account, const Felt *key, Felt *value);
/* Build the initial index from verified openings in strictly increasing
 * address order, with one combined proof per address. This initial view
 * borrows each account but copies the pointer list. Accounts returned by
 * snos_parent_get are borrowed until the parent is freed. */
typedef struct SnosParent SnosParent;
SnosParent *snos_parent_create(const SnosInput *s, SnosAccount *const *accounts, size_t n);
/* Extend the read set at the current parent, including after advance.
 * Supply 1..65536 new authenticated openings in increasing address order.
 * Existing addresses require a strict superset of the original keys and
 * their unchanged values. All proofs must bind to this exact parent.
 * No keys may be dropped. The union is limited to 65536 accounts.
 * On success the new parent retains its own references. The old parent
 * and all caller-owned accounts can be released independently. On
 * failure returns NULL and leaves every input unchanged. */
SnosParent *snos_parent_extend(const SnosParent *p, SnosAccount *const *more, size_t count);
const SnosAccount *snos_parent_get(const SnosParent *p, const Felt *address);

/* Patricia inner-node facts for OS hints. The binary children are in
 * left/right order. Edge paths use their low length bits (1..251). */
typedef enum { SNOS_PATRICIA_BINARY, SNOS_PATRICIA_EDGE } SnosPreimageKind;
typedef struct {
    SnosPreimageKind kind;
    union {
        struct { Felt left, right; } binary;
        struct { Felt child, path; unsigned length; } edge;
    };
} SnosPreimage;
typedef struct SnosClassIndex SnosClassIndex;

/* Copy both authenticated tree roots into distinct outputs. Access the
 * contract index through the parent and a storage index through its own
 * account. A lookup copies an authenticated preimage without rehashing
 * or allocating. It includes shared original facts, so reachability must
 * be established by walking from the desired root. Unopened siblings
 * and leaves do not supply preimages. Failure leaves outputs untouched. */
int snos_parent_roots(const SnosParent *p, Felt *contracts, Felt *classes);
int snos_parent_preimage(const SnosParent *p, const Felt *hash, SnosPreimage *out);
int snos_storage_preimage(const SnosAccount *a, const Felt *hash, SnosPreimage *out);
int snos_class_preimage(const SnosClassIndex *index, const Felt *hash, SnosPreimage *out);

/* Extend the sorted original request with paths needed to collapse deleted
 * branches. Pass all deleted keys together. The output array must hold
 * SNOS_MAX_KEYS entries. A zero return indicates an unsupported request.
 * Refetch only when the returned count exceeds the original count. */
size_t snos_deletion_keys(const SnosAccount *a, const Felt *deletions, size_t n,
                          Felt keys[SNOS_MAX_KEYS]);

/* Use one row per changed key. The nonce field selects storage (0), nonce
 * (1) or a deployment (SNOS_DEPLOY). Nonce and deployment rows use key 0.
 * A deployment requires authenticated absence, before=0 and a nonzero
 * class hash in after. The registry must check membership of that class.
 * The class trie is unchanged. A deletion that would merge an unopened
 * sibling fails. Include a key in that subtree when fetching.
 * Failure leaves root untouched. */
enum { SNOS_DEPLOY = 2 };
typedef struct { Felt address, key, before, after; int nonce; } SnosChange;
int snos_parent_root(const SnosParent *parent, const SnosChange *rows, size_t n,
                     const CvmPedersenTable *table, Felt *root);
/* Same result and failure semantics. Request 1..64 workers including the
 * caller. Up to six update storage and disjoint contracts subtrees.
 * Shared ancestors are merged once, after all workers finish. */
int snos_parent_root_parallel(const SnosParent *parent, const SnosChange *rows, size_t n,
                              const CvmPedersenTable *table, size_t workers, Felt *root);
/* Verify the parent identity and new root against the supplied block.
 * Returns a new, independent snapshot bound to input->block_hash, or
 * NULL without modifying parent. The caller authenticates the header,
 * class membership and execution journal. Read keys remain unchanged.
 * Release with snos_parent_free, independently of the original openings. */
SnosParent *snos_parent_advance(const SnosParent *parent, const SnosInput *input,
                               const SnosChange *rows, size_t count,
                               const CvmPedersenTable *table, size_t workers);
int snos_parent_matches(const SnosParent *parent, const SnosInput *s);
/* Acquire a reference to a live immutable parent, or NULL on failure.
 * Each reference needs one snos_parent_free. For an initial parent,
 * the caller must keep the borrowed accounts alive through the last
 * reference. Advanced parents retain their own accounts. */
SnosParent *snos_parent_retain(SnosParent *p);
void snos_parent_free(SnosParent *p);
void snos_account_free(SnosAccount *account);

/* Verify existing Sierra class commitments at the given parent. Request
 * only class_hashes in starknet_getStorageProof, with empty contract and
 * storage lists. Supply 1..SNOS_MAX_KEYS strictly increasing 251-bit keys
 * and their corresponding nonzero compiled class hashes as canonical
 * field elements. Returns 1 only if all are present and match. This does
 * not hash the caller's class artifacts. All arguments are borrowed. */
int snos_class_open(const struct json_object *proof, const Felt *old_root,
                    const Felt *parent_hash, const Felt *class_hashes,
                    const Felt *compiled_hashes, size_t count);
/* Perform the same checks and retain the verified index independently of
 * all inputs. Returns NULL on failure. The root is borrowed until free. */
SnosClassIndex *snos_class_open_index(const struct json_object *proof, const Felt *old_root,
                                     const Felt *parent_hash, const Felt *class_hashes,
                                     const Felt *compiled_hashes, size_t count);
const Felt *snos_class_root(const SnosClassIndex *index);
/* Share a live immutable proof. Release each reference once. */
SnosClassIndex *snos_class_index_retain(SnosClassIndex *index);
void snos_class_index_free(SnosClassIndex *index);

/* Supply 1..SNOS_MAX_OPEN_KEYS strictly increasing 251-bit keys. The optional
 * Pedersen table is borrowed during the call. The result is independent
 * of all inputs. Proof is the result of starknet_getStorageProof for one
 * address, one key list, no classes. Reject incomplete or extraneous paths. */
SnosAccount *snos_account_open(const struct json_object *proof,
                               const Felt *old_root, const Felt *parent_hash,
                               const Felt *address, const Felt *keys, size_t count,
                               const CvmPedersenTable *table);
/* Authenticate nonmembership of the address. Only the requested storage
 * keys may be read as zero before deployment. */
SnosAccount *snos_account_absent(const struct json_object *proof,
                                 const Felt *old_root, const Felt *parent_hash,
                                 const Felt *address, const Felt *keys, size_t count,
                                 const CvmPedersenTable *table);
/* Same checks with one optional immutable opening, including one from
 * a different block. Reuse only previously verified node digests with
 * an exact match on the complete body. The new header binding, roots,
 * proof parsing, path traversal, key and leaf checks still run.
 * The returned object never borrows any part of the previous account. */
SnosAccount *snos_account_open_reusing(const SnosAccount *previous,
                               const struct json_object *proof,
                               const Felt *old_root, const Felt *parent_hash,
                               const Felt *address, const Felt *keys, size_t count,
                               const CvmPedersenTable *table);
/* As above, with 1..64 workers including the caller. Up to six verify
 * independent node bodies on large proofs. Pass NULL for previous on
 * the first call. No inputs are retained after return. */
SnosAccount *snos_account_open_parallel(const SnosAccount *previous,
                               const struct json_object *proof,
                               const Felt *old_root, const Felt *parent_hash,
                               const Felt *address, const Felt *keys, size_t count,
                               const CvmPedersenTable *table, size_t workers);
/* Same checks, at most SNOS_MAX_KEYS in one bounded HTTPS request pinned
 * to input->parent_hash.
 * Initialize libcurl once before use. Returns NULL on success. */
const char *snos_account_fetch(const SnosInput *input, const Felt *address,
                               const Felt *keys, size_t count,
                               const CvmPedersenTable *table, SnosAccount **out);

/* Collect and verify the advertised mainnet storage/nonce changes. No
 * transaction execution is implied. The resulting parent covers write
 * keys, not arbitrary unmodified reads. Keep this object until all users
 * have finished. Callers must not mutate or free individual fields. */
typedef struct {
    SnosParent *parent;
    SnosAccount **accounts;
    SnosChange *changes;
    size_t count, writes, deletions, requests, batches;
    size_t embedded; /* Account proofs opened from the original block batch. */
} SnosDelta;
const char *snos_delta_fetch(const SnosInput *s, const CvmPedersenTable *table,
                             SnosDelta **out);
/* Same checks, no networking. Requires all needed proofs in input->before
 * and/or input->alias_proof. Returns a diagnostic and no partial state
 * when other accounts, keys or deletion siblings must be fetched. */
const char *snos_delta_embedded(const SnosInput *s, const CvmPedersenTable *table,
                                SnosDelta **out);
/* Capture additional parent proof batches (including deletion siblings)
 * as a separate JSON document, at most SNOS_INPUT_MAX bytes. As with
 * snos_delta_fetch, initialize libcurl first. Free the returned bytes
 * with free(). The block RPC batch is still needed for replay. */
const char *snos_delta_capture(const SnosInput *s, const CvmPedersenTable *table,
                               SnosDelta **out, char **bytes, size_t *length);
/* Offline only. Borrows the document during the call, derives all queries
 * again from s and verifies every opening and the resulting child root.
 * No network fallback. The requests and batches counters stay zero. */
const char *snos_delta_replay(const SnosInput *s, const CvmPedersenTable *table,
                              SnosDelta **out, const char *bytes, size_t length);
void snos_delta_free(SnosDelta *d);

#ifdef __cplusplus
}
#endif
#endif
