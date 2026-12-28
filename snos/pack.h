#ifndef SNOS_PACK_H
#define SNOS_PACK_H
#include "os.h"

/* Private, fixed five-member ZIP32 writer. The caller owns an empty,
 * seekable descriptor. Discard it on any failure, including close. */
typedef struct SnosPack SnosPack;
SnosPack *snos_pack_start(int fd, int store, unsigned workers);
CvmError snos_pack_bytes(void *, const char *, const unsigned char *, size_t);
CvmError snos_pack_end(SnosPack *);
int snos_pack_seal(int fd);
int snos_pack_fd(void);
#endif
