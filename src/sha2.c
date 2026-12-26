/* The compression functions of SHA-256 and SHA-512, FIPS 180-4 section 6. */
#include "worker.h"

/* Fractions of the cube roots of the first 80 primes. SHA-256 takes the
 * upper halves of the first 64. */
static const CvmWord k[80] = {
    0x428a2f98d728ae22UL, 0x7137449123ef65cdUL, 0xb5c0fbcfec4d3b2fUL,
    0xe9b5dba58189dbbcUL, 0x3956c25bf348b538UL, 0x59f111f1b605d019UL,
    0x923f82a4af194f9bUL, 0xab1c5ed5da6d8118UL, 0xd807aa98a3030242UL,
    0x12835b0145706fbeUL, 0x243185be4ee4b28cUL, 0x550c7dc3d5ffb4e2UL,
    0x72be5d74f27b896fUL, 0x80deb1fe3b1696b1UL, 0x9bdc06a725c71235UL,
    0xc19bf174cf692694UL, 0xe49b69c19ef14ad2UL, 0xefbe4786384f25e3UL,
    0x0fc19dc68b8cd5b5UL, 0x240ca1cc77ac9c65UL, 0x2de92c6f592b0275UL,
    0x4a7484aa6ea6e483UL, 0x5cb0a9dcbd41fbd4UL, 0x76f988da831153b5UL,
    0x983e5152ee66dfabUL, 0xa831c66d2db43210UL, 0xb00327c898fb213fUL,
    0xbf597fc7beef0ee4UL, 0xc6e00bf33da88fc2UL, 0xd5a79147930aa725UL,
    0x06ca6351e003826fUL, 0x142929670a0e6e70UL, 0x27b70a8546d22ffcUL,
    0x2e1b21385c26c926UL, 0x4d2c6dfc5ac42aedUL, 0x53380d139d95b3dfUL,
    0x650a73548baf63deUL, 0x766a0abb3c77b2a8UL, 0x81c2c92e47edaee6UL,
    0x92722c851482353bUL, 0xa2bfe8a14cf10364UL, 0xa81a664bbc423001UL,
    0xc24b8b70d0f89791UL, 0xc76c51a30654be30UL, 0xd192e819d6ef5218UL,
    0xd69906245565a910UL, 0xf40e35855771202aUL, 0x106aa07032bbd1b8UL,
    0x19a4c116b8d2d0c8UL, 0x1e376c085141ab53UL, 0x2748774cdf8eeb99UL,
    0x34b0bcb5e19b48a8UL, 0x391c0cb3c5c95a63UL, 0x4ed8aa4ae3418acbUL,
    0x5b9cca4f7763e373UL, 0x682e6ff3d6b2b8a3UL, 0x748f82ee5defb2fcUL,
    0x78a5636f43172f60UL, 0x84c87814a1f0ab72UL, 0x8cc702081a6439ecUL,
    0x90befffa23631e28UL, 0xa4506cebde82bde9UL, 0xbef9a3f7b2c67915UL,
    0xc67178f2e372532bUL, 0xca273eceea26619cUL, 0xd186b8c721c0c207UL,
    0xeada7dd6cde0eb1eUL, 0xf57d4f7fee6ed178UL, 0x06f067aa72176fbaUL,
    0x0a637dc5a2c898a6UL, 0x113f9804bef90daeUL, 0x1b710b35131c471bUL,
    0x28db77f523047d84UL, 0x32caab7b40c72493UL, 0x3c9ebe0a15c9bebcUL,
    0x431d67c49c100d4cUL, 0x4cc5d4becb3e42b6UL, 0x597f299cfc657e2aUL,
    0x5fcb6fab3ad6faecUL, 0x6c44198c4a475817UL
};

typedef struct { int width, rounds; int big0[3], big1[3], small0[3], small1[3]; } Sha;
static const Sha sha256 = {32, 64, {2,13,22}, {6,11,25}, {7,18,3}, {17,19,10}};
static const Sha sha512 = {64, 80, {28,34,39}, {14,18,41}, {1,8,7}, {19,61,6}};

static CvmWord rotate(const Sha *t, CvmWord x, int n)
{
    return (x >> n) | (x << (t->width-n));
}

static void compress(const Sha *t, CvmWord state[8], const CvmWord block[16])
{
    CvmWord v[8], w[80], a, b, mask;
    int i, j;
    mask = ~0UL >> (64-t->width);
    for (i = 0; i < 16; ++i) w[i] = block[i];
    for (; i < t->rounds; ++i) {
        a = w[i-15];
        b = w[i-2];
        a = rotate(t,a,t->small0[0]) ^ rotate(t,a,t->small0[1]) ^ a >> t->small0[2];
        b = rotate(t,b,t->small1[0]) ^ rotate(t,b,t->small1[1]) ^ b >> t->small1[2];
        w[i] = (w[i-16]+(a & mask)+w[i-7]+(b & mask)) & mask;
    }
    for (i = 0; i < 8; ++i) v[i] = state[i];
    for (i = 0; i < t->rounds; ++i) {
        a = rotate(t,v[4],t->big1[0]) ^ rotate(t,v[4],t->big1[1]) ^ rotate(t,v[4],t->big1[2]);
        a = v[7]+(a & mask)+((v[4] & v[5]) ^ (~v[4] & v[6]))+w[i]+(k[i] >> (64-t->width));
        b = rotate(t,v[0],t->big0[0]) ^ rotate(t,v[0],t->big0[1]) ^ rotate(t,v[0],t->big0[2]);
        b = (b & mask)+((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (j = 7; j; --j) v[j] = v[j-1];
        v[4] = (v[4]+a) & mask;
        v[0] = (a+b) & mask;
    }
    for (i = 0; i < 8; ++i) state[i] = (state[i]+v[i]) & mask;
}

void cvm_sha256_block(CvmWord state[8], const CvmWord block[16])
{
    compress(&sha256,state,block);
}

void cvm_sha512_block(CvmWord state[8], const CvmWord block[16])
{
    compress(&sha512,state,block);
}
