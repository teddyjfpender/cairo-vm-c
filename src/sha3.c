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

#if defined(CVM_USE_SIMD) && defined(__AVX512F__)
#include <immintrin.h>
#include "keccak_schedule.h"

/* One 64-bit lane from each of eight independent Keccak states.
 * Rho and pi use the same schedule as the scalar builtin. The two
 * ternary operations implement XOR3 (0x96) and x ^ (~y & z) (0xd2). */
#define PARITY(x) _mm512_ternarylogic_epi64( \
    _mm512_ternarylogic_epi64(a[x],a[x+5],a[x+10],0x96),a[x+15],a[x+20],0x96)
/* Index the common schedule by destination at compile time. Each
 * group of five source lanes can flow directly into its chi row. */
#define LANE(i,j,r) enum { SRC_ ## j = i, ROT_ ## j = r }
KECCAK_LANES(LANE);
#undef LANE
#define MOVE(j) _mm512_rol_epi64(a[SRC_ ## j]^d[SRC_ ## j % 5],ROT_ ## j)
#define CHI(x,y,z) _mm512_ternarylogic_epi64(x,y,z,0xd2)
#define ROW(i,j,k,l,m) do { \
    __m512i p = MOVE(i), q = MOVE(j), r = MOVE(k), s = MOVE(l), t = MOVE(m); \
    b[i] = CHI(p,q,r); b[j] = CHI(q,r,s); b[k] = CHI(r,s,t); \
    b[l] = CHI(s,t,p); b[m] = CHI(t,p,q); \
} while (0)

static void permute8(__m512i state[25])
{
    __m512i a[25], b[25], c[5], d[5];
    int round, x;
    memcpy(a,state,sizeof a);
    for (round = 0; round < 24; ++round) {
        for (x = 0; x < 5; ++x) c[x] = PARITY(x);
        for (x = 0; x < 5; ++x)
            d[x] = c[(x+4)%5] ^ _mm512_rol_epi64(c[(x+1)%5],1);
        ROW(0,1,2,3,4);
        ROW(5,6,7,8,9);
        ROW(10,11,12,13,14);
        ROW(15,16,17,18,19);
        ROW(20,21,22,23,24);
        b[0] ^= _mm512_set1_epi64(keccak_constants[round]);
        memcpy(a,b,sizeof a);
    }
    memcpy(state,a,sizeof a);
}
#undef ROW
#undef CHI
#undef MOVE
#undef PARITY

/* Transpose the same 64-byte window of eight messages to and from
 * word-major order. First interleave adjacent words, then interleave
 * pairs and groups of four by selecting even and odd 128-bit pieces. */
static void transpose(__m512i a[8])
{
    __m512i t, u;
    int i;
    for (i = 0; i < 8; i += 2) {
        t = a[i]; u = a[i+1];
        a[i] = _mm512_unpacklo_epi64(t,u);
        a[i+1] = _mm512_unpackhi_epi64(t,u);
    }
    for (i = 0; i < 8; ++i) if (!(i&2)) {
        t = a[i]; u = a[i+2];
        a[i] = _mm512_shuffle_i64x2(t,u,0x88);
        a[i+2] = _mm512_shuffle_i64x2(t,u,0xdd);
    }
    for (i = 0; i < 4; ++i) {
        t = a[i]; u = a[i+4];
        a[i] = _mm512_shuffle_i64x2(t,u,0x88);
        a[i+4] = _mm512_shuffle_i64x2(t,u,0xdd);
    }
}

static void sponge8(unsigned char *const out[], size_t left,
                    const unsigned char *const in[], size_t len,
                    size_t rate, unsigned domain)
{
    __m512i a[25], lane, block[8];
    CvmWord word[8];
    size_t i, j, n, off;

    memset(a,0,sizeof a);
    /* AVX-512 hosts are little endian. Handle full windows with the
     * transpose, then individual words. A partial final word is copied
     * byte-exactly so a message can end at a page boundary. */
    off = 0;
    for (;;) {
        n = len < rate ? len : rate;
        for (i = 0; i+8 <= n/8; i += 8) {
            for (j = 0; j < 8; ++j) memcpy(block+j,in[j]+off+8*i,64);
            transpose(block);
            for (j = 0; j < 8; ++j) a[i+j] ^= block[j];
        }
        for (; i < n/8; ++i) {
            for (j = 0; j < 8; ++j) memcpy(word+j,in[j]+off+8*i,8);
            memcpy(&lane,word,sizeof lane);
            a[i] ^= lane;
        }
        if (len < rate) break;
        permute8(a);
        off += rate;
        len -= rate;
    }
    if (len%8) {
        memset(word,0,sizeof word);
        for (j = 0; j < 8; ++j) memcpy(word+j,in[j]+off+8*i,len%8);
        memcpy(&lane,word,sizeof lane);
        a[i] ^= lane;
    }
    a[i] ^= _mm512_set1_epi64((CvmWord)domain << (8*(len%8)));
    a[rate/8-1] ^= _mm512_set1_epi64(1UL << 63);

    /* All source bytes have been consumed before the first write. */
    off = 0;
    while (left) {
        permute8(a);
        n = left < rate ? left : rate;
        for (i = 0; i+8 <= n/8; i += 8) {
            memcpy(block,a+i,sizeof block);
            transpose(block);
            for (j = 0; j < 8; ++j) memcpy(out[j]+off+8*i,block+j,64);
        }
        for (; i < n/8; ++i) {
            memcpy(word,a+i,sizeof word);
            for (j = 0; j < 8; ++j) memcpy(out[j]+off+8*i,word+j,8);
        }
        if (n%8) {
            memcpy(word,a+i,sizeof word);
            for (j = 0; j < 8; ++j) memcpy(out[j]+off+8*i,word+j,n%8);
        }
        left -= n;
        off += n;
    }
}
#endif

static void many(unsigned char *const out[], size_t out_len,
                 const unsigned char *const in[], size_t len, size_t count,
                 size_t rate, unsigned domain)
{
    size_t i;
    if (!out_len) return;
#if defined(CVM_USE_SIMD) && defined(__AVX512F__)
    while (count >= 8) {
        sponge8(out,out_len,in,len,rate,domain);
        in += 8;
        out += 8;
        count -= 8;
    }
#endif
    for (i = 0; i < count; ++i)
        sponge(out[i],out_len,in[i],len,rate,domain);
}

void cvm_sha3_256_many(unsigned char *const out[], const unsigned char *const in[],
                       size_t len, size_t count)
{
    many(out,32,in,len,count,136,6);
}

void cvm_shake128_many(unsigned char *const out[], size_t out_len,
                       const unsigned char *const in[], size_t len, size_t count)
{
    many(out,out_len,in,len,count,168,31);
}

void cvm_shake256_many(unsigned char *const out[], size_t out_len,
                       const unsigned char *const in[], size_t len, size_t count)
{
    many(out,out_len,in,len,count,136,31);
}
