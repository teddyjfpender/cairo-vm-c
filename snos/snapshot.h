#ifndef SNOS_SNAPSHOT_H
#define SNOS_SNAPSHOT_H

#include "registry.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SnosSnapshot SnosSnapshot;

/* Authenticate and open a snos-parent-v1 archive for BF_CHAINED_OS.
 * The application authenticates input->height (>= 10), parent_hash and
 * old_root, and independently pins the exact archive SHA-256, including
 * hints and metering metadata. Keep all inputs immutable until return.
 * No archive bytes, JSON or input references are retained. The engine
 * must outlive the snapshot and any derived images.
 *
 * Up to 1 GiB of newline-terminated NDJSON, one object per line, each
 * bounded by SNOS_INPUT_MAX. The first object contains format, pricing
 * ("chained"), classes (1..SNOS_MAX_KEYS) and accounts (1..65536).
 * Then supply sorted {hash,sierra,casm} records, one classes-only proof
 * and sorted {address,keys,proof} records. Set absent:true only for
 * proven nonmembership. Each keys array is nonempty and sorted.
 * workers is 1..BF_MAX_WORKERS, including the caller.
 *
 * Returns NULL and transfers *out on success. On failure returns a
 * static diagnostic and sets *out to NULL. Optional failed_line reports
 * a one-based record number, or zero on success or non-record errors. */
const char *snos_snapshot_open(const CvmEngine *engine, const SnosInput *input,
                               const void *bytes, size_t size, const unsigned char sha256[32],
                               size_t workers, SnosSnapshot **out, size_t *failed_line);

/* Borrow the bound registry. Do not free it separately. Destroy its
 * sessions and chains before releasing the snapshot. */
SnosRegistry *snos_snapshot_registry(SnosSnapshot *snapshot);
void snos_snapshot_free(SnosSnapshot *snapshot);

#ifdef __cplusplus
}
#endif
#endif
