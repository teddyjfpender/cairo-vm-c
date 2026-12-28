#ifndef SNOS_LOAD_CLASS_H
#define SNOS_LOAD_CLASS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "blockifier.h"

struct json_object;

/* Compile an authenticated Cairo 1 CASM object. The caller must pin the
 * exact class, including its hint map. Reject duplicate JSON keys before
 * building the tree. This loader does not verify hashes
 * or bind a class to a state root. JSON is borrowed during the call only.
 * Supply the standard prime, bytecode, hints, three entry point groups
 * and optional compiler_version and bytecode_segment_lengths. Only flat
 * segmentation is priced. Limits per class are 1,000,000 words and
 * segments, 100,000 hints, 8,192 entries and 512 hex digits per immediate.
 * Destroy each returned image with cvm_class_destroy before its engine.
 * On failure return NULL and optionally set *why to a static diagnostic. */
CvmClass *snos_load_class(const CvmEngine *engine, struct json_object *casm,
                          const char **why);

/* As above, plus Blockifier admission costs. Pass BF_PUBLIC_OS or
 * BF_CHAINED_OS. Cache by engine, authenticated class and pricing profile.
 * On success writes dest->image and both resource estimates. Sets
 * code_bytes=0 for existing classes. DECLARE additionally requires the
 * authenticated Sierra and ABI lengths, unavailable from CASM alone.
 * For DECLARE set code_bytes to 32 * (bytecode words + Sierra words)
 * plus ABI bytes after validating the metadata and checking overflow.
 * Caller supplies compiled hashes, migration flag and Sierra metering.
 * The return value and dest->image refer to the same owned image.
 * Failure leaves dest unchanged. */
CvmClass *snos_load_costed(const CvmEngine *engine, struct json_object *casm,
                           int chained, BfClass *dest, const char **why);

/* For existing classes with V2 commitments. Also set compiled_hash and
 * compiled_hash_v2 to the V2 hash. Hash, price and compile one shared
 * decoding of the bytecode. Still requires pinned hints and membership. */
CvmClass *snos_load_v2(const CvmEngine *engine, struct json_object *casm,
                       int chained, BfClass *dest, const char **why);

#ifdef __cplusplus
}
#endif
#endif
