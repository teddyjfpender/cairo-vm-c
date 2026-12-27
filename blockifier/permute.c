/* Keccak-f[1600] of FIPS 202 and Starknet's Poseidon (Hades, 8 full and 83
 * partial rounds over three elements). See poseidon_keys.py for its constants. */
#include "permute.h"
#include "poseidon_keys.h"

static unsigned long rotate(unsigned long x, unsigned n)
{
    return n ? x << n | x >> (64-n) : x;
}

void bf_keccak_f(unsigned long a[25])
{
    /* Lane x+5y goes to y+5(2x+3y) in pi, and turns by this much in rho. */
    static const unsigned char turn[25] = {
        0, 1, 62, 28, 27, 36, 44, 6, 55, 20, 3, 10, 43,
        25, 39, 41, 45, 15, 21, 8, 18, 2, 61, 56, 14
    };
    unsigned long b[25], c[5], d;
    unsigned x, y, round, bit, lfsr;
    lfsr = 1;
    for (round = 0; round < 24; ++round) {
        for (x = 0; x < 5; ++x) c[x] = a[x]^a[x+5]^a[x+10]^a[x+15]^a[x+20];
        for (x = 0; x < 5; ++x) {
            d = c[(x+4)%5]^rotate(c[(x+1)%5],1);
            for (y = 0; y < 5; ++y)
                b[y+5*((2*x+3*y)%5)] = rotate(a[x+5*y]^d,turn[x+5*y]);
        }
        for (y = 0; y < 25; y += 5)
            for (x = 0; x < 5; ++x) a[y+x] = b[y+x]^(~b[y+(x+1)%5] & b[y+(x+2)%5]);
        /* iota: the constant has the next bits of a shift register at 2^i-1. */
        for (bit = 1; bit <= 64; bit *= 2) {
            if (lfsr & 1) a[0] ^= 1UL << (bit-1);
            lfsr = lfsr & 0x80 ? lfsr << 1 ^ 0x171 : lfsr << 1;
        }
    }
}

static void cube(Felt *x, const Felt *key)
{
    Felt square;
    felt_add(x,x,key);
    felt_mul(&square,x,x);
    felt_mul(x,&square,x);
}

void bf_poseidon(Felt s[3])
{
    const Felt *key;
    Felt sum, two;
    int round;
    key = keys;
    for (round = 0; round < 91; ++round) {
        if (round < 4 || round >= 87) {
            cube(s,key++);
            cube(s+1,key++);
        }
        cube(s+2,key++);
        /* Rows (3,1,1), (1,-1,1) and (1,1,-2): the sum plus 2a, -2b, -3c. */
        felt_add(&sum,s,s+1);
        felt_add(&sum,&sum,s+2);
        felt_add(&two,s,s);
        felt_add(s,&sum,&two);
        felt_add(&two,s+1,s+1);
        felt_sub(s+1,&sum,&two);
        felt_add(&two,s+2,s+2);
        felt_add(&two,&two,s+2);
        felt_sub(s+2,&sum,&two);
    }
}
