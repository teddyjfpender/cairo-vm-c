#ifndef BF_CRYPTO_H
#define BF_CRYPTO_H
#include "execute_internal.h"

const char *bf_crypto_name(BfSyscall op, size_t *width);
/* Caller supplies a validated request of the indicated width and response
 * capacity for six words. Gas and success have already been initialized. */
CvmError bf_crypto(BfFrame *f, Cvm *v, BfSyscall op, const CvmValue *x,
                   CvmValue *out, size_t *n);
void bf_crypto_free(BfFrame *f);
#endif
