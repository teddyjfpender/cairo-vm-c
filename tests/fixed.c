/* Assigned CALL must verify both saved pointers. Returning successfully
 * is impossible if the entry witness is incomplete or contradicts them. */
#include <assert.h>
#include "cvm.h"

int main(void)
{
    static const Felt code[3] = {
        {{0x1104800180018000UL,0,0,0}},
        {{2,0,0,0}},
        {{0x208b7fff7fff7ffeUL,0,0,0}}
    };
    size_t caps[] = {3,4};
    CvmRegs r = {{0,0},2,1}, trace[2], end;
    CvmValue value = {CVM_PTR,{{{0,0,0,0}}}};
    CvmAddr addr = {1,2};
    CvmProgram *p;
    Cvm *v;
    CvmError e;
    size_t i, j, n;
    int fast;
    Felt indirect = {{0x480080007fff8000UL,0,0,0}};
    p = cvm_program(code,3);
    v = cvm_new(p,caps,2,0);
    assert(v);
    for (i = 0; i < 9; ++i) {
        cvm_assigned_only(v,0);
        cvm_reset(v);
        for (j = 0; j < 2; ++j) {
            if (i == j+1) continue;
            value.kind = (i == j+7) ? CVM_FELT : CVM_PTR;
            value.as.f = code[1];
            if (value.kind == CVM_PTR) {
                value.as.p.seg = (long)(1-j)+(i == j+3);
                value.as.p.off = 1+j+(i == j+5);
            }
            addr.off = 2+j;
            assert(!cvm_write(v,addr,value));
        }
        cvm_assigned_only(v,1);
        for (fast = 0; fast <= 1; ++fast) {
            cvm_start(v,r);
            e = cvm_run(v,2,NULL,trace,&n,fast);
            end = cvm_regs(v);
            if (!i) {
                assert(e == CVM_OK && n == 2);
                assert(trace[0].pc.off == 0 && trace[1].pc.off == 2);
                assert(trace[1].fp == 4 && trace[1].ap == 4);
                assert(end.pc.off == 2 && end.ap == 4 && end.fp == 1);
            } else {
                assert(e == (i < 3 ? CVM_MISSING : CVM_ASSERT) && n == 0);
                assert(end.pc.off == 0 && end.ap == 2 && end.fp == 1);
            }
        }
    }
    cvm_free(v);
    cvm_program_free(p);
    /* Base.step checks the absent dst before the invalid op0 pointer. */
    p = cvm_program(&indirect,1);
    v = cvm_new(p,caps,2,0);
    assert(v);
    value.kind = CVM_FELT;
    value.as.f = code[1];
    addr.off = 1;
    r.fp = 2;
    assert(!cvm_write(v,addr,value));
    cvm_start(v,r);
    assert(cvm_step(v) == CVM_OPERAND);
    cvm_assigned_only(v,1);
    for (fast = 0; fast < 2; ++fast) {
        assert(cvm_run(v,1,NULL,trace,&n,fast) == CVM_MISSING && !n);
        assert(cvm_regs(v).pc.off == 0);
    }
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
