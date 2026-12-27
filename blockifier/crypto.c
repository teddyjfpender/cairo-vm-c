/* VM-facing crypto syscalls from Blockifier. These transform public data.
 * Raw SHA compression requires a caller-selected state and no padding. */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/obj_mac.h>
#include <openssl/sha.h>
#include <stdlib.h>
#include "crypto.h"
#include "keccak.h"

typedef struct {
    int curve;
    EC_POINT *point;
} Point;

typedef struct {
    CvmAddr sha[2];
    BN_CTX *ctx;
    EC_GROUP *groups[2];
    Point *points;
    long segment;
    size_t count, capacity;
} Crypto;

const char *bf_crypto_name(BfSyscall op, size_t *width)
{
    static const struct {
        BfSyscall op;
        size_t width;
        const char *name;
    } names[] = {
        {BF_SYS_KECCAK, 4, "Keccak"},
        {BF_SYS_SHA256_PROCESS_BLOCK, 4, "Sha256ProcessBlock"},
        {BF_SYS_SHA512_PROCESS_BLOCK, 4, "Sha512ProcessBlock"},
        {BF_SYS_SECP256K1_ADD, 4, "Secp256k1Add"},
        {BF_SYS_SECP256K1_GET_POINT_FROM_X, 5, "Secp256k1GetPointFromX"},
        {BF_SYS_SECP256K1_GET_XY, 3, "Secp256k1GetXy"},
        {BF_SYS_SECP256K1_MUL, 5, "Secp256k1Mul"},
        {BF_SYS_SECP256K1_NEW, 6, "Secp256k1New"},
        {BF_SYS_SECP256R1_ADD, 4, "Secp256r1Add"},
        {BF_SYS_SECP256R1_GET_POINT_FROM_X, 5, "Secp256r1GetPointFromX"},
        {BF_SYS_SECP256R1_GET_XY, 3, "Secp256r1GetXy"},
        {BF_SYS_SECP256R1_MUL, 5, "Secp256r1Mul"},
        {BF_SYS_SECP256R1_NEW, 6, "Secp256r1New"}
    };
    size_t i;
    for (i = 0; i < sizeof names / sizeof names[0]; ++i) {
        if (names[i].op == op) {
            if (width)
                *width = names[i].width;
            return names[i].name;
        }
    }
    return NULL;
}

void bf_crypto_free(BfFrame *f)
{
    Crypto *c;
    size_t i;
    if (!f || !f->crypto)
        return;
    c = f->crypto;
    for (i = 0; i < c->count; ++i)
        EC_POINT_free(c->points[i].point);
    free(c->points);
    EC_GROUP_free(c->groups[0]);
    EC_GROUP_free(c->groups[1]);
    BN_CTX_free(c->ctx);
    free(c);
    f->crypto = NULL;
}

static CvmError local(BfFrame *f)
{
    f->e->fault = BF_LOCAL;
    return CVM_LIMIT;
}

static CvmValue word(unsigned long number)
{
    CvmValue r;
    memset(&r, 0, sizeof r);
    r.kind = CVM_FELT;
    r.as.f.limb[0] = number;
    return r;
}

static CvmValue pointer(long segment, size_t offset)
{
    CvmValue r;
    r = word(0);
    r.kind = CVM_PTR;
    r.as.p.seg = segment;
    r.as.p.off = offset;
    return r;
}

static int is_word(const CvmValue *v)
{
    return v->kind == CVM_FELT &&
           !(v->as.f.limb[1] | v->as.f.limb[2] | v->as.f.limb[3]);
}

static CvmError allocate(BfFrame *f, const Cvm *v, long *segment)
{
    size_t s;
    s = f->dispatch.host.next_segment;
    if (!s || s >= f->e->limits.vm.segments || s > LONG_MAX)
        return CVM_LIMIT;
    if (cvm_size(v, (long)s))
        return CVM_CONFLICT;
    f->sizes[s] = 1;
    *segment = (long)s;
    ++f->dispatch.host.next_segment;
    return CVM_OK;
}

static CvmError revert(BfFrame *f, Cvm *v, CvmValue *out, size_t *n, const char *hex)
{
    CvmError error;
    CvmValue data;
    long segment;
    error = allocate(f, v, &segment);
    if (error)
        return error;
    data = word(0);
    if (!felt_parse(&data.as.f, hex))
        return local(f);
    out[1] = word(1);
    out[2] = pointer(segment, 0);
    out[3] = pointer(segment, 1);
    error = cvm_write(v, out[2].as.p, data);
    if (error)
        return error;
    f->sizes[segment] = 2;
    *n = 4;
    return CVM_OK;
}

static CvmError round_usage(BfFrame *f)
{
    BfCall *call;
    BfReceipt *r;
    call = &f->e->calls[f->call];
    r = &f->e->receipt;
    if (call->phase == BF_TRANSFER)
        return CVM_OK;
    if (bf_fee_syscall(&r->primitives, BF_SYS_KECCAK_ROUND, 0, NULL) ||
        (!call->sierra && bf_fee_syscall(&r->usage.vm, BF_SYS_KECCAK_ROUND, 0, NULL)))
        return CVM_LIMIT;
    return CVM_OK;
}

/* No message padding here. The Starknet syscall takes a complete sequence
 * of 17-lane rate blocks. The VM permutation uses eight 25-byte words. */
static CvmError keccak(BfFrame *f, Cvm *v, const CvmValue *x,
                       CvmValue *out, size_t *n)
{
    Felt state[8];
    CvmAddr at, end;
    CvmValue lane;
    size_t len, rounds, i, j, offset;
    unsigned long cost, gas;
    int bad_length, out_of_gas;
    CvmError error;
    if (x[2].kind != CVM_PTR || x[3].kind != CVM_PTR || !is_word(out))
        return CVM_OPERAND;
    at = x[2].as.p;
    end = x[3].as.p;
    if (end.seg != at.seg || end.off < at.off)
        return CVM_ADDRESS;
    len = end.off - at.off;
    if (len && end.off > cvm_size(v, at.seg))
        return CVM_MISSING;
    if (bf_fee_syscall(NULL, BF_SYS_KECCAK_ROUND, 0, &cost) || !cost)
        return local(f);
    rounds = len / 17;
    gas = out[0].as.f.limb[0];
    bad_length = len % 17 != 0;
    out_of_gas = rounds > gas / cost;
    memset(state, 0, sizeof state);
    for (i = 0; i < len; ++i, ++at.off) {
        lane = cvm_read(v, at);
        if (!is_word(&lane))
            return CVM_OPERAND;
        if (bad_length || out_of_gas)
            continue;
        for (j = 0; j < 8; ++j) {
            offset = 8 * (i % 17) + j;
            state[offset/25].limb[offset%25/8] ^=
                ((lane.as.f.limb[0] >> (8*j)) & 255) << (8 * (offset%25%8));
        }
        if (i % 17 == 16) {
            if (!cvm_keccak(state, state))
                return local(f);
            error = round_usage(f);
            if (error)
                return error;
        }
    }
    if (bad_length)
        return revert(f, v, out, n, "0x496e76616c696420696e707574206c656e677468");
    if (out_of_gas)
        return revert(f, v, out, n, "0x4f7574206f6620676173");
    out[0] = word(gas - rounds * cost);
    out[2] = word(state[0].limb[0]);
    out[2].as.f.limb[1] = state[0].limb[1];
    out[3] = word(state[0].limb[2]);
    out[3].as.f.limb[1] = state[0].limb[3] | (state[1].limb[0] << 8);
    *n = 4;
    return CVM_OK;
}

static int read_words(Cvm *v, const CvmValue *p, int wide,
                      unsigned long *data, size_t count)
{
    CvmAddr at;
    CvmValue x;
    size_t i;
    if (p->kind != CVM_PTR)
        return 0;
    at = p->as.p;
    if (count > ULONG_MAX - at.off || at.off + count > cvm_size(v, at.seg))
        return 0;
    for (i = 0; i < count; ++i, ++at.off) {
        x = cvm_read(v, at);
        if (!is_word(&x) || (!wide && (x.as.f.limb[0] >> 32)))
            return 0;
        data[i] = x.as.f.limb[0];
    }
    return 1;
}

static CvmError sha(BfFrame *f, Cvm *v, int wide, const CvmValue *x,
                    CvmValue *out, size_t *n)
{
    Crypto *c;
    CvmAddr *at;
    unsigned long data[16], state[8];
    unsigned char bytes[128];
    SHA256_CTX h256;
    SHA512_CTX h512;
    size_t i, j, width;
    CvmError error;
    c = f->crypto;
    if (!read_words(v, x + 2, wide, state, 8) ||
        !read_words(v, x + 3, wide, data, 16))
        return CVM_OPERAND;
    width = wide ? 8 : 4;
    for (i = 0; i < 16; ++i)
        for (j = 0; j < width; ++j)
            bytes[i*width + j] = (unsigned char)(data[i] >> (8*(width-1-j)));
    if (wide) {
        memset(&h512, 0, sizeof h512);
        for (i = 0; i < 8; ++i)
            h512.h[i] = state[i];
        SHA512_Transform(&h512, bytes);
        for (i = 0; i < 8; ++i)
            state[i] = h512.h[i];
    } else {
        memset(&h256, 0, sizeof h256);
        for (i = 0; i < 8; ++i)
            h256.h[i] = (unsigned int)state[i];
        SHA256_Transform(&h256, bytes);
        for (i = 0; i < 8; ++i)
            state[i] = h256.h[i];
    }
    at = &c->sha[wide];
    if (!at->seg) {
        error = allocate(f, v, &at->seg);
        if (error)
            return error;
    }
    if (at->off > ULONG_MAX - 9 || cvm_size(v, at->seg) != at->off)
        return CVM_CONFLICT;
    out[2] = pointer(at->seg, at->off);
    for (i = 0; i < 8; ++i, ++at->off) {
        error = cvm_write(v, *at, word(state[i]));
        if (error)
            return error;
    }
    f->sizes[at->seg] = 1 + at->off;
    *n = 3;
    return CVM_OK;
}

/* Sierra u256 consists of two unsigned 128-bit felts, low half first.
 * Do not rely on the machine byte order of a Felt. */
static int get_u256(const CvmValue *v, BIGNUM *out)
{
    unsigned char bytes[32];
    size_t i;
    for (i = 0; i < 2; ++i)
        if (v[i].kind != CVM_FELT || v[i].as.f.limb[2] || v[i].as.f.limb[3])
            return 0;
    for (i = 0; i < 32; ++i)
        bytes[i] = (unsigned char)(v[i/16].as.f.limb[i%16/8] >> (8*(i%8)));
    return BN_lebin2bn(bytes, 32, out) ? 1 : -1;
}

static int put_u256(CvmValue *v, const BIGNUM *number)
{
    unsigned char bytes[32];
    size_t i;
    if (BN_bn2lebinpad(number, bytes, 32) != 32)
        return 0;
    v[0] = word(0);
    v[1] = word(0);
    for (i = 0; i < 32; ++i)
        v[i/16].as.f.limb[i%16/8] |= (unsigned long)bytes[i] << (8*(i%8));
    return 1;
}

/* Both curves share a segment but handles are curve-specific. A point
 * occupies an opaque slot six cells wide. The VM stores only its pointer. */
static const EC_POINT *point_at(const Crypto *c, int curve, const CvmValue *handle)
{
    size_t index;
    if (handle->kind != CVM_PTR || handle->as.p.seg != c->segment ||
        handle->as.p.off % 6)
        return NULL;
    index = handle->as.p.off / 6;
    if (index >= c->count || c->points[index].curve != curve)
        return NULL;
    return c->points[index].point;
}

static CvmError save_point(BfFrame *f, Cvm *v, int curve, EC_POINT *p,
                           CvmValue *handle)
{
    Crypto *c;
    Point *points;
    size_t capacity;
    CvmError error;
    c = f->crypto;
    if (!c->segment) {
        error = allocate(f, v, &c->segment);
        if (error)
            return error;
    }
    if (c->count == c->capacity) {
        if (c->capacity > (size_t)-1 / sizeof *points / 2)
            return CVM_LIMIT;
        capacity = c->capacity ? c->capacity * 2 : 8;
        points = realloc(c->points, capacity * sizeof *points);
        if (!points)
            return local(f);
        c->points = points;
        c->capacity = capacity;
    }
    *handle = pointer(c->segment, c->count * 6);
    c->points[c->count].curve = curve;
    c->points[c->count].point = p;
    ++c->count;
    return CVM_OK;
}

static CvmError make_point(BfFrame *f, Cvm *v, int curve, int compressed,
                           const CvmValue *x, CvmValue *out, size_t *n,
                           BIGNUM *a, BIGNUM *b)
{
    const EC_GROUP *group;
    const BIGNUM *prime;
    Crypto *c;
    EC_POINT *p;
    int ok, marked, rc;
    unsigned long reason;
    CvmError result;
    c = f->crypto;
    group = c->groups[curve];
    prime = EC_GROUP_get0_field(group);
    if (!prime)
        return local(f);
    rc = get_u256(x + 2, a);
    if (rc != 1)
        return rc < 0 ? local(f) : CVM_OPERAND;
    if (compressed) {
        if (!is_word(x + 4) || x[4].as.f.limb[0] > 1)
            return CVM_OPERAND;
    } else {
        rc = get_u256(x + 4, b);
        if (rc != 1)
            return rc < 0 ? local(f) : CVM_OPERAND;
    }
    if (BN_cmp(a, prime) >= 0 || (!compressed && BN_cmp(b, prime) >= 0))
        return revert(f, v, out, n, "0x496e76616c696420617267756d656e74");
    p = EC_POINT_new(group);
    if (!p)
        return local(f);
    /* Both curves have cofactor one. The library checks curve membership.
     * Only the two expected point errors encode None. Provider errors must
     * fail the attempt instead of changing its consensus outcome. */
    marked = ERR_set_mark();
    if (compressed)
        ok = EC_POINT_set_compressed_coordinates(group, p, a,
                                                  (int)x[4].as.f.limb[0], c->ctx);
    else if (BN_is_zero(a) && BN_is_zero(b))
        ok = EC_POINT_set_to_infinity(group, p);
    else
        ok = EC_POINT_set_affine_coordinates(group, p, a, b, c->ctx);
    reason = ERR_peek_last_error();
    if (marked)
        ERR_pop_to_mark();
    else if (!ok)
        ERR_clear_error();
    *n = 4;
    if (!ok) {
        EC_POINT_free(p);
        if (ERR_GET_LIB(reason) != ERR_LIB_EC ||
            ERR_GET_REASON(reason) != (compressed ? EC_R_INVALID_COMPRESSED_POINT
                                                   : EC_R_POINT_IS_NOT_ON_CURVE))
            return local(f);
        out[2] = word(1);
        out[3] = word(0);
        return CVM_OK;
    }
    out[2] = word(0);
    result = save_point(f, v, curve, p, out + 3);
    if (result)
        EC_POINT_free(p);
    return result;
}

static CvmError secp(BfFrame *f, Cvm *v, BfSyscall op, int curve,
                     const CvmValue *x, CvmValue *out, size_t *n,
                     BIGNUM *a, BIGNUM *b)
{
    Crypto *c;
    const EC_GROUP *group;
    const EC_POINT *lhs, *rhs;
    EC_POINT *p;
    int multiply, rc;
    CvmError result;
    c = f->crypto;
    group = c->groups[curve];
    if (op == BF_SYS_SECP256K1_NEW || op == BF_SYS_SECP256R1_NEW)
        return make_point(f, v, curve, 0, x, out, n, a, b);
    if (op == BF_SYS_SECP256K1_GET_POINT_FROM_X || op == BF_SYS_SECP256R1_GET_POINT_FROM_X)
        return make_point(f, v, curve, 1, x, out, n, a, b);
    lhs = point_at(c, curve, x + 2);
    if (!lhs)
        return CVM_OPERAND;
    if (op == BF_SYS_SECP256K1_GET_XY || op == BF_SYS_SECP256R1_GET_XY) {
        if (EC_POINT_is_at_infinity(group, lhs)) {
            BN_zero(a);
            BN_zero(b);
        } else if (!EC_POINT_get_affine_coordinates(group, lhs, a, b, c->ctx))
            return local(f);
        if (!put_u256(out + 2, a) || !put_u256(out + 4, b))
            return local(f);
        *n = 6;
        return CVM_OK;
    }
    multiply = op == BF_SYS_SECP256K1_MUL || op == BF_SYS_SECP256R1_MUL;
    rhs = NULL;
    if (multiply) {
        rc = get_u256(x + 3, a);
        if (rc != 1)
            return rc < 0 ? local(f) : CVM_OPERAND;
    } else {
        rhs = point_at(c, curve, x + 3);
        if (!rhs)
            return CVM_OPERAND;
    }
    p = EC_POINT_new(group);
    if (!p)
        return local(f);
    if (multiply)
        rc = EC_POINT_mul(group, p, NULL, lhs, a, c->ctx);
    else
        rc = EC_POINT_add(group, p, lhs, rhs, c->ctx);
    result = rc ? save_point(f, v, curve, p, out + 2) : local(f);
    if (result)
        EC_POINT_free(p);
    *n = 3;
    return result;
}

CvmError bf_crypto(BfFrame *f, Cvm *v, BfSyscall op, const CvmValue *x,
                   CvmValue *out, size_t *n)
{
    Crypto *c;
    int curve;
    CvmError result;
    BIGNUM *a, *b;
    if (!f || !f->e || !v || !x || !out || !n || !bf_crypto_name(op, NULL))
        return CVM_OPERAND;
    if (op == BF_SYS_KECCAK)
        return keccak(f, v, x, out, n);
    if (!f->crypto) {
        f->crypto = calloc(1, sizeof(Crypto));
        if (!f->crypto)
            return local(f);
    }
    if (op == BF_SYS_SHA256_PROCESS_BLOCK || op == BF_SYS_SHA512_PROCESS_BLOCK)
        return sha(f, v, op == BF_SYS_SHA512_PROCESS_BLOCK, x, out, n);
    c = f->crypto;
    curve = op >= BF_SYS_SECP256R1_ADD;
    if (!c->ctx)
        c->ctx = BN_CTX_new();
    if (!c->groups[curve])
        c->groups[curve] = EC_GROUP_new_by_curve_name(curve ? NID_X9_62_prime256v1
                                                             : NID_secp256k1);
    if (!c->ctx || !c->groups[curve])
        return local(f);
    BN_CTX_start(c->ctx);
    a = BN_CTX_get(c->ctx);
    b = BN_CTX_get(c->ctx);
    result = b ? secp(f, v, op, curve, x, out, n, a, b) : local(f);
    BN_CTX_end(c->ctx);
    return result;
}
