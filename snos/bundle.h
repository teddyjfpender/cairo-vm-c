#ifndef SNOS_BUNDLE_H
#define SNOS_BUNDLE_H
#include "index.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build a seekable, independently compressed copy of a verified parent.
 * archive_sha256 pins the whole original snapshot. Destination must be
 * new in a private directory. Success returns the SHA-256 of the BUNDLE
 * DIRECTORY. Retain this separate pin in trusted state. A late sync
 * error can leave a complete destination without a success receipt. */
const char *snos_bundle_save(const CvmEngine *engine, const SnosInput *input,
                             const void *archive, size_t bytes, const unsigned char archive_sha256[32],
                             size_t workers, const char *dest, unsigned char directory_sha256[32],
                             size_t *failed_line);

typedef struct SnosBundle SnosBundle;
/* Read a pinned directory, then only requested compressed records.
 * size is the entire bundle length. Keep source and engine alive.
 * The borrowed index supports snos_index_run under the same lifetime,
 * worker, parent and single-user rules as snos_index_open. Only free
 * the bundle. Unread records are not verified until first access. */
const char *snos_bundle_open(const CvmEngine *engine, const SnosInput *input,
                             size_t size, const unsigned char directory_sha256[32],
                             SnosReadAt read, void *ctx, size_t workers, SnosBundle **out);
SnosIndex *snos_bundle_index(SnosBundle *bundle);
/* Actual bytes transferred through read, including directory bytes. */
size_t snos_bundle_bytes(const SnosBundle *bundle);
void snos_bundle_free(SnosBundle *bundle);

#ifdef __cplusplus
}
#endif
#endif
