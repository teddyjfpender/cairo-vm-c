#ifndef SNOS_INDEX_H
#define SNOS_INDEX_H

#include "snos.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Index a trusted snos-parent-v1 archive at ingestion. This performs the
 * complete snapshot import, including class compilation and every proof.
 * Pin the SHA-256 of the returned index independently before serving it.
 * On success the caller frees *out. Failure returns a static diagnostic
 * and clears both outputs. No input or engine references are retained. */
const char *snos_index_build(const CvmEngine *engine, const SnosInput *input,
                             const void *archive, size_t bytes, const unsigned char sha256[32],
                             size_t workers, unsigned char **out, size_t *size, size_t *failed_line);

enum { SNOS_INDEX_MAX = 5 * 1024 * 1024 };
/* Supply exactly length bytes from this offset of the original archive.
 * Return 1 on complete success, 0 on failure. Do not retain or modify
 * dst after returning. Calls are serialized but may run on a pool thread.
 * A range store need not be trusted. Bind all calls to the same object. */
typedef int (*SnosReadAt)(void *ctx, size_t offset, unsigned char *dst, size_t length);
typedef struct {
    size_t bytes, records, accounts, classes;
} SnosIndexStats;

/* Reuse authenticated openings across retries or competing candidates
 * at the same height, parent hash and root. The handle owns the index
 * bytes and retains only validated account proofs and class images.
 * Keep engine and range service alive. Single user, no reentry. No
 * candidate result is cached. Every call executes and checks the block.
 * Stats cover only new reads/compilations during that call, including
 * speculative ones. Release the handle to release cached parent data. */
typedef struct SnosIndex SnosIndex;
const char *snos_index_open(const CvmEngine *engine, const SnosInput *input,
                            const unsigned char *index, size_t size, const unsigned char sha256[32],
                            SnosReadAt read, void *ctx, size_t workers, SnosIndex **out,
                            SnosIndexStats *stats);
const char *snos_index_run(SnosIndex *reader, BfSession *session, const SnosInput *input,
                           const SnosWorkspace *space, SnosPrepared *out, SnosReport *report,
                           SnosIndexStats *stats);
void snos_index_free(SnosIndex *reader);

/* Prepare one nonempty block with full witness capture. The SHA-256 pin
 * is for the trusted INDEX (which authenticates the record digests), not
 * the archive. Supply immutable inputs, the same engine as the exclusive
 * session, nonoverlapping arenas and 1..BF_MAX_WORKERS. Each used record
 * is verified before parsing. Unread bytes are not audited. No fallback.
 * On success, results borrow only the workspace as for snos_prepare.
 * On failure out is empty. Report and stats are optional. */
const char *snos_index_prepare(const CvmEngine *engine, BfSession *session,
                               const SnosInput *input, const SnosWorkspace *space,
                               const unsigned char *index, size_t size,
                               const unsigned char sha256[32], SnosReadAt read, void *ctx,
                               size_t workers, SnosPrepared *out, SnosReport *report,
                               SnosIndexStats *stats);

#ifdef __cplusplus
}
#endif
#endif
