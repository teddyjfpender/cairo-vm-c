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
#if defined(CVM_USE_SIMD) && defined(__AVX2__) && !defined(__AVX512F__)
/* AVX2 has byte shuffles but no dword rotates. The masks rotate
 * each little-endian word independently, including in the wide walk. */
typedef Byte Bytes16 __attribute__((vector_size(16)));
typedef Byte Bytes32 __attribute__((vector_size(32)));
#define R16(x) (Row)__builtin_shufflevector((Bytes16)(x),(Bytes16)(x), \
     2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13)
#define R8(x) (Row)__builtin_shufflevector((Bytes16)(x),(Bytes16)(x), \
     1,2,3,0, 5,6,7,4, 9,10,11,8, 13,14,15,12)
#else
#define R16(x) ROT(x,16)
#define R8(x) ROT(x,8)
#endif
#define G(a,b,c,d,x,y) do { \
    a = a + (x) + b; d = R16(d ^ a); c += d; b = ROT(b ^ c,12); \
    a = a + (y) + b; d = R8(d ^ a); c += d; b = ROT(b ^ c, 7); \
} while (0)
#define ROUND(i,j,k,l,m,n,o,p,q,r,s,t,u,v,w,x) \
    G(a,e,aa,ee,M[i],M[j]); G(b,f,bb,ff,M[k],M[l]); \
    G(c,g,cc,gg,M[m],M[n]); G(d,h,dd,hh,M[o],M[p]); \
    G(a,f,cc,hh,M[q],M[r]); G(b,g,dd,ee,M[s],M[t]); \
    G(c,h,aa,ff,M[u],M[v]); G(d,e,bb,gg,M[w],M[x])

/* Message schedule for a scalar block or a vector of independent chunks. */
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

#if defined(CVM_USE_SIMD) && defined(__AVX2__)
typedef U Row __attribute__((vector_size(16)));
/* Group message words into the column and diagonal inputs of G.
 * In both orientations row b stays fixed. Diagonals therefore start
 * with the last pair. Carry each block through the standard permutation
 * (2,6,3,10,7,0,4,13,1,11,12,5,9,14,15,8) between rounds. t and u
 * gather the four pairs reused by the next m1, m2 and m3. */
#define ROW_ROUNDS(T,SHUF) do { \
    T m0, m1, m2, m3, t, u; \
    int round; \
    m0 = SHUF(msg[0],msg[1],0,2,4,6); \
    m1 = SHUF(msg[0],msg[1],1,3,5,7); \
    m2 = SHUF(msg[2],msg[3],6,0,2,4); \
    m3 = SHUF(msg[2],msg[3],7,1,3,5); \
    for (round = 0; ; ++round) { \
        G(a,b,c,d,m0,m1); \
        a = SHUF(a,a,3,0,1,2); \
        c = SHUF(c,c,1,2,3,0); \
        d = SHUF(d,d,2,3,0,1); \
        G(a,b,c,d,m2,m3); \
        a = SHUF(a,a,1,2,3,0); \
        c = SHUF(c,c,3,0,1,2); \
        d = SHUF(d,d,2,3,0,1); \
        if (round == 6) break; \
        t = SHUF(m2,m3,1,6,2,7); \
        u = SHUF(m1,m2,2,4,0,7); \
        m2 = SHUF(m3,u,0,6,7,1); \
        m3 = SHUF(t,u,0,1,4,5); \
        t = SHUF(m0,t,3,6,0,7); \
        m0 = SHUF(m0,m1,1,5,7,2); \
        m1 = t; \
    } \
    a ^= c; \
    b ^= d; \
} while (0)
static void compress(U cv[8], const void *data, size_t counter, U len, U flags)
{
    Row a, b, c, d, msg[4];
    memcpy(&a,cv,16);
    memcpy(&b,cv+4,16);
    memcpy(&c,iv,16);
    d[0] = (U)counter;
    d[1] = (U)(counter >> 32);
    d[2] = len;
    d[3] = flags;
    memcpy(msg,data,64);
    ROW_ROUNDS(Row,__builtin_shufflevector);
    memcpy(cv,&a,16);
    memcpy(cv+4,&b,16);
}
#else
static void compress(U cv[8], const void *data, size_t counter, U len, U flags)
{
    const U zero = 0;
    U M[16];
    memcpy(M,data,64);
    COMPRESS(U,(U)counter,(U)(counter >> 32),len,flags);
}

#endif

static void load(U words[16], const Byte *in, size_t n)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    /* Complete blocks stay on fixed-width loads. On the final tail
     * copy whole half-blocks first and pad only the remainder. */
    if (n == 64) {
        memcpy(words,in,64);
    } else {
        if (n >= 32) {
            memcpy(words,in,32);
            n -= 32;
            in += 32;
            words += 8;
        } else memset(words+8,0,32);
        memset(words,0,32);
        if (n) memcpy(words,in,n);
    }
#else
    size_t i;
    memset(words,0,64);
    for (i = 0; i < n; ++i) words[i/4] |= (U)in[i] << (8*(i%4));
#endif
}

static void chunk(U cv[8], const Byte *in, size_t len, size_t index, U root)
{
    U block[16], start;
    const void *p;
    memcpy(cv,iv,sizeof iv);
    start = START;
    for (;;) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if (len >= 64) p = in;
        else
#endif
        {
            load(block,in,len < 64 ? len : 64);
            p = block;
        }
        if (len <= 64) {
            compress(cv,p,index,(U)len,start|END|root);
            return;
        }
        compress(cv,p,index,64,start);
        start = 0;
        len -= 64;
        in += 64;
    }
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

#if LANES == 8
#undef R16
#undef R8
#define R16(x) (Vector)__builtin_shufflevector((Bytes32)(x),(Bytes32)(x), \
     2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13, \
     18,19,16,17, 22,23,20,21, 26,27,24,25, 30,31,28,29)
#define R8(x) (Vector)__builtin_shufflevector((Bytes32)(x),(Bytes32)(x), \
     1,2,3,0, 5,6,7,4, 9,10,11,8, 13,14,15,12, \
     17,18,19,16, 21,22,23,20, 25,26,27,24, 29,30,31,28)
#endif
#if LANES >= 8
/* In a short group (2 to 4 chunks) each 128-bit part of a vector
 * works on one chunk. Map a two-row shuffle to the same pair of
 * parts in its two input vectors. Duplicate the first input into
 * unused parts so the last block needs no accessible padding. */
#define PARTS (LANES/4)
#define MAP(i) ((i)<4?(i):(i)+LANES-4)
#define REP(a) (a)[0],(a)[1],(a)[2],(a)[3]
#if LANES == 16
#define SPLAT(a) REP(a), REP(a), REP(a), REP(a)
#define PERM(a,b,i,j,k,l) JOIN(a,b,MAP(i),MAP(j),MAP(k),MAP(l), \
        MAP(i)+4,MAP(j)+4,MAP(k)+4,MAP(l)+4, \
        MAP(i)+8,MAP(j)+8,MAP(k)+8,MAP(l)+8, \
        MAP(i)+12,MAP(j)+12,MAP(k)+12,MAP(l)+12)
#else
#define SPLAT(a) REP(a), REP(a)
#define PERM(a,b,i,j,k,l) JOIN(a,b,MAP(i),MAP(j),MAP(k),MAP(l), \
        MAP(i)+4,MAP(j)+4,MAP(k)+4,MAP(l)+4)
#endif
static void small(U out[][8], const Byte *in, size_t index, int active)
{
    Vector a = { SPLAT(iv) };
    Vector b = { SPLAT(iv+4) };
    const Vector init = a;
    Vector c, d = init, msg[4];    /* the loop sets all of d, but GCC cannot see it */
    const Byte *source[PARTS];
    U flags;
    int i, j, off;
    for (j = 0; j < PARTS; ++j)
        source[j] = j < active ? in+j*CHUNK : in;
    for (off = 0; off < CHUNK; off += 64) {
        flags = off == 0 ? START : off == CHUNK-64 ? END : 0;
        for (j = 0; j < PARTS; ++j) {
            d[j*4] = (U)(index+j);
            d[j*4+1] = (U)((index+j)>>32);
            d[j*4+2] = 64;
            d[j*4+3] = flags;
        }
        c = init;
        for (i = 0; i < 4; ++i)
            for (j = 0; j < PARTS; ++j)
                memcpy((Byte *)&msg[i]+16*j,source[j]+off+16*i,16);
        ROW_ROUNDS(Vector,PERM);
    }
    for (j = 0; j < active; ++j) {
        memcpy(out[j],(Byte *)&a+16*j,16);
        memcpy(out[j]+4,(Byte *)&b+16*j,16);
    }
}
#undef SPLAT
#undef REP
#undef PERM
#undef MAP
#endif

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
    while (len >= CHUNK*(LANES >= 8 ? 2 : 4)) {
        active = len / CHUNK;
        if (active > LANES) active = LANES;
#if LANES == 8
        /* The third chunk is cheaper to leave for the serial tail
         * than to promote this group to the full transposed walk. */
        if (active == PARTS+1) --active;
#endif
        /* Full groups begin at a LANES-aligned chunk index. Reduce
         * only those groups, and leave at least two CVs so ROOT is
         * applied in the final fold. A partial group is always last. */
        levels = active == LANES && LANES >= 8 ? 2 : 0;
#if LANES >= 8
        if (active <= PARTS) small(group,in,index,(int)active);
        else
#endif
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
