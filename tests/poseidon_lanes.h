/* Scalar semantics for just the intrinsics in poseidon_ifma.h. No x86
 * instruction or special target flag is required. All lanes wrap at 64
 * bits, and IFMA consumes only the low 52 bits of each multiplicand. */
#include <string.h>
typedef struct { Word x[8]; } Soft8;

static Soft8 soft_set1_epi64(long value)
{
    Soft8 r;
    int i;
    for (i = 0; i < 8; ++i) r.x[i] = (Word)value;
    return r;
}

#define soft_setzero_si512() soft_set1_epi64(0)

static Soft8 soft_loadu_si512(const void *address)
{
    Soft8 r;
    memcpy(r.x,address,sizeof r.x);
    return r;
}

static void soft_storeu_si512(void *address, Soft8 a)
{
    memcpy(address,a.x,sizeof a.x);
}

#define BINARY(name,op) \
static Soft8 name(Soft8 a, Soft8 b) \
{ \
    int i; \
    for (i = 0; i < 8; ++i) a.x[i] = a.x[i] op b.x[i]; \
    return a; \
}

BINARY(soft_add_epi64,+)
BINARY(soft_sub_epi64,-)
BINARY(soft_and_si512,&)
#undef BINARY

static Soft8 soft_srli_epi64(Soft8 a, int shift)
{
    int i;
    for (i = 0; i < 8; ++i) a.x[i] >>= shift;
    return a;
}

static Soft8 soft_srai_epi64(Soft8 a, int shift)
{
    int i;
    Word mask;
    for (i = 0; i < 8; ++i) {
        mask = 0UL - (a.x[i] >> 63);
        a.x[i] = ((a.x[i] ^ mask) >> shift) ^ mask;
    }
    return a;
}

static Soft8 soft_madd52lo_epu64(Soft8 acc, Soft8 a, Soft8 b)
{
    int i;
    for (i = 0; i < 8; ++i)
        acc.x[i] += (a.x[i]*b.x[i]) & ((1UL << 52) - 1);
    return acc;
}

static Soft8 soft_madd52hi_epu64(Soft8 acc, Soft8 a, Soft8 b)
{
    Word x, y, xh, yh, mid;
    const Word mask = (1UL << 26) - 1;
    int i;
    for (i = 0; i < 8; ++i) {
        x = a.x[i] & mask;
        y = b.x[i] & mask;
        xh = (a.x[i] >> 26) & mask;
        yh = (b.x[i] >> 26) & mask;
        mid = x*yh + y*xh + ((x*y) >> 26);
        acc.x[i] += xh*yh + (mid >> 26);
    }
    return acc;
}
