/* Check the linker's allocation counters with positive controls. */
#include <assert.h>
#include <stdio.h>
#include "hints.h"

size_t cvm_heap_calls(void);

int main(void)
{
    static const Felt code[] = {
        {{0x482480017fff8000UL,0,0,0}}, {{1,0,0,0}},
        {{0x010780017fff7fffUL,0,0,0}},
        {{0xffffffffffffffffUL,0xffffffffffffffffUL,0xffffffffffffffffUL,
          0x800000000000010UL}}
    };
    const size_t caps[] = {4,1024};
    CvmRegs start = {{0,0},1,1}, trace[1024];
    CvmValue x = {CVM_FELT,{{{3,0,0,0}}}};
    CvmValue got;
    CvmAddr at = {1,0};
    CvmHost host = {2,NULL,NULL};
    CvmProgram *p;
    CvmHints *h;
    Cvm *v;
    size_t i, old, n;
    old = cvm_heap_calls();
    p = cvm_program(code,4);
    v = cvm_new(p,caps,2,0);
    h = cvm_hints(p,NULL,0);
    assert(v && h && cvm_heap_calls() > old);
    old = cvm_heap_calls();
    for (i = 0; i < 256; ++i) {
        cvm_reset(v);
        cvm_start(v,start);
        assert(!cvm_write(v,at,x));
        if (i & 1)
            assert(!cvm_run_hinted(v,h,&host,1024,NULL,i&2 ? trace : NULL,&n,i&4));
        else
            assert(!cvm_run(v,1024,NULL,i&2 ? trace : NULL,&n,i&4));
        assert(n == 1024 && cvm_regs(v).ap == 513);
        at.off = 512;
        got = cvm_read(v,at);
        assert(got.kind == CVM_FELT && got.as.f.limb[0] == 515);
        at.off = 0;
    }
    assert(cvm_heap_calls() == old);
    cvm_hints_free(h);
    cvm_free(v);
    cvm_program_free(p);
    assert(cvm_heap_calls() > old);
    puts("262144 steps with reset, hints and trace modes, zero linked C heap calls");
    return 0;
}
