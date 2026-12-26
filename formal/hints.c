/* Run the exact u64_safe_divmod program emitted by formal/Hints.lean.
 * The hostile path never invokes DivMod, even on honest proposals. */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "builtin.h"
#include "hints.h"
#include "hint_image.h"

#define CHECK(e) do { if (!(e)) { fprintf(stderr, "hints:%d: %s\n", \
                        __LINE__, #e); exit(1); } } while (0)
#define N (sizeof image / sizeof *image)

typedef struct {
    CvmProgram *program;
    Cvm *v;
    CvmHints *honest, *hostile;
} Fixture;

static CvmValue number(CvmWord n)
{
    CvmValue v = {CVM_FELT, {{{0,0,0,0}}}};
    v.as.f.limb[0] = n;
    return v;
}

static CvmValue pointer(long seg)
{
    CvmValue v;
    v.kind = CVM_PTR;
    v.as.p.seg = seg;
    v.as.p.off = 0;
    return v;
}

static void setup(Fixture *f, size_t patch, CvmWord replacement)
{
    Felt code[N];
    size_t caps[] = {N, 13, 3, 0};
    CvmHint h;
    size_t i;
    memset(code, 0, sizeof code);
    for (i = 0; i < N; ++i)
        code[i].limb[0] = i == patch ? replacement : image[i];
    f->program = cvm_program(code, N);
    CHECK(f->program);
    f->v = cvm_new(f->program, caps, 4, 0);
    CHECK(f->v);
    cvm_require_v4(f->v, 1);
    CHECK(cvm_bind(f->v, 2, CVM_RANGE128) == CVM_OK);
    memset(&h, 0, sizeof h);
    h.kind = CVM_DIVMOD;
    h.args[0].kind = h.args[1].kind = CVM_DEREF;
    h.args[0].a.fp = h.args[1].a.fp = 1;
    h.args[0].a.offset = -4;
    h.args[1].a.offset = -3;
    h.out[0].offset = 3;
    h.out[1].offset = 4;
    f->honest = cvm_hints(f->program, &h, 1);
    f->hostile = cvm_hints(f->program, NULL, 0);
    CHECK(f->honest && f->hostile);
}

static void release(Fixture *f)
{
    cvm_hints_free(f->honest);
    cvm_hints_free(f->hostile);
    cvm_free(f->v);
    cvm_program_free(f->program);
}

static CvmAddr stack(CvmWord off)
{
    CvmAddr a;
    a.seg = 1;
    a.off = off;
    return a;
}

static int same(CvmValue a, CvmValue b)
{
    return a.kind == CVM_FELT && b.kind == CVM_FELT &&
        memcmp(a.as.f.limb, b.as.f.limb, sizeof a.as.f.limb) == 0;
}

/* q,r are either expected results for the honest hint or direct proposals
 * to the two untrusted slots. Acceptance includes the exact return ABI. */
static CvmError execute(Fixture *f, int fast, int inject, CvmWord a, CvmWord b,
                        CvmValue q, CvmValue r)
{
    CvmRegs regs = {{0,0},5,5};
    CvmAddr end = {3,0}, limit;
    CvmHost host = {4, NULL, NULL};
    CvmValue rc;
    CvmError err;
    size_t done;
    Cvm *v;

    v = f->v;
    cvm_reset(v);
    cvm_start(v, regs);
    CHECK(!cvm_write(v, stack(0), pointer(2)));
    CHECK(!cvm_write(v, stack(1), number(a)));
    CHECK(!cvm_write(v, stack(2), number(b)));
    CHECK(!cvm_write(v, stack(3), pointer(1)));
    CHECK(!cvm_write(v, stack(4), pointer(3)));
    if (inject) {
        CHECK(!cvm_write(v, stack(8), q));
        CHECK(!cvm_write(v, stack(9), r));
    }
    err = cvm_run_hinted(v, inject ? f->hostile : f->honest, &host,
                         12, &end, NULL, &done, fast);
    if (err) return err;
    regs = cvm_regs(v);
    CHECK(done == 11 && regs.pc.seg == 3 && regs.pc.off == 0);
    CHECK(regs.ap == 13 && regs.fp == 0);
    CHECK(cvm_validate(v, 2, &limit) == CVM_OK);
    rc = cvm_read(v, stack(10));
    CHECK(rc.kind == CVM_PTR && rc.as.p.seg == limit.seg && rc.as.p.off == limit.off);
    CHECK(limit.seg == 2 && limit.off == 3);
    CHECK(same(q, cvm_read(v, stack(11))) && same(r, cvm_read(v, stack(12))));
    return CVM_OK;
}

static void mutant(Fixture *f, size_t pc, CvmWord edit, CvmWord a, CvmWord b,
                   CvmValue q, CvmValue r, CvmError expected)
{
    Fixture bad;
    int fast;
    setup(&bad, pc, edit);
    for (fast = 0; fast < 2; ++fast) {
        CHECK(execute(f, fast, 1, a, b, q, r) == expected);
        CHECK(execute(&bad, fast, 1, a, b, q, r) == CVM_OK);
    }
    release(&bad);
}

static void check(Fixture *f)
{
    CvmWord a, b, q, r;
    CvmError error;
    int fast;
    CvmValue minus_one = {CVM_FELT, {{{0,0,0,0x0800000000000011UL}}}};
    CvmValue half = {CVM_FELT, {{{1,0,0x8000000000000000UL,0x0400000000000008UL}}}};

    for (fast = 0; fast < 2; ++fast) {
        for (a = 0; a < 16; ++a) for (b = 1; b < 16; ++b) {
            CHECK(!execute(f, fast, 0, a, b, number(a/b), number(a%b)));
            for (q = 0; q < 16; ++q) for (r = 0; r < 16; ++r) {
                error = r >= b ? CVM_BUILTIN : a == b*q+r ? CVM_OK : CVM_ASSERT;
                CHECK(execute(f, fast, 1, a, b, number(q), number(r)) == error);
            }
        }
        for (b = 1; b; b <<= 1) {
            a = ULONG_MAX;
            CHECK(!execute(f, fast, 0, a, b, number(a/b), number(a%b)));
            CHECK(!execute(f, fast, 0, a, a-b, number(a/(a-b)), number(a%(a-b))));
        }
        CHECK(execute(f, fast, 0, 0, 0, number(0), number(0)) == CVM_MATH);
        CHECK(execute(f, fast, 1, 0, 0, number(0), number(0)) == CVM_BUILTIN);
        CHECK(execute(f, fast, 1, 1, 2, pointer(2), number(1)) == CVM_BUILTIN);
        CHECK(execute(f, fast, 1, 1, 2, number(0), pointer(2)) == CVM_BUILTIN);
    }
    /* Replace one RC write with the in-range input a, preserving length
     * and AP. The last mutant replaces the final equation with a = a. */
    mutant(f, 0, 0x480380007ffb7ffcUL, 1, 2, number(1), minus_one, CVM_BUILTIN);
    mutant(f, 4, 0x480380017ffb7ffcUL, 5, 3, number(0), number(5), CVM_BUILTIN);
    mutant(f, 5, 0x480380027ffb7ffcUL, 1, 2, half, number(0), CVM_BUILTIN);
    mutant(f, 7, 0x400b7ffc7fff7ffcUL, 3, 2, number(0), number(0), CVM_ASSERT);
    puts("Hints: 61440 injected pairs per engine, honest calls, boundaries and four mutants passed");
}

static void bench(Fixture *f)
{
    CvmWord a, b, i;
    clock_t start;
    a = 1;
    start = clock();
    for (i = 0; i < 250000; ++i) {
        a = 6364136223846793005UL * a + 1;
        b = (a * 1442695040888963407UL + 1) >> (i & 1 ? 32 : 0);
        b |= 1UL;
        CHECK(!execute(f, 1, 0, a, b, number(a/b), number(a%b)));
    }
    printf("%.2f ns/call\n", 1e9 * (clock()-start) / CLOCKS_PER_SEC / i);
}

int main(int argc, char **argv)
{
    Fixture f;
    setup(&f, N, 0);
    if (argc == 2 && !strcmp(argv[1], "--bench")) bench(&f);
    else {
        CHECK(argc == 1);
        check(&f);
    }
    release(&f);
    return 0;
}
