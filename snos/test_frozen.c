/* A byte comparison misses a store that rewrites the same value. Make
 * the entire assignment read-only during replay, as required by the PIE
 * encoder when it walks the same segments on a separate thread. */
#define _DEFAULT_SOURCE 1
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "../src/internal.h"

typedef struct {
    Segment seg[4];
    CvmValue image[3], stack[6], input[24], digest[8];
} Frozen;

enum { VALID, CONFLICT, MISSING, SHORT, STACK_HOLE };

static void replay(int final, int builtin, int fault) {
    /* Digest from state [fp+1], message [fp+2] and counter [fp]
     * to the pointer at [ap], then a regular immediate assertion. */
    const Felt code[] = {
        {{final ? 0x080b800280018000UL : 0x880b800280018000UL, final, 0, 0}},
        {{0x480680017fff8000UL, 0, 0, 0}}, {{17, 0, 0, 0}}
    };
    const size_t caps[] = {3, 6, 24, 8};
    const CvmRegs start = {{0, 0}, 4, 1};
    CvmProgram *p = cvm_program(code, 3);
    Cvm *v = cvm_new(p, caps, 4, CVM_BLAKE | CVM_BLAKE_FINAL);
    assert(v);
    if (builtin) assert(cvm_bind(v, 3, CVM_RANGE128) == CVM_OK);
    CvmValue x = {.kind = CVM_FELT};
    for (size_t i = 0; i < 24; ++i) {
        x.as.f.limb[0] = i+1;
        assert(cvm_write(v, (CvmAddr){2, i}, x) == CVM_OK);
    }
    assert(cvm_write(v, (CvmAddr){1, 0}, x) == CVM_OK);
    assert(cvm_write(v, (CvmAddr){1, 1}, x) == CVM_OK);
    const CvmAddr args[] = {{2, 0}, {2, 8}, {3, 0}};
    for (size_t i = 0; i < 3; ++i) {
        x.kind = CVM_PTR;
        x.as.p = args[i];
        assert(cvm_write(v, (CvmAddr){1, 2+i}, x) == CVM_OK);
    }
    /* First produce the complete assignment with ordinary deduction. */
    cvm_start(v, start);
    size_t done;
    assert(cvm_run(v, 2, NULL, NULL, &done, 0) == CVM_OK && done == 2);
    assert(cvm_size(v, 3) == 8 && cvm_size(v, 1) == 6);

    Frozen *f = mmap(NULL, sizeof *f, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(f != MAP_FAILED);
    Segment *segments = v->segments;
    CvmValue *image = p->image;
    memcpy(f->seg, segments, sizeof f->seg);
    memcpy(f->image, image, sizeof f->image);
    memcpy(f->stack, segments[1].data, sizeof f->stack);
    memcpy(f->input, segments[2].data, sizeof f->input);
    memcpy(f->digest, segments[3].data, sizeof f->digest);
    f->seg[1].data = f->stack;
    f->seg[2].data = f->input;
    f->seg[3].data = f->digest;
    if (fault == CONFLICT) f->digest[7].as.f.limb[0] ^= 1;
    if (fault == MISSING) f->digest[3].kind = CVM_EMPTY;
    if (fault == SHORT) f->seg[3].used = 7;
    if (fault == STACK_HOLE) f->stack[5].kind = CVM_EMPTY;
    assert(mprotect(f, sizeof *f, PROT_READ) == 0);
    v->segments = f->seg;
    p->image = f->image;
    cvm_assigned_only(v, 1);
    for (int fast = 0; fast <= 1; ++fast) {
        CvmRegs trace[2];
        CvmAddr stop = {0, 3};
        cvm_start(v, start);
        CvmError err = cvm_run(v, 2, &stop, fast ? NULL : trace, &done, fast);
        assert(err == (fault == VALID ? CVM_OK : fault == CONFLICT ? CVM_CONFLICT : CVM_MISSING));
        assert(done == (fault == VALID ? 2U : fault == STACK_HOLE ? 1U : 0U));
        CvmRegs end = cvm_regs(v);
        assert(!end.pc.seg && end.pc.off == (done == 2 ? 3 : done));
        assert(end.ap == start.ap + done && end.fp == start.fp);
        if (builtin && fault == VALID) {
            assert(cvm_validate(v, 3, &stop) == CVM_OK);
            assert(stop.seg == 3 && stop.off == 8);
        }
    }
    v->segments = segments;
    p->image = image;
    assert(munmap(f, sizeof *f) == 0);
    cvm_free(v);
    cvm_program_free(p);
}

int main(void) {
    for (int final = 0; final <= 1; ++final)
        for (int builtin = 0; builtin <= 1; ++builtin)
            for (int fault = VALID; fault <= STACK_HOLE; ++fault)
                replay(final, builtin, fault);
    puts("read-only assigned BLAKE and BLAKE_FINAL replay passed");
    return 0;
}
