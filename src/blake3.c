/* BLAKE3, unkeyed 256-bit digest. Keep the rightmost chunk until the
 * end: only the final compression (leaf or parent) takes the ROOT flag.
 * One CV per height is sufficient for all earlier, complete subtrees. */
#include <limits.h>
#include <string.h>
#include "digest.h"

#if UINT_MAX != 0xffffffffU || ULONG_MAX != 0xffffffffffffffffUL || CHAR_BIT != 8
#error "BLAKE3 requires 8-bit bytes, 32-bit int and 64-bit long"
#endif

typedef unsigned U;
typedef unsigned char Byte;
enum { START = 1, END = 2, PARENT = 4, ROOT = 8, CHUNK = 1024 };

static const U iv[8] = {
    0x6a09e667U,0xbb67ae85U,0x3c6ef372U,0xa54ff53aU,
    0x510e527fU,0x9b05688cU,0x1f83d9abU,0x5be0cd19U
};

#define ROT(x,n) (((x) >> (n)) | ((x) << (32-(n))))
#define G(a,b,c,d,x,y) do { \
    a = a + (x) + b; d = ROT(d ^ a,16); c += d; b = ROT(b ^ c,12); \
    a = a + (y) + b; d = ROT(d ^ a, 8); c += d; b = ROT(b ^ c, 7); \
} while (0)
#define ROUND(i,j,k,l,m,n,o,p,q,r,s,t,u,v,w,x) \
    G(a,e,aa,ee,M[i],M[j]); G(b,f,bb,ff,M[k],M[l]); \
    G(c,g,cc,gg,M[m],M[n]); G(d,h,dd,hh,M[o],M[p]); \
    G(a,f,cc,hh,M[q],M[r]); G(b,g,dd,ee,M[s],M[t]); \
    G(c,h,aa,ff,M[u],M[v]); G(d,e,bb,gg,M[w],M[x])

/* Single schedule for a block, four parallel mixes, or a vector
 * of independent chunks. */
#define ROUNDS(R) \
    R(0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15); \
    R(2,6,3,10,7,0,4,13,1,11,12,5,9,14,15,8); \
    R(3,4,10,12,13,2,7,14,6,5,9,0,11,15,8,1); \
    R(10,7,12,9,14,3,13,15,4,0,11,2,5,8,1,6); \
    R(12,13,9,11,15,10,14,8,7,2,5,3,0,1,6,4); \
    R(9,14,11,5,8,12,15,1,13,3,0,10,2,6,4,7); \
    R(11,15,5,0,1,9,8,6,14,10,2,12,3,4,7,13)
/* Only the first eight output words are needed for a CV or hash. */
#define COMPRESS(T,lo,hi,len,flags) do { \
    T a = cv[0], b = cv[1], c = cv[2], d = cv[3]; \
    T e = cv[4], f = cv[5], g = cv[6], h = cv[7]; \
    T aa = zero+iv[0], bb = zero+iv[1], cc = zero+iv[2], dd = zero+iv[3]; \
    T ee = lo, ff = hi, gg = zero+(len), hh = zero+(flags); \
    ROUNDS(ROUND); \
    cv[0] = a^aa; cv[1] = b^bb; cv[2] = c^cc; cv[3] = d^dd; \
    cv[4] = e^ee; cv[5] = f^ff; cv[6] = g^gg; cv[7] = h^hh; \
} while (0)

#if defined(CVM_USE_SIMD) && defined(__AVX512VL__)
typedef U Row __attribute__((vector_size(16)));
typedef U Half __attribute__((vector_size(32)));
#define SHUF __builtin_shufflevector
/* Keep b fixed during the diagonal mixes. The diagonal starting at
 * a[3] uses b[0], c[1], d[2] and the last two message words. */
#define ROW_ROUND(i,j,k,l,m,n,o,p,q,r,s,t,u,v,w,x) do { \
    mix = SHUF(low,high,i,k,m,o,j,l,n,p); \
    G(a,b,c,d,SHUF(mix,mix,0,1,2,3),SHUF(mix,mix,4,5,6,7)); \
    a = SHUF(a,a,3,0,1,2); c = SHUF(c,c,1,2,3,0); d = SHUF(d,d,2,3,0,1); \
    mix = SHUF(low,high,w,q,s,u,x,r,t,v); \
    G(a,b,c,d,SHUF(mix,mix,0,1,2,3),SHUF(mix,mix,4,5,6,7)); \
    a = SHUF(a,a,1,2,3,0); c = SHUF(c,c,3,0,1,2); d = SHUF(d,d,2,3,0,1); \
} while (0)
static void compress(U cv[8], const U M[16], size_t counter, U len, U flags)
{
    Row a, b, c, d;
    Half low, high, mix;
    memcpy(&a,cv,16);
    memcpy(&b,cv+4,16);
    memcpy(&c,iv,16);
    d[0] = (U)counter;
    d[1] = (U)(counter >> 32);
    d[2] = len;
    d[3] = flags;
    memcpy(&low,M,32);
    memcpy(&high,M+8,32);
    ROUNDS(ROW_ROUND);
    a ^= c;
    b ^= d;
    memcpy(cv,&a,16);
    memcpy(cv+4,&b,16);
}
#else
static void compress(U cv[8], const U M[16], size_t counter, U len, U flags)
{
    const U zero = 0;
    COMPRESS(U,(U)counter,(U)(counter >> 32),len,flags);
}

#endif

static void load(U words[16], const Byte *in, size_t n)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (n < 64) memset(words,0,64);
    if (n) memcpy(words,in,n);
#else
    size_t i;
    memset(words,0,64);
    for (i = 0; i < n; ++i) words[i/4] |= (U)in[i] << (8*(i%4));
#endif
}

static void chunk(U cv[8], const Byte *in, size_t len, size_t index, U root)
{
    U block[16], start;
    memcpy(cv,iv,sizeof iv);
    start = START;
    while (len > 64) {
        load(block,in,64);
        compress(cv,block,index,64,start);
        start = 0;
        len -= 64;
        in += 64;
    }
    load(block,in,len);
    compress(cv,block,index,(U)len,start|END|root);
}

#if defined(CVM_USE_SIMD) && (defined(__AVX2__) || defined(__aarch64__))
#if defined(__AVX512F__)
#define LANES 16
#elif defined(__AVX2__)
#define LANES 8
#else
#define LANES 4
#endif
typedef U Vector __attribute__((vector_size(4*LANES)));

/* Each row begins as LANES adjacent words from one chunk. Interleave
 * rows in pairs, then in fours inside 128-bit groups. Shuffle those
 * groups twice on AVX-512 or once on AVX2 to collect one word index
 * across all chunks. Byte loads and stores never assume alignment. */
#define MERGE(a,b,lo,hi) do { t = lo(a,b); b = hi(a,b); a = t; } while (0)
#define JOIN __builtin_shufflevector
#if LANES == 16
#define L1(a,b) JOIN(a,b,0,16,1,17,4,20,5,21,8,24,9,25,12,28,13,29)
#define H1(a,b) JOIN(a,b,2,18,3,19,6,22,7,23,10,26,11,27,14,30,15,31)
#define L2(a,b) JOIN(a,b,0,1,16,17,4,5,20,21,8,9,24,25,12,13,28,29)
#define H2(a,b) JOIN(a,b,2,3,18,19,6,7,22,23,10,11,26,27,14,15,30,31)
#define L4(a,b) JOIN(a,b,0,1,2,3,8,9,10,11,16,17,18,19,24,25,26,27)
#define H4(a,b) JOIN(a,b,4,5,6,7,12,13,14,15,20,21,22,23,28,29,30,31)
#elif LANES == 8
#define L1(a,b) JOIN(a,b,0,8,1,9,4,12,5,13)
#define H1(a,b) JOIN(a,b,2,10,3,11,6,14,7,15)
#define L2(a,b) JOIN(a,b,0,1,8,9,4,5,12,13)
#define H2(a,b) JOIN(a,b,2,3,10,11,6,7,14,15)
#define L4(a,b) JOIN(a,b,0,1,2,3,8,9,10,11)
#define H4(a,b) JOIN(a,b,4,5,6,7,12,13,14,15)
#else
#define L1(a,b) JOIN(a,b,0,4,1,5)
#define H1(a,b) JOIN(a,b,2,6,3,7)
#define L2(a,b) JOIN(a,b,0,1,4,5)
#define H2(a,b) JOIN(a,b,2,3,6,7)
#endif

static void columns(Vector *x)
{
    Vector t;
    int i;
    for (i = 0; i < LANES; i += 4) {
        MERGE(x[i],x[i+1],L1,H1);
        MERGE(x[i+2],x[i+3],L1,H1);
        MERGE(x[i],x[i+2],L2,H2);
        MERGE(x[i+1],x[i+3],L2,H2);
        t = x[i+1]; x[i+1] = x[i+2]; x[i+2] = t;
    }
#if LANES >= 8
    for (i = 0; i < LANES; ++i) if (!(i & 4)) {
        MERGE(x[i],x[i+4],L4,H4);
    }
#endif
#if LANES == 16
    for (i = 0; i < 8; ++i) {
        MERGE(x[i],x[i+8],L4,H4);
    }
#endif
}

/* Independent complete chunks, one per lane. Do not narrow the chunk
 * counter before adding the lane, even when it crosses a 32-bit boundary. */
static void parallel(U out[LANES][8], const Byte *in, size_t index,
                     int active, int levels)
{
    const Vector zero = {0};
    Vector cv[8], M[16], low, high;
    U block[16], flags;
    int i, j, offset;
    const Byte *source[LANES];
    for (i = 0; i < 8; ++i) cv[i] = zero + iv[i];
    for (i = 0; i < LANES; ++i) {
        /* Unused lanes read the first complete chunk. Their outputs
         * are ignored, including when the input ends on a page edge. */
        source[i] = i < active ? in+CHUNK*i : in;
        low[i] = (U)(index+i);
        high[i] = (U)((index+i) >> 32);
    }
    for (offset = 0; offset < CHUNK + 64*levels; offset += 64) {
        if (offset < CHUNK) {
            for (i = 0; i < LANES; ++i) {
                load(block,source[i]+offset,64);
                for (j = 0; j < 16; j += LANES)
                    memcpy(M+j+i,block+j,sizeof(Vector));
            }
            for (j = 0; j < 16; j += LANES) columns(M+j);
            flags = offset == 0 ? START : offset == CHUNK-64 ? END : 0;
        } else {
            /* Pair adjacent CVs without moving them back to memory.
             * Even and odd lanes provide the left and right halves of
             * the parent block. Only the low half of the resulting CVs
             * is live, halving again after a second parent level. */
            for (i = 0; i < 8; ++i) {
#if LANES == 16
                M[i]   = JOIN(cv[i],cv[i],0,2,4,6,8,10,12,14,0,2,4,6,8,10,12,14);
                M[i+8] = JOIN(cv[i],cv[i],1,3,5,7,9,11,13,15,1,3,5,7,9,11,13,15);
#elif LANES == 8
                M[i]   = JOIN(cv[i],cv[i],0,2,4,6,0,2,4,6);
                M[i+8] = JOIN(cv[i],cv[i],1,3,5,7,1,3,5,7);
#else
                M[i]   = JOIN(cv[i],cv[i],0,2,0,2);
                M[i+8] = JOIN(cv[i],cv[i],1,3,1,3);
#endif
                cv[i] = zero + iv[i];
            }
            low = high = zero;
            flags = PARENT;
        }
        COMPRESS(Vector,low,high,64,flags);
    }
    for (i = 0; i < LANES; ++i)
        for (j = 0; j < 8; ++j) out[i][j] = cv[j][i];
}
#endif

static void parent(U right[8], const U left[8], U root)
{
    U block[16];
    memcpy(block,left,32);
    memcpy(block+8,right,32);
    memcpy(right,iv,32);
    compress(right,block,0,64,PARENT|root);
}

/* Binary carry: a trailing zero in the number of completed subtrees
 * at this height joins two subtrees of the same size. */
static void push(U stack[][8], size_t *depth, U cv[8], size_t count)
{
    while (!(count & 1)) {
        parent(cv,stack[--*depth],0);
        count >>= 1;
    }
    memcpy(stack[(*depth)++],cv,32);
}

void cvm_blake3(Byte out[32], const Byte *in, size_t len)
{
    U stack[54][8], cv[8];
    size_t depth, index;
#if defined(LANES) || !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
    size_t i;
#endif
#ifdef LANES
    U group[LANES][8];
    size_t active, groups;
    int levels;
#endif
    depth = index = 0;
#ifdef LANES
    while (len >= CHUNK*4) {
        active = len / CHUNK;
        if (active > LANES) active = LANES;
        /* Full groups begin at a LANES-aligned chunk index. Reduce
         * only those groups, and leave at least two CVs so ROOT is
         * applied in the final fold. A partial group is always last. */
        levels = active == LANES && LANES >= 8 ? 2 : 0;
        parallel(group,in,index,(int)active,levels);
        groups = active >> levels;
        for (i = 0; i < groups; ++i) {
            index += 1U << levels;
            if (i+1 == groups && len == CHUNK*active) {
                memcpy(cv,group[i],sizeof cv);
                goto finish;
            }
            /* Count subtrees at this height, not individual chunks. */
            push(stack,&depth,group[i],index >> levels);
        }
        in += CHUNK*active;
        len -= CHUNK*active;
    }
#endif
    while (len > CHUNK) {
        chunk(cv,in,CHUNK,index,0);
        push(stack,&depth,cv,++index);
        in += CHUNK;
        len -= CHUNK;
    }
    chunk(cv,in,len,index,depth ? 0 : ROOT);
#ifdef LANES
finish:
#endif
    while (depth) {
        --depth;
        parent(cv,stack[depth],depth ? 0 : ROOT);
    }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    memcpy(out,cv,32);
#else
    for (i = 0; i < 32; ++i) out[i] = (Byte)(cv[i/4] >> (8*(i%4)));
#endif
}
