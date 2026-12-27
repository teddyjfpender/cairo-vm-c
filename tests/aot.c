#include <assert.h>
#include "aot.h"
#include "hints.h"
#include "internal.h"

extern const CvmModule cvm_pair_module;
CvmError cvm_pair(Cvm *v, size_t budget, const CvmAddr *stop,
                  CvmRegs *trace, size_t *done);

extern const CvmModule cvm_block_module;

static void straight_line(void)
{
    const size_t caps[3] = {6,5,2};
    const size_t offsets[5] = {0,2,4,5,6};
    CvmValue x = { CVM_FELT, {{{9,0,0,0}}} };
    CvmRegs r = {{0,0},1,1}, trace[4];
    CvmAddr a = {1,0}, stop = {0,0};
    CvmHint row = {0};
    CvmHost host = {2,NULL,NULL};
    CvmHints *h;
    CvmProgram *p;
    Cvm *v;
    size_t i, n;
    p = cvm_program(cvm_block_module.image,cvm_block_module.count);
    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_attach(v,&cvm_block_module));
    for (i = 0; i <= 4; ++i) {
        cvm_reset(v);
        cvm_start(v,r);
        assert(!cvm_write(v,a,x));
        stop.off = offsets[i];
        assert(!cvm_run(v,4,&stop,NULL,&n,1) && n == i);
        assert(cvm_regs(v).ap == i+1 && cvm_regs(v).pc.off == stop.off);
        cvm_reset(v);
        cvm_start(v,r);
        assert(!cvm_write(v,a,x));
        assert(!cvm_run(v,i,NULL,NULL,&n,1) && n == i);
        assert(cvm_regs(v).pc.off == stop.off);
        if (i == 4) continue;
        row.pc = stop.off;
        row.kind = CVM_DICT_NEXT;  /* fails: there is no dictionary */
        h = cvm_hints(p,&row,1);
        cvm_reset(v);
        cvm_start(v,r);
        assert(!cvm_write(v,a,x));
        assert(cvm_run_hinted(v,h,&host,4,NULL,NULL,&n,1) == CVM_HINT);
        assert(n == i && cvm_regs(v).pc.off == stop.off);
        cvm_hints_free(h);
    }
    cvm_reset(v);
    cvm_start(v,r);
    assert(!cvm_write(v,a,x));
    assert(cvm_block_module.dispatch(v,4,NULL,NULL) == 4);
    a.off = 4;
    x = cvm_read(v,a);
    assert(x.kind == CVM_FELT && x.as.f.limb[0] == 24);
    cvm_reset(v);
    cvm_start(v,r);
    a.off = 0;
    assert(!cvm_write(v,a,x));
    assert(!cvm_run(v,4,NULL,trace,&n,1) && n == 4);
    for (i = 0; i < n; ++i)
        assert(trace[i].pc.off == offsets[i] && trace[i].ap == i+1);
    /* An unexpected third result must stop after the two good appends. */
    cvm_reset(v);
    cvm_start(v,r);
    assert(!cvm_write(v,a,x));
    a.off = 3;
    assert(!cvm_write(v,a,x));
    assert(cvm_run(v,4,NULL,NULL,&n,1) == CVM_ASSERT);
    assert(n == 2 && cvm_regs(v).pc.off == 4);
    cvm_free(v);
    cvm_program_free(p);
}

int main(void)
{
    const size_t caps[3] = {4,10,2};
    Felt code[4] = {{{0x480680017fff8000UL,0,0,0}}, {{3,0,0,0}},
                    {{0x480680017fff8000UL,0,0,0}}, {{3,0,0,0}}};
    CvmValue x = { CVM_FELT, {{{9,0,0,0}}} };
    CvmRegs regs = {{0,0},1,1}, trace[2];
    CvmAddr a = {1,0}, stop = {0,2};
    CvmHint row = {0};
    CvmHost host = {2,NULL,NULL};
    CvmHints *h;
    CvmProgram *p;
    Cvm *v;
    size_t n;
    straight_line();
    p = cvm_program(code,4);
    assert(p);
    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_write(v,a,x));
    cvm_start(v,regs);
    assert(!cvm_pair(v,2,&stop,trace,&n) && n == 1 && trace[0].ap == 1);
    assert(cvm_regs(v).pc.off == 2 && cvm_regs(v).ap == 2);
    assert(!cvm_pair(v,1,NULL,NULL,&n) && n == 1 && cvm_regs(v).ap == 3);
    cvm_reset(v);
    assert(!cvm_write(v,a,x) && !cvm_attach(v,&cvm_pair_module));
    cvm_start(v,regs);
    row.pc = 2;
    row.kind = CVM_DICT_NEXT;  /* fails: there is no dictionary */
    h = cvm_hints(p,&row,1);
    assert(h);
    assert(cvm_run_hinted(v,h,&host,2,NULL,NULL,&n,1) == CVM_HINT);
    assert(n == 1 && cvm_regs(v).pc.off == 2);
    cvm_hints_free(h);
    cvm_reset(v);
    assert(!cvm_write(v,a,x));
    cvm_start(v,regs);
    assert(!cvm_run(v,2,NULL,NULL,&n,1) && n == 2 && cvm_regs(v).ap == 3);
    assert(!cvm_attach(v,NULL));
    cvm_free(v);
    cvm_program_free(p);
    /* Same byte count, but an altered immediate. Reject before dispatch. */
    code[3].limb[2] = 1;
    p = cvm_program(code,4);
    v = cvm_new(p,caps,3,0);
    assert(v && cvm_pair(v,2,NULL,NULL,&n) == CVM_IDENTITY && !n);
    assert(!cvm_size(v,1));
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
