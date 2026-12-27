/* BLAKE2s. One round schedule drives a scalar kernel, a kernel holding the
 * four state rows in vectors, and a kernel with one hash per vector lane. */
#include <string.h>
#include "blake.h"
#include "blake_batch.h"

typedef unsigned long Word;
#if UINT_MAX != 0xffffffffU
#error "BLAKE requires a 32-bit unsigned int"
#endif

static const unsigned iv[8] = {
    0x6a09e667U,0xbb67ae85U,0x3c6ef372U,0xa54ff53aU,
    0x510e527fU,0x9b05688cU,0x1f83d9abU,0x5be0cd19U
};

/* RFC 7693 section 2.7. X receives the message order of one round. */
#define ROUNDS(X) \
    X(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15) \
    X(14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3) \
    X(11,8,12,0,5,2,15,13,10,14,3,6,7,1,9,4) \
    X(7,9,3,1,13,12,11,14,2,6,5,10,4,0,15,8) \
    X(9,0,5,7,2,4,10,15,14,1,11,12,6,8,3,13) \
    X(2,12,6,10,0,11,8,3,4,13,7,5,15,14,1,9) \
    X(12,5,1,15,14,13,4,10,0,7,6,3,9,2,8,11) \
    X(13,11,7,14,12,1,3,9,5,0,15,4,8,6,2,10) \
    X(6,15,14,9,11,3,0,8,12,2,13,7,1,4,10,5) \
    X(10,2,8,4,7,6,1,5,15,11,9,14,3,12,13,0)

/* The feed-forward digest of an unkeyed 32-byte hash starts here. */
static void begin(unsigned h[8])
{
    memcpy(h,iv,sizeof iv);
    h[0] ^= 0x01010020U;
}

#define ROT(x,n) (((x) >> (n)) | ((x) << (32-(n))))
/* Adding the message first keeps it off the chain through b. */
#define HALF(a,b,c,d,x,r,s) \
    a = a + (x) + b; d = ROT(d ^ a,r); c = c + d; b = ROT(b ^ c,s)
#define G(a,b,c,d,x,y) HALF(a,b,c,d,x,16,12); HALF(a,b,c,d,y,8,7);
#define ROUND(s0,s1,s2,s3,s4,s5,s6,s7,s8,s9,sa,sb,sc,sd,se,sf) \
    G(v0,v4,v8,vc,M(s0),M(s1)) G(v1,v5,v9,vd,M(s2),M(s3)) \
    G(v2,v6,va,ve,M(s4),M(s5)) G(v3,v7,vb,vf,M(s6),M(s7)) \
    G(v0,v5,va,vf,M(s8),M(s9)) G(v1,v6,vb,vc,M(sa),M(sb)) \
    G(v2,v7,v8,vd,M(sc),M(sd)) G(v3,v4,v9,ve,M(se),M(sf))

#ifdef CVM_USE_SIMD
#if !defined(__GNUC__) || (!defined(__clang__) && __GNUC__ < 12)
#error "CVM_USE_SIMD requires Clang or GCC 12"
#endif
#define SHUFFLE __builtin_shufflevector
#define VECTOR(n) __attribute__((vector_size(4*(n))))
#define LANES CVM_BLAKE_WIDTH
typedef unsigned Lanes VECTOR(LANES);
#endif

/* Rotates by any count and two-source permutes make rows worthwhile.
 * Other targets do better with four scalar mixes in flight. */
#if defined(CVM_USE_SIMD) && defined(__AVX512VL__)
typedef unsigned Row VECTOR(4);
typedef unsigned Half VECTOR(8);

/* The second half works on diagonals. Turning a, c and d and not b saves
 * a shuffle on the longest path. Its messages start at the last mix. */
#define ROWS(s0,s1,s2,s3,s4,s5,s6,s7,s8,s9,sa,sb,sc,sd,se,sf) \
    m = SHUFFLE(low,high,s0,s2,s4,s6,s1,s3,s5,s7); \
    HALF(a,b,c,d,SHUFFLE(m,m,0,1,2,3),16,12); \
    HALF(a,b,c,d,SHUFFLE(m,m,4,5,6,7),8,7); \
    a = SHUFFLE(a,a,3,0,1,2); c = SHUFFLE(c,c,1,2,3,0); d = SHUFFLE(d,d,2,3,0,1); \
    m = SHUFFLE(low,high,se,s8,sa,sc,sf,s9,sb,sd); \
    HALF(a,b,c,d,SHUFFLE(m,m,0,1,2,3),16,12); \
    HALF(a,b,c,d,SHUFFLE(m,m,4,5,6,7),8,7); \
    a = SHUFFLE(a,a,1,2,3,0); c = SHUFFLE(c,c,3,0,1,2); d = SHUFFLE(d,d,2,3,0,1);

void cvm_blake_compress(unsigned out[8], const unsigned h[8],
                        const unsigned block[16], unsigned count, int last)
{
    Row a, b, c, d, x, y;
    Half low, high, m;

    memcpy(&low,block,sizeof low);
    memcpy(&high,block+8,sizeof high);
    memcpy(&x,h,sizeof x);
    memcpy(&y,h+4,sizeof y);
    a = x;
    b = y;
    memcpy(&c,iv,sizeof c);
    memcpy(&d,iv+4,sizeof d);
    d[0] ^= count;
    if (last) d[2] = ~d[2];
    ROUNDS(ROWS)
    x ^= a ^ c;
    y ^= b ^ d;
    memcpy(out,&x,sizeof x);
    memcpy(out+4,&y,sizeof y);
}
#else
void cvm_blake_compress(unsigned out[8], const unsigned h[8],
                        const unsigned block[16], unsigned count, int last)
{
    unsigned v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, va, vb, vc, vd, ve, vf;

    v0 = h[0]; v1 = h[1]; v2 = h[2]; v3 = h[3];
    v4 = h[4]; v5 = h[5]; v6 = h[6]; v7 = h[7];
    v8 = iv[0]; v9 = iv[1]; va = iv[2]; vb = iv[3];
    vc = iv[4] ^ count; vd = iv[5];
    ve = last ? ~iv[6] : iv[6]; vf = iv[7];
#define M(i) block[i]
    ROUNDS(ROUND)
#undef M
    out[0] = h[0] ^ v0 ^ v8; out[1] = h[1] ^ v1 ^ v9;
    out[2] = h[2] ^ v2 ^ va; out[3] = h[3] ^ v3 ^ vb;
    out[4] = h[4] ^ v4 ^ vc; out[5] = h[5] ^ v5 ^ vd;
    out[6] = h[6] ^ v6 ^ ve; out[7] = h[7] ^ v7 ^ vf;
}
#endif

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define LITTLE
#endif
#endif

/* Messages are built from 64-bit units holding two words. The high word
 * comes first, and the lower half of a unit is the first word in memory
 * order. On a little-endian host that is also its layout. */
#define UNIT(x) (((x) >> 32) | ((x) << 32))

/* Write one or four units and return how many. There is always room for
 * four. Value sizes are hard to predict, so select without a branch. */
static size_t encode(Word *unit, const Felt *x)
{
    Word mask;

    mask = -(Word)((x->limb[1] | x->limb[2] | x->limb[3] | (x->limb[0] >> 63)) != 0);
    /* A valid value is below 2^252, so adding 2^255 sets its top bit. */
    unit[0] = ((UNIT(x->limb[3]) | 0x80000000UL) & mask) | (UNIT(x->limb[0]) & ~mask);
    unit[1] = UNIT(x->limb[2]);
    unit[2] = UNIT(x->limb[1]);
    unit[3] = UNIT(x->limb[0]);
    return 1 + (size_t)(mask & 3);
}

static void split(unsigned out[16], const Word unit[8])
{
#ifdef LITTLE
    memcpy(out,unit,64);
#else
    int i;

    for (i = 0; i < 8; ++i) {
        out[2*i] = (unsigned)unit[i];
        out[2*i+1] = (unsigned)(unit[i] >> 32);
    }
#endif
}

/* 2^251 = -(17*2^192 + 1) modulo p, and the digest has five bits above. */
static void digest(Felt *out, const unsigned h[8])
{
    Word a[4], q;
    int i;

    for (i = 0; i < 4; ++i)
        a[i] = h[2*i] | ((Word)h[2*i+1] << 32);
    q = a[3] >> 59;
    a[3] = (a[3] & 0x07ffffffffffffffUL) - 17*q;
    /* Subtract q <= 31 at the low end. The borrow almost never leaves
     * the first limb. A negative result needs one p. */
    a[0] -= q;
    if (a[0] > ~0UL-q && a[1]-- == 0 && a[2]-- == 0) --a[3];
    if (a[3] >> 63) {
        a[3] += 0x0800000000000011UL;
        if (++a[0] == 0 && ++a[1] == 0 && ++a[2] == 0) ++a[3];
    }
    for (i = 0; i < 4; ++i) out->limb[i] = a[i];
}

/* One message being cut into blocks. Up to three units wait for the next. */
typedef struct {
    const Felt *next;
    size_t left;
    Word unit[12];
    size_t held;
    unsigned count;
} Stream;

static void open_stream(Stream *s, const Felt *in, size_t n)
{
    s->next = in;
    s->left = n;
    s->held = 0;
    s->count = 0;
}

/* Take one block. Return whether it is the last, padded with zeros. */
static int block(Stream *s, unsigned out[16])
{
    size_t i;
    int last;

    while (s->held < 8 && s->left) {
        s->held += encode(s->unit+s->held,s->next++);
        --s->left;
    }
    last = !s->left && s->held <= 8;
    if (last)
        for (i = s->held; i < 8; ++i) s->unit[i] = 0;
    split(out,s->unit);
    s->count += last ? 8*(unsigned)s->held : 64U;
    if (!last) {
        s->held -= 8;
        /* Only the first held units are live. Copy bytes rather
         * than evaluating any uninitialized words beyond them. */
        memcpy(s->unit,s->unit+8,3*sizeof *s->unit);
    }
    return last;
}

#if defined(LITTLE) && defined(CVM_USE_SIMD)
typedef unsigned Block VECTOR(16);

/* The units of two large values are their words in reverse order. */
static int large(const Felt *x)
{
    return (x->limb[1] | x->limb[2] | x->limb[3] | (x->limb[0] >> 63)) != 0;
}

static void reverse(unsigned out[16], const Felt in[2])
{
    const Block marker = {0x80000000U,0,0,0,0,0,0,0,0x80000000U,0,0,0,0,0,0,0};
    Block x;

    memcpy(&x,in,sizeof x);
    x = SHUFFLE(x,x,7,6,5,4,3,2,1,0,15,14,13,12,11,10,9,8);
    x |= marker;
    memcpy(out,&x,sizeof x);
}
#endif

void cvm_blake_felts(Felt *out, const Felt *in, size_t n)
{
    Stream s;
    unsigned h[8], m[16];
    int last;

    begin(h);
    open_stream(&s,in,n);
#if defined(LITTLE) && defined(CVM_USE_SIMD)
    /* Two full-width felts make exactly a block. Once a short value
     * occurs use the general stream for the remainder. */
    while (s.left >= 2 && large(s.next) && large(s.next+1)) {
        reverse(m,s.next);
        s.next += 2;
        s.left -= 2;
        s.count += 64;
        cvm_blake_compress(h,h,m,s.count,!s.left);
        if (!s.left) {
            digest(out,h);
            return;
        }
    }
#endif
    do {
        last = block(&s,m);
        cvm_blake_compress(h,h,m,s.count,last);
    } while (!last);
    digest(out,h);
}

#ifdef CVM_USE_SIMD
/* Exchange blocks of half the current width between two registers. After
 * log2(LANES) stages, word j of message i is lane i of register j. */
#if LANES == 16
#define STAGE8(a,b) \
    t = SHUFFLE(a,b,0,1,2,3,4,5,6,7,16,17,18,19,20,21,22,23); \
    b = SHUFFLE(a,b,8,9,10,11,12,13,14,15,24,25,26,27,28,29,30,31); a = t;
#define STAGE4(a,b) \
    t = SHUFFLE(a,b,0,1,2,3,16,17,18,19,8,9,10,11,24,25,26,27); \
    b = SHUFFLE(a,b,4,5,6,7,20,21,22,23,12,13,14,15,28,29,30,31); a = t;
#define STAGE2(a,b) \
    t = SHUFFLE(a,b,0,1,16,17,4,5,20,21,8,9,24,25,12,13,28,29); \
    b = SHUFFLE(a,b,2,3,18,19,6,7,22,23,10,11,26,27,14,15,30,31); a = t;
#define STAGE1(a,b) \
    t = SHUFFLE(a,b,0,16,2,18,4,20,6,22,8,24,10,26,12,28,14,30); \
    b = SHUFFLE(a,b,1,17,3,19,5,21,7,23,9,25,11,27,13,29,15,31); a = t;
#elif LANES == 8
#define STAGE4(a,b) \
    t = SHUFFLE(a,b,0,1,2,3,8,9,10,11); b = SHUFFLE(a,b,4,5,6,7,12,13,14,15); a = t;
#define STAGE2(a,b) \
    t = SHUFFLE(a,b,0,1,8,9,4,5,12,13); b = SHUFFLE(a,b,2,3,10,11,6,7,14,15); a = t;
#define STAGE1(a,b) \
    t = SHUFFLE(a,b,0,8,2,10,4,12,6,14); b = SHUFFLE(a,b,1,9,3,11,5,13,7,15); a = t;
#else
#define STAGE2(a,b) \
    t = SHUFFLE(a,b,0,1,4,5); b = SHUFFLE(a,b,2,3,6,7); a = t;
#define STAGE1(a,b) \
    t = SHUFFLE(a,b,0,4,2,6); b = SHUFFLE(a,b,1,5,3,7); a = t;
#endif

/* For a 16-lane digest the low and high halves are two independent
 * 8-by-8 transposes. A whole message block still needs stage 8. */
static void transpose(Lanes *x, int rows)
{
    Lanes t;
    int i;

#if LANES == 16
    if (rows == 16)
        for (i = 0; i < 8; ++i) { STAGE8(x[i],x[i+8]) }
#endif
#if LANES >= 8
    for (i = 0; i < rows; ++i) if (!(i & 4)) { STAGE4(x[i],x[i+4]) }
#endif
    for (i = 0; i < rows; ++i) if (!(i & 2)) { STAGE2(x[i],x[i+2]) }
    for (i = 0; i < rows; i += 2) { STAGE1(x[i],x[i+1]) }
}

typedef struct {
    Lanes h[8], m[16], count, final;
} Batch;

/* final is all ones in each lane with its last block. */
static void compress_lanes(Batch *s)
{
    Lanes v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, va, vb, vc, vd, ve, vf;
    const Lanes none = {0};

    v0 = s->h[0]; v1 = s->h[1]; v2 = s->h[2]; v3 = s->h[3];
    v4 = s->h[4]; v5 = s->h[5]; v6 = s->h[6]; v7 = s->h[7];
    v8 = none + iv[0]; v9 = none + iv[1]; va = none + iv[2]; vb = none + iv[3];
    vc = s->count ^ iv[4]; vd = none + iv[5];
    ve = s->final ^ iv[6]; vf = none + iv[7];
#define M(i) s->m[i]
    ROUNDS(ROUND)
#undef M
    s->h[0] ^= v0 ^ v8; s->h[1] ^= v1 ^ v9;
    s->h[2] ^= v2 ^ va; s->h[3] ^= v3 ^ vb;
    s->h[4] ^= v4 ^ vc; s->h[5] ^= v5 ^ vd;
    s->h[6] ^= v6 ^ ve; s->h[7] ^= v7 ^ vf;
}

/* Turn one 16-word block per lane into the layout of the kernel. */
static void load_blocks(Batch *s, unsigned words[LANES][16])
{
    Lanes x[LANES];
    int i, j;

    for (j = 0; j < 16; j += LANES) {
        for (i = 0; i < LANES; ++i) memcpy(x+i,words[i]+j,sizeof *x);
        transpose(x,LANES);
        for (i = 0; i < LANES; ++i) s->m[i+j] = x[i];
    }
}

/* Bring the eight digest words of each message together. */
static void collect(unsigned words[LANES][8], const Batch *s)
{
    Lanes x[8];
    int i;
#if LANES == 16
    for (i = 0; i < 8; ++i) x[i] = s->h[i];
    transpose(x,8);
    for (i = 0; i < 8; ++i) {
        memcpy(words[i],x+i,32);
        memcpy(words[i+8],(unsigned char *)(x+i)+32,32);
    }
#else
    int j;

    for (j = 0; j < 8; j += LANES) {
        for (i = 0; i < LANES; ++i) x[i] = s->h[i+j];
        transpose(x,LANES);
        for (i = 0; i < LANES; ++i) memcpy(words[i]+j,x+i,sizeof *x);
    }
#endif
}

#if LANES == 16
/* On short batches, keep four independent 4-word rows in each register.
 * Two permutes select the message words for the two halves of four
 * simultaneous column (or diagonal) mixes. b stays in its original
 * order, as it does in the single-message ROWS kernel. */
#define SELECT(lo,hi,i,j,k,l,p,q,r,s) \
    SHUFFLE(lo,hi,i,j,k,l,16+i,16+j,16+k,16+l,p,q,r,s,16+p,16+q,16+r,16+s)
#define MIX(i,j,k,l,p,q,r,s) \
    t = SELECT(m0,m1,i,j,k,l,p,q,r,s); \
    u = SELECT(m2,m3,i,j,k,l,p,q,r,s); \
    G(a,b,c,d,SHUFFLE(t,u,0,1,2,3,4,5,6,7,16,17,18,19,20,21,22,23), \
              SHUFFLE(t,u,8,9,10,11,12,13,14,15,24,25,26,27,28,29,30,31))
#define TURN(x,i,j,k,l) \
    x = SHUFFLE(x,x,i,j,k,l,4+i,4+j,4+k,4+l,8+i,8+j,8+k,8+l,12+i,12+j,12+k,12+l)
#define FOUR(i,j,k,l,m,n,o,p,q,r,s,t0,u0,v,w,x) \
    MIX(i,k,m,o,j,l,n,p) \
    TURN(a,3,0,1,2); TURN(c,1,2,3,0); TURN(d,2,3,0,1); \
    MIX(w,q,s,u0,x,r,t0,v) \
    TURN(a,1,2,3,0); TURN(c,3,0,1,2); TURN(d,2,3,0,1);

/* Precondition: 2 <= active <= 4 and ends are all-ones or zero. */
static void compress_four(unsigned h[][8], unsigned msg[][16],
                          const unsigned *counts, const unsigned *ends, int active)
{
    Lanes a, b, c, d, first, second, m0, m1, m2, m3, t, u;
    int i, lane;

    /* Inactive rows duplicate a live row. Only active results escape. */
    for (i = 0; i < 4; ++i) {
        lane = i < active ? i : 0;
        memcpy((unsigned char *)&first+16*i,h[lane],16);
        memcpy((unsigned char *)&second+16*i,h[lane]+4,16);
        memcpy((unsigned char *)&c+16*i,iv,16);
        memcpy((unsigned char *)&d+16*i,iv+4,16);
        d[4*i] ^= counts[lane];
        d[4*i+2] ^= ends[lane];
    }
    a = first;
    b = second;
    memcpy(&m0,msg[0],64);
    memcpy(&m1,msg[1],64);
    memcpy(&m2,msg[active > 2 ? 2 : 0],64);
    memcpy(&m3,msg[active > 3 ? 3 : 0],64);
    ROUNDS(FOUR)
    first ^= a ^ c;
    second ^= b ^ d;
    for (i = 0; i < active; ++i) {
        memcpy(h[i],(unsigned char *)&first+16*i,16);
        memcpy(h[i]+4,(unsigned char *)&second+16*i,16);
    }
}
#undef FOUR
#undef TURN
#undef MIX
#undef SELECT
#endif

/* Keep the full-batch loop constant-sized even with the partial tail
 * call below. Otherwise Clang emits range checks on every pair. */
static __inline__ __attribute__((always_inline))
void pairs(Felt *out, const Felt (*in)[2], int active)
{
    const Lanes none = {0};
    Batch s;
    Word unit[8];
    unsigned words[LANES][16], h[8], counts[LANES], sums[LANES][8];
    size_t n;
    int i;

    for (i = 0; i < LANES && i < active; ++i) {
#ifdef LITTLE
        if (large(in[i]) && large(in[i]+1)) {
            reverse(words[i],in[i]);
            counts[i] = 64;
            continue;
        }
#endif
        n = encode(unit,in[i]);
        n += encode(unit+n,in[i]+1);
        counts[i] = 8*(unsigned)n;
        for (; n < 8; ++n) unit[n] = 0;
        split(words[i],unit);
    }
#if LANES == 16
    if (active <= 4) {
        unsigned last[4] = {~0U,~0U,~0U,~0U};

        for (i = 0; i < active; ++i) begin(sums[i]);
        compress_four(sums,words,counts,last,active);
        for (i = 0; i < active; ++i) digest(out+i,sums[i]);
        return;
    }
#endif
    for (; i < LANES; ++i) {
        counts[i] = 0;
        memset(words[i],0,sizeof words[i]);
    }
    load_blocks(&s,words);
    memcpy(&s.count,counts,sizeof s.count);
    s.final = ~none;
    begin(h);
    for (i = 0; i < 8; ++i) s.h[i] = none + h[i];
    compress_lanes(&s);
    collect(sums,&s);
    for (i = 0; i < LANES && i < active; ++i) digest(out+i,sums[i]);
}

#if LANES >= 8
/* Load an arbitrary chaining state per message, reversing collect's
 * transpose. Unused lanes are initialized but never committed. */
void cvm_blake_blocks(CvmBlakeBlocks *blocks, int active)
{
    Batch s;
    int i;

    if (active < CVM_BLAKE_MIN) {
        for (i = 0; i < active; ++i)
            cvm_blake_compress(blocks->h[i],blocks->h[i],blocks->m[i],
                               blocks->count[i],blocks->final[i] != 0);
        return;
    }
#if LANES == 16
    if (active <= 4) {
        compress_four(blocks->h,blocks->m,blocks->count,blocks->final,active);
        return;
    }
#endif
    for (i = active; i < LANES; ++i) {
        memset(blocks->m[i],0,sizeof blocks->m[i]);
        memset(blocks->h[i],0,sizeof blocks->h[i]);
        blocks->count[i] = blocks->final[i] = 0;
    }
    load_blocks(&s,blocks->m);
    for (i = 0; i < 8; ++i) {
        memcpy(s.h+i,blocks->h[i],32);
#if LANES == 16
        memcpy((unsigned char *)(s.h+i)+32,blocks->h[i+8],32);
#endif
    }
    transpose(s.h,8);
    memcpy(&s.count,blocks->count,sizeof s.count);
    memcpy(&s.final,blocks->final,sizeof s.final);
    compress_lanes(&s);
    collect(blocks->h,&s);
}
#endif

#if LANES == 16
/* Finish a short set of streams. Keep the live messages in a dense
 * prefix by moving a surviving last entry over each finished one.
 * Visit high indices first so a moved stream cannot finish twice. */
static void finish_streams(Felt *out, Stream *lane, size_t *owner,
                           unsigned sums[][8], int active)
{
    unsigned words[4][16], counts[4], ends[4];
    int i, last;

    while (active >= 2) {
        for (i = 0; i < active; ++i) {
            ends[i] = block(lane+i,words[i]) ? ~0U : 0;
            counts[i] = lane[i].count;
        }
        compress_four(sums,words,counts,ends,active);
        for (i = active-1; i >= 0; --i) if (ends[i]) {
            digest(out+owner[i],sums[i]);
            --active;
            if (i != active) {
                owner[i] = owner[active];
                memcpy(lane+i,lane+active,sizeof *lane);
                memcpy(sums[i],sums[active],sizeof sums[i]);
            }
        }
    }
    if (active) {
        do {
            last = block(lane,words[0]);
            cvm_blake_compress(sums[0],sums[0],words[0],lane[0].count,last);
        } while (!last);
        digest(out+owner[0],sums[0]);
    }
}
#define STREAM_MIN 5
#else
#define STREAM_MIN CVM_BLAKE_MIN
#endif

/* Refill a lane as soon as its message ends. Switch to shorter groups
 * or scalar compression once too few messages remain for a full batch. */
static size_t streams(Felt *out, const CvmMessage *in, size_t n)
{
    const Lanes none = {0};
    Batch s;
    Stream lane[LANES];
    Lanes fresh;
    size_t owner[LANES], next;
    unsigned words[LANES][16], counts[LANES], ends[LANES], sums[LANES][8], h[8];
#if LANES != 16
    unsigned m[16];
#endif
    int i, last, active;

    active = n < LANES ? (int)n : LANES;
    for (i = 0; i < active; ++i) {
        owner[i] = (size_t)i;
        open_stream(lane+i,in[i].data,in[i].count);
    }
#if LANES == 16
    if (active < STREAM_MIN) {
        for (i = 0; i < active; ++i) begin(sums[i]);
        finish_streams(out,lane,owner,sums,active);
        return n;
    }
#endif
    next = (size_t)active;
    /* owner == n is an idle lane. Its ignored input remains initialized
     * even when fewer than LANES messages were supplied. */
    for (; i < LANES; ++i) {
        owner[i] = n;
        counts[i] = ends[i] = 0;
        memset(words[i],0,sizeof words[i]);
    }
    begin(h);
    fresh = ~none;
    for (i = 0; i < 8; ++i) s.h[i] = none;
    do {
        /* Lanes whose previous message ended start from the first state. */
        for (i = 0; i < 8; ++i) s.h[i] = (s.h[i] & ~fresh) | (fresh & h[i]);
        for (i = 0; i < LANES; ++i) if (owner[i] < n) {
            ends[i] = block(lane+i,words[i]) ? ~0U : 0U;
            counts[i] = lane[i].count;
        }
        load_blocks(&s,words);
        memcpy(&s.count,counts,sizeof s.count);
        memcpy(&s.final,ends,sizeof s.final);
        fresh = s.final;
        compress_lanes(&s);
        last = 0;
        for (i = 0; i < LANES; ++i) last |= ends[i] != 0;
        if (!last) continue;
        collect(sums,&s);
        for (i = 0; i < LANES; ++i) if (ends[i]) {
            digest(out+owner[i],sums[i]);
            owner[i] = next;
            if (next == n) {
                ends[i] = 0;
                --active;
                continue;
            }
            open_stream(lane+i,in[next].data,in[next].count);
            ++next;
        }
    } while (active >= STREAM_MIN);
#if LANES == 16
    /* Unfinished entries can be anywhere in the last full group.
     * A just-refilled lane starts with the initial chaining state. */
    active = 0;
    for (i = 0; i < LANES; ++i) if (owner[i] < n) {
        if (active != i) {
            owner[active] = owner[i];
            memcpy(lane+active,lane+i,sizeof *lane);
            memcpy(sums[active],sums[i],sizeof sums[i]);
        }
        if (ends[i]) begin(sums[active]);
        ++active;
    }
    finish_streams(out,lane,owner,sums,active);
#else
    for (i = 0; i < LANES; ++i) if (owner[i] < n) {
        /* A lane refilled in the final pass has not started. */
        memcpy(h,sums[i],sizeof h);
        if (ends[i]) begin(h);
        do {
            last = block(lane+i,m);
            cvm_blake_compress(h,h,m,lane[i].count,last);
        } while (!last);
        digest(out+owner[i],h);
    }
#endif
    return n;
}
#endif

void cvm_blake_pairs(Felt *out, const Felt (*in)[2], size_t n)
{
    size_t i;

    i = 0;
#ifdef CVM_USE_SIMD
    for (; n-i >= LANES; i += LANES) pairs(out+i,in+i,LANES);
    if (n-i >= CVM_BLAKE_MIN) {
        pairs(out+i,in+i,(int)(n-i));
        return;
    }
#endif
    for (; i < n; ++i) cvm_blake_felts(out+i,in[i],2);
}

void cvm_blake_many(Felt *out, const CvmMessage *in, size_t n)
{
    size_t i;

    i = 0;
#ifdef CVM_USE_SIMD
    if (n >= CVM_BLAKE_MIN) i = streams(out,in,n);
#endif
    for (; i < n; ++i) cvm_blake_felts(out+i,in[i].data,in[i].count);
}
