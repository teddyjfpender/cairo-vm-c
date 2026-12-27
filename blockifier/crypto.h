#ifndef BF_CRYPTO_H
#define BF_CRYPTO_H
#include <openssl/ec.h>
#include "engine.h"

/* Curve arithmetic for the secp callback. Zero-initialize. Each group is made
 * when it is first needed and serves all later calls of its executor. */
typedef struct {
    BN_CTX *ctx;
    EC_GROUP *groups[2];
} BfCurves;
/* Answer one question of cairo-vm-c: CVM_HOST_OK, CVM_HOST_NONE when NEW or
 * FROM_X names no point, CVM_HOST_FAIL for any fault of the provider. */
int bf_secp(BfCurves *curves, const CvmSecp *question, CvmSecpPoint *out);
void bf_curves_free(BfCurves *curves);
#endif
