/* The curve test points come from StarkWare's Cairo 1 test_contract.cairo, the
 * Keccak answers from its test of the syscall. See crypto.md for the scope. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crypto.h"
#include "permute.h"

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "test_crypto.c:%d failed %s\n", __LINE__, #test); \
    exit(1); \
} } while (0)

/* Two halves of 128 bits, the low one first, as a contract sees them. */
static CvmU256 halves(const char *low, const char *high)
{
    Felt a, b;
    CvmU256 x;
    CHECK(felt_parse(&a, low) && felt_parse(&b, high));
    x.limb[0] = a.limb[0];
    x.limb[1] = a.limb[1];
    x.limb[2] = b.limb[0];
    x.limb[3] = b.limb[1];
    return x;
}

static int equal(const CvmSecpPoint *a, const CvmSecpPoint *b)
{
    return !memcmp(a, b, sizeof *a);
}

static void lanes(unsigned long *state, size_t first)
{
    size_t i;
    for (i = 0; i < 17; ++i)
        state[i] ^= (first + i) * 0x100000000000001UL;
    bf_keccak_f(state);
}

static void digest(const unsigned long *state, const char *low, const char *high)
{
    CvmU256 wanted;
    wanted = halves(low, high);
    CHECK(!memcmp(state, wanted.limb, sizeof wanted.limb));
}

static void test_keccak(void)
{
    unsigned long state[25];
    memset(state, 0, sizeof state);
    lanes(state, 0);
    digest(state, "0x782627f7390480d56b717a782893cb1e", "0x906f02bb606bde68c8432f151d10352a");
    lanes(state, 17);
    digest(state, "0x84b0825917909331f5fe3e55d8e093f8", "0x09606e47666a66c4a2ed7361fd72cea4");
}

/* The answer to three zeros in the reference implementation of the hash. */
static void test_poseidon(void)
{
    static const char *const wanted[] = {
        "3446325744004048536138401612021367625846492093718951375866996507163446763827",
        "1590252087433376791875644726012779423683501236913937337746052470473806035332",
        "867921192302518434283879514999422690776342565400001269945778456016268852423"
    };
    Felt s[3], x;
    size_t i;
    memset(s, 0, sizeof s);
    bf_poseidon(s);
    for (i = 0; i < 3; ++i) {
        CHECK(felt_parse(&x, wanted[i]));
        CHECK(!memcmp(&x, s+i, sizeof x));
    }
}

static void test_curve(int curve)
{
    static const char *const coords[][4] = {
        {"0xe3e70682c2094cac629f6fbed82c07cd", "0xf728b4fa42485e3a0a5d2f346baa9455",
         "0x08e031ab54fc0c4a8f0dc94fad0d0611", "0x8e182ca967f38e1bd6a49583f43f1876"},
        {"0x2d483fe223b12b91047d83258a958b0f", "0x502a43ce77c6f5c736a82f847fa95f8c",
         "0xce729c7704f4ddf2eaaf0b76209fe1b0", "0xdb0a2e6710c71ba80afeb3abdf69d306"}
    };
    static const char *const order[][2] = {
        {"0xbaaedce6af48a03bbfd25e8cd0364141", "0xfffffffffffffffffffffffffffffffe"},
        {"0xbce6faada7179e84f3b9cac2fc632551", "0xffffffff00000000ffffffffffffffff"}
    };
    const char *const *at;
    BfCurves c;
    CvmSecp q;
    CvmSecpPoint p, got, doubled, infinity;
    memset(&c, 0, sizeof c);
    memset(&q, 0, sizeof q);
    memset(&infinity, 0, sizeof infinity);
    at = coords[curve == CVM_SECP256R1];
    p.x = halves(at[0], at[1]);
    p.y = halves(at[2], at[3]);
    q.curve = curve;
    /* No point has these coordinates, and that is an answer, not a fault. */
    q.op = CVM_SECP_NEW;
    q.a.y.limb[0] = 1;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_NONE);
    if (curve == CVM_SECP256K1) {
        q.op = CVM_SECP_FROM_X;
        CHECK(bf_secp(&c, &q, &got) == CVM_HOST_NONE);
    }
    q.op = CVM_SECP_NEW;
    q.a = p;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &p));
    q.op = CVM_SECP_FROM_X;
    memset(&q.a.y, 0, sizeof q.a.y);
    q.odd = (int)(p.y.limb[0] & 1);
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &p));
    q.odd = !q.odd;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && !equal(&got, &p));
    /* P + (-P) and P + infinity. */
    q.op = CVM_SECP_ADD;
    q.a = p;
    q.b = got;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &infinity));
    q.b = infinity;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &p));
    q.b = p;
    CHECK(bf_secp(&c, &q, &doubled) == CVM_HOST_OK && !equal(&doubled, &infinity));
    q.op = CVM_SECP_MUL;
    q.scalar.limb[0] = 2;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &doubled));
    /* The scalar is any number of 256 bits. This is the order plus one or two. */
    q.scalar = halves(order[curve == CVM_SECP256R1][0], order[curve == CVM_SECP256R1][1]);
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &infinity));
    ++q.scalar.limb[0];
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &p));
    ++q.scalar.limb[0];
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_OK && equal(&got, &doubled));
    /* An operand that no earlier answer can have been is a fault, no verdict. */
    ++q.a.y.limb[0];
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_FAIL);
    q.op = CVM_SECP_MUL + 1;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_CANNOT);
    q.op = CVM_SECP_NEW;
    q.curve = 2;
    CHECK(bf_secp(&c, &q, &got) == CVM_HOST_CANNOT);
    bf_curves_free(&c);
    bf_curves_free(&c);
}

int main(void)
{
    test_keccak();
    test_poseidon();
    test_curve(CVM_SECP256K1);
    test_curve(CVM_SECP256R1);
    puts("Blockifier curve callback, Keccak and Poseidon permutations passed");
    return 0;
}
