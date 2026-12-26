#include "proof.h"
#include <assert.h>
#include <string.h>

/* Reserve a stack gap, write one cell and end in the canonical loop.
 * Two real instructions need 1,024 rows because 1,025 addresses were
 * never accessed. A power-of-two round-up alone would choose four. */
int main(void)
{
    Felt image[] = {
        {{0x040780017fff7fffUL,0,0,0}}, {{1024,0,0,0}},
        {{0x480680017fff8000UL,0,0,0}}, {{7,0,0,0}},
        {{0x010780017fff7fffUL,0,0,0}}, {{0,0,0,0}}
    };
    CvmConfig cfg = {"plain",NULL,0,1,0,0,0,4};
    CvmProof q;
    CvmProgram *p;
    Cvm *v;
    size_t caps[] = {6,1027};
    unsigned char seen[1027];
    CvmRegs trace[1024];
    size_t i;
    int fast;
    p = cvm_program(image,6);
    assert(p);
    v = cvm_new(p,caps,2,0);
    assert(v);
    for (fast = 0; fast < 2; ++fast) {
        assert(cvm_proof_run(v,&cfg,1023,trace,seen,sizeof seen,&q,fast) == CVM_LIMIT);
        assert(cvm_proof_run(v,&cfg,1024,trace,seen,1026,&q,fast) == CVM_LIMIT);
        assert(!cvm_proof_run(v,&cfg,1024,trace,seen,sizeof seen,&q,fast));
        assert(q.steps == 1024 && q.padding == 1022 && q.holes == 1025);
        assert(q.return_base == 1027 && q.sizes[0] == 6 && q.sizes[1] == 1027);
        assert(q.rc_min == 32767 && q.rc_max == 32769);
        assert(seen[1] && seen[1026] && !seen[0] && !seen[1025]);
        assert(trace[0].pc.off == 0 && trace[1].pc.off == 2);
        for (i = 2; i < 1024; ++i) {
            assert(!trace[i].pc.seg && trace[i].pc.off == 4);
            assert(trace[i].ap == 1027 && trace[i].fp == 2);
        }
    }
    cfg.proof = 0;
    assert(cvm_proof_run(v,&cfg,1024,trace,seen,sizeof seen,&q,1) == CVM_OPERAND);
    cfg.proof = 1;
    cfg.finish = 2;
    assert(cvm_proof_run(v,&cfg,1024,trace,seen,sizeof seen,&q,1) == CVM_INSTRUCTION);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
