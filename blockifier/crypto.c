/* secp256k1 and secp256r1 for the curve syscalls, by OpenSSL. cairo-vm-c reads
 * the packets, keeps the handles and compares coordinates with the prime. */
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/obj_mac.h>
#include <string.h>
#include "crypto.h"

void bf_curves_free(BfCurves *c)
{
    EC_GROUP_free(c->groups[0]);
    EC_GROUP_free(c->groups[1]);
    BN_CTX_free(c->ctx);
    memset(c, 0, sizeof *c);
}

/* Do not rely on the machine byte order of a limb. */
static int get_u256(BIGNUM *out, const CvmU256 *x)
{
    unsigned char bytes[32];
    size_t i;
    for (i = 0; i < 32; ++i)
        bytes[i] = (unsigned char)(x->limb[i/8] >> (8*(i%8)));
    return BN_lebin2bn(bytes, 32, out) != NULL;
}

static int put_u256(CvmU256 *out, const BIGNUM *x)
{
    unsigned char bytes[32];
    size_t i;
    if (BN_bn2lebinpad(x, bytes, 32) != 32)
        return 0;
    memset(out, 0, sizeof *out);
    for (i = 0; i < 32; ++i)
        out->limb[i/8] |= (unsigned long)bytes[i] << (8*(i%8));
    return 1;
}

/* Both curves have cofactor one. The provider checks curve membership. Only the
 * two expected point errors mean that there is no such point. Every other error
 * must fail the attempt instead of changing its consensus outcome. */
static int read_point(const EC_GROUP *group, BN_CTX *ctx, const CvmSecpPoint *from,
                      int compressed, int odd, EC_POINT *p, BIGNUM *x, BIGNUM *y)
{
    unsigned long reason;
    int ok, marked;
    if (!get_u256(x, &from->x) || (!compressed && !get_u256(y, &from->y)))
        return CVM_HOST_FAIL;
    marked = ERR_set_mark();
    if (compressed)
        ok = EC_POINT_set_compressed_coordinates(group, p, x, odd, ctx);
    else if (BN_is_zero(x) && BN_is_zero(y))
        ok = EC_POINT_set_to_infinity(group, p);
    else
        ok = EC_POINT_set_affine_coordinates(group, p, x, y, ctx);
    reason = ERR_peek_last_error();
    if (marked)
        ERR_pop_to_mark();
    else if (!ok)
        ERR_clear_error();
    if (ok)
        return CVM_HOST_OK;
    return ERR_GET_LIB(reason) == ERR_LIB_EC &&
           ERR_GET_REASON(reason) == (compressed ? EC_R_INVALID_COMPRESSED_POINT
                                                 : EC_R_POINT_IS_NOT_ON_CURVE)
           ? CVM_HOST_NONE : CVM_HOST_FAIL;
}

static int write_point(const EC_GROUP *group, BN_CTX *ctx, const EC_POINT *p,
                       CvmSecpPoint *out, BIGNUM *x, BIGNUM *y)
{
    if (EC_POINT_is_at_infinity(group, p)) {
        memset(out, 0, sizeof *out);
        return CVM_HOST_OK;
    }
    return EC_POINT_get_affine_coordinates(group, p, x, y, ctx) &&
           put_u256(&out->x, x) && put_u256(&out->y, y) ? CVM_HOST_OK : CVM_HOST_FAIL;
}

static int answer(const EC_GROUP *group, BN_CTX *ctx, const CvmSecp *q, CvmSecpPoint *out,
                  EC_POINT *a, EC_POINT *b, BIGNUM *x, BIGNUM *y)
{
    int status;
    status = read_point(group, ctx, &q->a, q->op == CVM_SECP_FROM_X, q->odd, a, x, y);
    /* The operands of ADD and MUL are points that this function has returned. */
    if (q->op == CVM_SECP_ADD && status == CVM_HOST_OK)
        status = read_point(group, ctx, &q->b, 0, 0, b, x, y);
    if (status != CVM_HOST_OK)
        return status == CVM_HOST_NONE && q->op != CVM_SECP_NEW && q->op != CVM_SECP_FROM_X
               ? CVM_HOST_FAIL : status;
    if (q->op == CVM_SECP_ADD && !EC_POINT_add(group, a, a, b, ctx))
        return CVM_HOST_FAIL;
    if (q->op == CVM_SECP_MUL &&
        (!get_u256(x, &q->scalar) || !EC_POINT_mul(group, a, NULL, a, x, ctx)))
        return CVM_HOST_FAIL;
    return write_point(group, ctx, a, out, x, y);
}

int bf_secp(BfCurves *c, const CvmSecp *q, CvmSecpPoint *out)
{
    EC_GROUP **group;
    EC_POINT *a, *b;
    BIGNUM *x, *y;
    int status;
    if (q->curve != CVM_SECP256K1 && q->curve != CVM_SECP256R1)
        return CVM_HOST_CANNOT;
    if (q->op != CVM_SECP_NEW && q->op != CVM_SECP_FROM_X && q->op != CVM_SECP_ADD &&
        q->op != CVM_SECP_MUL)
        return CVM_HOST_CANNOT;
    group = c->groups + (q->curve == CVM_SECP256R1);
    if (!c->ctx)
        c->ctx = BN_CTX_new();
    if (!*group)
        *group = EC_GROUP_new_by_curve_name(q->curve == CVM_SECP256R1 ? NID_X9_62_prime256v1
                                                                      : NID_secp256k1);
    if (!c->ctx || !*group)
        return CVM_HOST_FAIL;
    a = EC_POINT_new(*group);
    b = EC_POINT_new(*group);
    BN_CTX_start(c->ctx);
    x = BN_CTX_get(c->ctx);
    y = BN_CTX_get(c->ctx);
    status = a && b && y ? answer(*group, c->ctx, q, out, a, b, x, y) : CVM_HOST_FAIL;
    BN_CTX_end(c->ctx);
    EC_POINT_free(a);
    EC_POINT_free(b);
    return status;
}
