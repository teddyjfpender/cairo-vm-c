/* FIPS 202. Share the raw permutation with the builtin and syscall.
 * All rates are whole lanes. Only the last block can be partial. */
#include <string.h>
#include "internal.h"
#include "digest.h"

static void sponge(unsigned char *out, size_t left, const unsigned char *in,
                   size_t len, size_t rate, unsigned domain)
{
    CvmWord a[25], lane;
    size_t i, n;

    memset(a,0,sizeof a);
    while (len >= rate) {
        for (i = 0; i < rate; i += 8) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            memcpy(&lane,in+i,8);
#else
            size_t j;
            lane = 0;
            for (j = 0; j < 8; ++j) lane |= (CvmWord)in[i+j] << (8*j);
#endif
            a[i/8] ^= lane;
        }
        cvm_keccak_f(a);
        in += rate;
        len -= rate;
    }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    /* Only the last partial block remains. The native lane bytes are
     * in message order and character accesses may alias the state. */
    for (i = 0; i < len; ++i) ((unsigned char *)&a)[i] ^= in[i];
#else
    for (i = 0; i < len; ++i) a[i/8] ^= (CvmWord)in[i] << (8*(i%8));
#endif
    a[len/8] ^= (CvmWord)domain << (8*(len%8));
    a[rate/8-1] ^= 1UL << 63;
    while (left) {
        cvm_keccak_f(a);
        n = left < rate ? left : rate;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        memcpy(out,a,n);
#else
        for (i = 0; i < n; ++i) out[i] = (unsigned char)(a[i/8] >> (8*(i%8)));
#endif
        left -= n;
        out += n;
    }
}

void cvm_sha3_256(unsigned char out[32], const unsigned char *in, size_t len)
{
    sponge(out,32,in,len,136,6);
}

void cvm_shake128(unsigned char *out, size_t out_len, const unsigned char *in, size_t len)
{
    sponge(out,out_len,in,len,168,31);
}

void cvm_shake256(unsigned char *out, size_t out_len, const unsigned char *in, size_t len)
{
    sponge(out,out_len,in,len,136,31);
}
