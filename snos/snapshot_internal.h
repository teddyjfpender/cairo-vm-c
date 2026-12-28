#ifndef SNOS_SNAPSHOT_INTERNAL_H
#define SNOS_SNAPSHOT_INTERNAL_H
#include "index.h"
#include "loader.h"

struct SnosSnapshot {
    SnosRegistry *registry;
    SnosParent *parent;
    size_t count;
    SnosAccount *accounts[];
};

/* Canonical big-endian integers and felts. Each row starts with a u32
 * length including LF and SHA-256 over exactly those bytes. */
#define INDEX_TAG "SNOSIDX1"
enum { INDEX_HEADER = 48, ROW_BYTES = 36, CLASS_ROW = ROW_BYTES+64, ACCOUNT_ROW = ROW_BYTES+32 };
static inline size_t snos_index_size(size_t classes, size_t accounts) {
    return INDEX_HEADER + ROW_BYTES*2 + classes*CLASS_ROW + accounts*ACCOUNT_ROW;
}
const BfClass *snos_index_code(const SnosIndex *reader, const SnosClassIndex *opening,
                               const Felt *hash);
int snos_snapshot_sha(const void *bytes, size_t n, unsigned char out[32]);
int snos_snapshot_header(const char *bytes, size_t n, size_t *classes, size_t *accounts);
const char *snos_snapshot_class(const char *bytes, size_t n, SnosClassSource *out);
const char *snos_snapshot_account(struct json_object *j, const SnosInput *input,
                                  const SnosAccount *previous, int ordered,
                                  const CvmPedersenTable *table, size_t workers, SnosAccount **out);
#endif
