#include <assert.h>
#include <string.h>
#include "runner.h"

static CvmError collect(void *ctx, CvmWord key, const Felt *value)
{
    CvmWord *output;
    output = ctx;
    assert(key < 32);
    assert(!value->limb[1] && !value->limb[2] && !value->limb[3]);
    output[key] = value->limb[0];
    return CVM_OK;
}

static void run_entry(int fast)
{
    Felt code[] = {{{0x480a7ffd7fff8000UL,0,0,0}}, {{0x208b7fff7fff7ffeUL,0,0,0}}};
    static const CvmBuiltin names[] = {CVM_OUTPUT};
    CvmConfig cfg = {"small",names,1,0,0,0,0,0};
    CvmValue x = {CVM_FELT, {{{7,0,0,0}}}};
    CvmProgram *program;
    Cvm *v;
    CvmRunner q;
    CvmRegs trace[2];
    CvmAbsolute row;
    CvmRange r[5];
    size_t caps[] = {3,10,10,0,0};
    size_t sizes[] = {2,6,3,0,0};
    CvmWord memory[32] = {0}, key;
    CvmAddr a = {2,0};
    size_t n, base;
    program = cvm_program(code,2);
    assert(program && !cvm_prepare_runner(&q,&cfg));
    assert(q.segments == 5 && q.active == 1 && q.initial.fp == 3);
    v = cvm_new(program,caps,5,0);
    assert(v && !cvm_initialize(v,&q));
    assert(cvm_finish(v,&q,&base) == CVM_ASSERT);
    assert(!cvm_run(v,2,&q.target,trace,&n,fast) && n == 2);
    assert(!cvm_finish(v,&q,&base) && base == 3);
    assert(!cvm_ranges(v,NULL,r,5));
    assert(r[0].base == 1 && r[1].base == 3 && r[2].base == 7 && !r[2].width);
    assert(!cvm_relocate_pointer(r,5,a,&key) && key == 7);
    assert(cvm_relocate_cell(r,5,a,&key) == CVM_ADDRESS);
    assert(!cvm_relocate_regs(r,5,trace[0],&row) && row.pc == 1 && row.ap == 6 && row.fp == 6);
    assert(!cvm_relocate_memory(v,r,5,collect,memory));
    assert(memory[1] == code[0].limb[0] && memory[2] == code[1].limb[0]);
    assert(memory[3] == 7 && memory[4] == 7 && memory[5] == 7 && memory[6] == 7);
    assert(!cvm_ranges(v,sizes,r,5) && r[4].base == 12);
    assert(!cvm_relocate_memory(v,r,5,collect,memory));
    assert(memory[3] == 9 && memory[4] == 12 && memory[5] == 12 && memory[6] == 9);
    assert(!cvm_write(v,a,x));
    assert(cvm_finish(v,&q,&base) == CVM_BUILTIN);
    assert(!cvm_initialize(v,&q) && !cvm_size(v,2));
    assert(!cvm_run(v,2,&q.target,NULL,&n,fast) && !cvm_finish(v,&q,&base));
    a.seg = 0;
    a.off = 2;
    assert(!cvm_write(v,a,x) && cvm_finish(v,&q,&base) == CVM_ASSERT);
    assert(cvm_ranges(v,sizes,r,5) == CVM_ADDRESS);
    sizes[0] = ULONG_MAX;
    assert(cvm_ranges(v,sizes,r,5) == CVM_ADDRESS);
    a.seg = -1;
    assert(cvm_relocate_pointer(r,5,a,&key) == CVM_ADDRESS);
    a.seg = 1;
    a.off = ULONG_MAX;
    assert(cvm_relocate_pointer(r,5,a,&key) == CVM_ADDRESS);
    cvm_free(v);
    cvm_program_free(program);
}

int main(void)
{
    const char *layouts[] = {"plain","small","dex","recursive","starknet",
        "starknet_with_keccak","recursive_large_output","recursive_with_poseidon",
        "all_solidity","all_cairo","all_cairo_stwo","stwo_no_ecop","perpetual","dex_with_bitwise"};
    const size_t widths[] = {0,4,4,4,7,8,5,5,6,11,9,8,4,5};
    CvmBuiltin decl[] = {CVM_RANGE128,CVM_PEDERSEN};
    CvmConfig cfg = {"plain",NULL,0,1,1,0,0,0};
    CvmRunner q;
    CvmProgram *p;
    Cvm *v;
    CvmValue x;
    CvmAddr a;
    Felt code = {{0,0,0,0}};
    size_t caps[16], i, j, base;
    run_entry(0);
    run_entry(1);
    for (i = 0; i < 16; ++i) caps[i] = 16;
    p = cvm_program(&code,1);
    assert(p);
    for (i = 0; i < sizeof widths/sizeof *widths; ++i) {
        cfg.layout = layouts[i];
        assert(!cvm_prepare_runner(&q,&cfg));
        assert(q.active == widths[i] && q.initial.ap == 2 && q.initial.fp == 2);
        assert(q.segments == 2+widths[i]+(i >= 9 && i <= 11));
        v = cvm_new(p,caps,q.segments,0);
        assert(v && !cvm_initialize(v,&q));
        assert(!cvm_finish(v,&q,&base) && base == 2);
        if (q.zero) {
            a.seg = (long)q.zero;
            for (j = 0; j < 4; ++j) {
                a.off = j;
                x = cvm_read(v,a);
                assert(x.kind == CVM_FELT && !x.as.f.limb[0]);
            }
        }
        cvm_free(v);
    }
    cfg.layout = "unknown";
    assert(cvm_prepare_runner(&q,&cfg) == CVM_BUILTIN);
    cfg.layout = "all_cairo";
    cfg.count = 2;
    cfg.declared = decl;
    assert(cvm_prepare_runner(&q,&cfg) == CVM_BUILTIN);
    decl[0] = CVM_PEDERSEN;
    assert(cvm_prepare_runner(&q,&cfg) == CVM_BUILTIN);
    cfg.count = 1;
    cfg.layout = "plain";
    assert(cvm_prepare_runner(&q,&cfg) == CVM_BUILTIN);
    cfg.allow_missing = 1;
    assert(!cvm_prepare_runner(&q,&cfg) && !q.active && !q.bindings[0]);
    v = cvm_new(p,caps,q.segments,0);
    assert(v && !cvm_initialize(v,&q));
    a.seg = 1;
    a.off = 2;
    assert(cvm_read(v,a).kind == CVM_FELT);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
