/* The curve test points come from StarkWare's Cairo 1 test_contract.cairo.
 * See crypto.md for sources and the scope of these VM boundary tests. */
#include "crypto.h"
#include <stdio.h>
#include <stdlib.h>

#ifdef BF_CRYPTO_CONTRACT
/* Optional integration runner. The Python adapter only loads typed CASM.
 * Execution goes through the transaction host and a real Cairo VM worker. */
unsigned long bf_test_crypto_contract(CvmClass *image, const char *name)
{
    BfFrame f;
    BfExecutor e;
    BfCall call;
    CvmWorker *worker;
    CvmRequest request;
    CvmReceipt result;
    CvmError error;
    Felt selector;
    size_t sizes[256];
    CvmLimits limits = {256, 500000, 8192, 128, 200000, 0, 0, 64, 1024, 4096, 64, 0};
    memset(&f, 0, sizeof f);
    memset(&e, 0, sizeof e);
    memset(&call, 0, sizeof call);
    memset(&request, 0, sizeof request);
    memset(sizes, 0, sizeof sizes);
    if (!bf_selector(&selector, name) ||
        cvm_worker_create(image, CVM_EXTERNAL, &selector, CVM_PROFILE_LEAF, &limits, &worker))
        return 0;
    call.sierra = 1;
    call.phase = e.receipt.phase = BF_EXECUTE;
    e.calls = &call;
    e.limits.vm = limits;
    f.e = &e;
    f.sizes = sizes;
    f.dispatch.host.syscall = bf_syscall;
    f.dispatch.host.context = &f;
    request.gas = 1000000000;
    request.steps = limits.steps;
    error = cvm_worker_dispatch(worker, &request, &result, &f.dispatch);
    bf_crypto_free(&f);
    cvm_worker_destroy(worker);
    if (error || result.panicked || !e.receipt.syscalls || e.fault ||
        result.result.begin.off != result.result.end.off)
        return 0;
    return request.gas - result.gas_left;
}
#else

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "test_crypto.c:%d failed %s\n", __LINE__, #test); \
    exit(1); \
} } while (0)
#define SEGMENTS 32

static CvmValue word(unsigned long number)
{
    CvmValue r;
    memset(&r, 0, sizeof r);
    r.kind = CVM_FELT;
    r.as.f.limb[0] = number;
    return r;
}

static CvmValue ptr(long seg, unsigned long off)
{
    CvmValue v;
    v = word(0);
    v.kind = CVM_PTR;
    v.as.p.seg = seg;
    v.as.p.off = off;
    return v;
}

static CvmValue hex(const char *s)
{
    CvmValue v;
    v = word(0);
    CHECK(felt_parse(&v.as.f, s));
    return v;
}

static int equal(CvmValue a, CvmValue b)
{
    return a.kind == CVM_FELT && b.kind == CVM_FELT &&
           !memcmp(a.as.f.limb, b.as.f.limb, sizeof a.as.f.limb);
}

static void rejected(Cvm *v, CvmValue *out, const char *reason)
{
    CHECK(equal(out[1], word(1)));
    CHECK(out[2].kind == CVM_PTR && out[3].kind == CVM_PTR);
    CHECK(out[2].as.p.seg == out[3].as.p.seg && !out[2].as.p.off && out[3].as.p.off == 1);
    CHECK(equal(cvm_read(v, out[2].as.p), hex(reason)));
    out[1] = word(0);
}

static void test_keccak(BfFrame *f, Cvm *v)
{
    CvmValue x[4], out[4];
    size_t n, i;
    unsigned long cost;
    CHECK(!bf_fee_syscall(NULL, BF_SYS_KECCAK_ROUND, 0, &cost));
    CHECK(cost == 165137);
    for (i = 0; i < 34; ++i)
        CHECK(!cvm_write(v, ptr(1,i).as.p, word(i * 0x100000000000001UL)));
    x[2] = x[3] = ptr(1,0);
    out[0] = out[1] = word(0);
    CHECK(!bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n));
    CHECK(n == 4 && equal(out[2], word(0)) && equal(out[3], word(0)));
    x[3] = ptr(1, 16);
    CHECK(!bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n));
    rejected(v, out, "0x496e76616c696420696e707574206c656e677468");
    x[3] = ptr(1,17);
    out[0] = word(cost - 1);
    CHECK(!bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n));
    rejected(v, out, "0x4f7574206f6620676173");
    CHECK(equal(out[0], word(cost-1)));
    CHECK(!f->e->receipt.usage.vm.steps && !f->e->receipt.primitives.steps);
    out[0] = word(cost);
    CHECK(!bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n));
    CHECK(n == 4 && equal(out[0], word(0)));
    CHECK(equal(out[2], hex("0x782627f7390480d56b717a782893cb1e")));
    CHECK(equal(out[3], hex("0x906f02bb606bde68c8432f151d10352a")));
    f->e->calls[0].sierra = 1;
    out[0] = word(2 * cost + 1);
    x[3] = ptr(1,34);
    CHECK(!bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n));
    CHECK(n == 4 && equal(out[0], word(1)));
    CHECK(equal(out[2], hex("0x84b0825917909331f5fe3e55d8e093f8")));
    CHECK(equal(out[3], hex("0x09606e47666a66c4a2ed7361fd72cea4")));
    CHECK(f->e->receipt.usage.vm.builtins[CVM_KECCAK] == 1);
    CHECK(f->e->receipt.primitives.builtins[CVM_KECCAK] == 3);
    x[3] = ptr(1,35);
    CHECK(bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n) == CVM_MISSING);
    CHECK(!cvm_write(v, ptr(1,34).as.p, hex("0x10000000000000000")));
    CHECK(bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n) == CVM_OPERAND);
    x[3] = ptr(2,34);
    CHECK(bf_crypto(f, v, BF_SYS_KECCAK, x, out, &n) == CVM_ADDRESS);
}

static void test_sha(BfFrame *f, Cvm *v, int wide)
{
    static const unsigned long iv[] = {
        0x6a09e667f3bcc908UL, 0xbb67ae8584caa73bUL, 0x3c6ef372fe94f82bUL, 0xa54ff53a5f1d36f1UL,
        0x510e527fade682d1UL, 0x9b05688c2b3e6c1fUL, 0x1f83d9abfb41bd6bUL, 0x5be0cd19137e2179UL
    };
    static const unsigned long expected[][8] = {
        {0xba7816bfUL, 0x8f01cfeaUL, 0x414140deUL, 0x5dae2223UL,
         0xb00361a3UL, 0x96177a9cUL, 0xb410ff61UL, 0xf20015adUL},
        {0xddaf35a193617abaUL, 0xcc417349ae204131UL, 0x12e6fa4e89a97ea2UL, 0x0a9eeee64b55d39aUL,
         0x2192992a274fc1a8UL, 0x36ba3c23a3feebbdUL, 0x454d4423643ce80eUL, 0x2a9ac94fa54ca49fUL}
    };
    BfSyscall op;
    CvmValue x[4], out[3];
    long seg, result;
    size_t n, i;
    seg = 2 + wide;
    op = wide ? BF_SYS_SHA512_PROCESS_BLOCK : BF_SYS_SHA256_PROCESS_BLOCK;
    for (i = 0; i < 8; ++i)
        CHECK(!cvm_write(v, ptr(seg,i).as.p, word(wide ? iv[i] : iv[i] >> 32)));
    CHECK(!cvm_write(v, ptr(seg,8).as.p, word(wide ? 0x6162638000000000UL : 0x61626380UL)));
    for (i = 9; i < 23; ++i)
        CHECK(!cvm_write(v, ptr(seg,i).as.p, word(0)));
    CHECK(!cvm_write(v, ptr(seg,23).as.p, word(24)));
    x[2] = ptr(seg,0);
    x[3] = ptr(seg,8);
    out[0] = word(7);
    out[1] = word(0);
    CHECK(!bf_crypto(f, v, op, x, out, &n));
    CHECK(n == 3 && equal(out[0], word(7)) && out[2].kind == CVM_PTR && !out[2].as.p.off);
    result = out[2].as.p.seg;
    CHECK(f->sizes[result] == 9);
    CHECK(!bf_crypto(f, v, op, x, out, &n));
    CHECK(out[2].as.p.seg == result && out[2].as.p.off == 8);
    CHECK(f->sizes[result] == 17);
    for (i = 0; i < 16; ++i)
        CHECK(equal(cvm_read(v, ptr(result,i).as.p), word(expected[wide][i%8])));
    x[3] = ptr(seg,ULONG_MAX);
    CHECK(bf_crypto(f, v, op, x, out, &n) == CVM_OPERAND);
    x[3] = ptr(1,19);
    CHECK(bf_crypto(f, v, op, x, out, &n) == CVM_OPERAND);
}

static void test_curve(BfFrame *f, Cvm *v, int r1)
{
    static const char *const coords[][4] = {
        {"0xe3e70682c2094cac629f6fbed82c07cd", "0xf728b4fa42485e3a0a5d2f346baa9455",
         "0x08e031ab54fc0c4a8f0dc94fad0d0611", "0x8e182ca967f38e1bd6a49583f43f1876"},
        {"0x2d483fe223b12b91047d83258a958b0f", "0x502a43ce77c6f5c736a82f847fa95f8c",
         "0xce729c7704f4ddf2eaaf0b76209fe1b0", "0xdb0a2e6710c71ba80afeb3abdf69d306"}
    };
    BfSyscall create, get, add, mul, from_x;
    CvmValue x[6], out[6], p, q, doubled[4];
    size_t n, i;
    create = r1 ? BF_SYS_SECP256R1_NEW : BF_SYS_SECP256K1_NEW;
    get = r1 ? BF_SYS_SECP256R1_GET_XY : BF_SYS_SECP256K1_GET_XY;
    add = r1 ? BF_SYS_SECP256R1_ADD : BF_SYS_SECP256K1_ADD;
    mul = r1 ? BF_SYS_SECP256R1_MUL : BF_SYS_SECP256K1_MUL;
    from_x = r1 ? BF_SYS_SECP256R1_GET_POINT_FROM_X : BF_SYS_SECP256K1_GET_POINT_FROM_X;
    out[0] = out[1] = word(0);
    x[2] = x[3] = x[5] = word(0);
    x[4] = word(1);
    CHECK(!bf_crypto(f, v, create, x, out, &n));
    CHECK(n == 4 && equal(out[2], word(1)) && equal(out[3], word(0)));
    if (!r1) {
        CHECK(!bf_crypto(f, v, from_x, x, out, &n));
        CHECK(n == 4 && equal(out[2], word(1)) && equal(out[3], word(0)));
    }
    x[2] = hex(r1 ? "0x00000000ffffffffffffffffffffffff" : "0xfffffffffffffffffffffffefffffc2f");
    x[3] = hex(r1 ? "0xffffffff000000010000000000000000" : "0xffffffffffffffffffffffffffffffff");
    CHECK(!bf_crypto(f, v, create, x, out, &n));
    rejected(v, out, "0x496e76616c696420617267756d656e74");
    CHECK(!bf_crypto(f, v, from_x, x, out, &n));
    rejected(v, out, "0x496e76616c696420617267756d656e74");
    for (i = 0; i < 4; ++i)
        x[i+2] = hex(coords[r1][i]);
    CHECK(!bf_crypto(f, v, create, x, out, &n));
    CHECK(equal(out[2], word(0)) && out[3].kind == CVM_PTR);
    p = out[3];
    x[4] = word(2);
    CHECK(bf_crypto(f, v, from_x, x, out, &n) == CVM_OPERAND);
    x[4] = word(r1 ? 0 : 1);
    CHECK(!bf_crypto(f, v, from_x, x, out, &n));
    CHECK(equal(out[2], word(0)) && out[3].kind == CVM_PTR);
    q = out[3];
    CHECK(q.as.p.seg == p.as.p.seg && q.as.p.off == p.as.p.off + 6);
    x[2] = q;
    CHECK(!bf_crypto(f, v, get, x, out, &n));
    CHECK(n == 6);
    for (i = 0; i < 4; ++i)
        CHECK(equal(out[i+2], hex(coords[r1][i])));
    x[2] = p;
    x[3] = q;
    CHECK(!bf_crypto(f, v, add, x, out, &n));
    CHECK(n == 3 && out[2].kind == CVM_PTR);
    x[2] = out[2];
    CHECK(!bf_crypto(f, v, get, x, out, &n));
    memcpy(doubled, out + 2, sizeof doubled);
    x[2] = p;
    x[3] = word(2);
    x[4] = word(0);
    CHECK(!bf_crypto(f, v, mul, x, out, &n));
    x[2] = out[2];
    CHECK(!bf_crypto(f, v, get, x, out, &n));
    for (i = 0; i < 4; ++i)
        CHECK(equal(out[2+i], doubled[i]));
    x[2] = p;
    CHECK(bf_crypto(f, v, r1 ? BF_SYS_SECP256K1_GET_XY : BF_SYS_SECP256R1_GET_XY,
                    x, out, &n) == CVM_OPERAND);
    ++x[2].as.p.off;
    CHECK(bf_crypto(f, v, get, x, out, &n) == CVM_OPERAND);
    x[2] = x[3] = x[4] = x[5] = word(0);
    CHECK(!bf_crypto(f, v, create, x, out, &n));
    CHECK(equal(out[2], word(0)) && out[3].kind == CVM_PTR);
    x[2] = out[3];
    CHECK(!bf_crypto(f, v, get, x, out, &n));
    for (i = 0; i < 4; ++i)
        CHECK(equal(out[2+i], word(0)));
    x[2] = hex("0x100000000000000000000000000000000");
    CHECK(bf_crypto(f, v, create, x, out, &n) == CVM_OPERAND);
}

int main(void)
{
    BfFrame f;
    BfExecutor e;
    BfCall call;
    Cvm *v;
    CvmProgram *code;
    size_t i, width, caps[SEGMENTS], sizes[SEGMENTS];
    Felt ret;
    CHECK(felt_parse(&ret, "0x208b7fff7fff7ffe"));
    code = cvm_program(&ret, 1);
    CHECK(code);
    for (i = 0; i < SEGMENTS; ++i)
        caps[i] = 64;
    v = cvm_new(code, caps, SEGMENTS, 0);
    CHECK(v);
    memset(&f, 0, sizeof f);
    memset(&e, 0, sizeof e);
    memset(&call, 0, sizeof call);
    memset(sizes, 0, sizeof sizes);
    f.e = &e;
    f.sizes = sizes;
    f.dispatch.host.next_segment = 4;
    e.calls = &call;
    e.limits.vm.segments = SEGMENTS;
    CHECK(!strcmp(bf_crypto_name(BF_SYS_SECP256K1_NEW, &width), "Secp256k1New"));
    CHECK(width == 6 && !bf_crypto_name(BF_SYS_KECCAK_ROUND, &width));
    test_keccak(&f, v);
    test_sha(&f, v, 0);
    test_sha(&f, v, 1);
    test_curve(&f, v, 0);
    test_curve(&f, v, 1);
    CHECK(!e.fault);
    bf_crypto_free(&f);
    bf_crypto_free(&f);
    cvm_free(v);
    cvm_program_free(code);
    puts("Blockifier Keccak, SHA and secp syscalls passed");
    return 0;
}
#endif
