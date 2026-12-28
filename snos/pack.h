#ifndef SNOS_PACK_H
#define SNOS_PACK_H
#include "os.h"

/* Private, fixed five-member ZIP32 writer. The caller owns an empty,
 * seekable descriptor. Discard it on any failure, including close. */
typedef struct SnosPack SnosPack;
SnosPack *snos_pack_start(int fd, int store, unsigned workers);
/* Memory member only. For DEFLATE, replace the caller's fallback buffer
 * with one writable slab, valid until the next pack call. Pass its filled
 * prefix to snos_pack_bytes. Only the last slab may be partial. STORE
 * keeps the fallback. The slab size is a whole number of PIE cells. */
enum { SNOS_PACK_CHUNK = 8192*40 };
CvmError snos_pack_window(SnosPack *, unsigned char **, size_t *);
CvmError snos_pack_bytes(void *, const char *, const unsigned char *, size_t);
CvmError snos_pack_end(SnosPack *);
int snos_pack_seal(int fd);
int snos_pack_fd(void);
#endif
