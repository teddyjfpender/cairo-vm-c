/* Reset, install public signatures, write key/message pairs and validate.
 * The batch repeats the same fixture. No results survive reset. */
#include "ec.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef NDEBUG
#error "The benchmark relies on assertions"
#endif

static double timer(void) { return 1.0e9 * clock() / CLOCKS_PER_SEC; }
int main(int argc, char **argv)
{
    CvmValue key = {CVM_FELT, {{{0, 0, 0, 0}}}}, msg = {CVM_FELT, {{{2, 0, 0, 0}}}}, malformed;
    CvmAddr stop, addr;
    CvmSignature sig[32];
    CvmCurveTable *t;
    CvmProgram *p;
    Cvm *v;
    CvmError error;
    Felt code = {{0x480080027fff8000UL, 0, 0, 0}};
    size_t caps[] = {1, 20, 64};
    int i, j, h, n = argc < 2 ? 100 : atoi(argv[1]), k, copies, count;
    double start;
    static const char *cases[] = {"valid",       "invalid_msg", "zero_msg", "small",
                                  "invalid_key", "zero_s",      "batch",    "direct"};
    if (n < 1 || n > 100000)
        return 2;
    assert(
        felt_parse(&key.as.f, "0x1ef15c18599971b7beced415a40f0c7deacfd9b0d1819e03d723d8bc943cfca"));
    malformed = key;
    assert(felt_parse(&malformed.as.f,
                      "0x03ee9bffffffffff26ffffffff60ffffffffffffffffffffffffffff004accff"));
    t = cvm_curve_table_new();
    assert(t);
    p = cvm_program(&code, 1);
    assert(p);
    v = cvm_new(p, caps, 3, 0);
    assert(v && !cvm_bind(v, 2, CVM_ECDSA));
    puts("operation calls cpu_ns_per_call checksum");
    for (j = 0; j < 8; j++) {
        cvm_use_curve(v, j == 7 ? NULL : t, NULL);
        assert(felt_parse(&sig[0].r,
                          "0x411494b501a98abd8262b0da1351e17899a0c4ef23dd2f96fec5ba847310b20"));
        assert(felt_parse(&sig[0].s,
                          "0x405c3191ab3883ef2b763af35bc5f5d15b3b4e99461d70e84c654a351a7c81b"));
        msg.as.f.limb[0] = j == 1 ? 3 : j == 2 ? 0 : 2;
        if (j == 3) {
            felt_parse(&sig[0].r, "1");
            felt_parse(&sig[0].s, "1");
        }
        if (j == 5)
            felt_parse(&sig[0].s, "0");
        copies = j == 6 ? 32 : 1;
        count = j == 5 ? 10000 * n : j == 4 ? 4 * n : j == 6 ? (n + 31) / 32 : n;
        for (h = 1; h < copies; h++)
            sig[h] = sig[0];
        start = timer();
        k = 0;
        for (i = 0; i < count; ++i) {
            cvm_reset(v);
            assert(!cvm_signatures(v, 2, sig, copies));
            addr.seg = 2;
            for (h = 0; h < copies; h++) {
                addr.off = h * 2;
                assert(!cvm_write(v, addr, j == 4 ? malformed : key));
                addr.off++;
                assert(!cvm_write(v, addr, msg));
            }
            error = cvm_validate(v, 2, &stop);
            if (j == 0 || j == 6 || j == 7) {
                assert(!error && stop.off == (size_t)copies * 2);
                k++;
            } else
                assert(error == CVM_BUILTIN);
        }
        printf("ec_%s %d %.2f %d\n", cases[j], count, (timer() - start) / count, k);
    }
    cvm_free(v);
    cvm_program_free(p);
    cvm_curve_table_free(t);
    return 0;
}
