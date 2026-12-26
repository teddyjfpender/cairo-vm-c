#include <string.h>
#include "internal.h"
#include "proof.h"

/* Program words are marked at initialization. All other accesses in
 * this profile are CPU operands. Reconstruct those addresses from each
 * pre-step row and write-once memory, including indirect operands.
 * No unobserved initialized stack cell is counted as an access. */
static CvmError usage(const Cvm *v, const CvmRegs *trace, size_t rows,
                      unsigned char *seen, size_t bytes, CvmProof *q)
{
    size_t stack, output, i, j, k, touched[3];
    CvmAddr at[3];
    const Plan *plan;
    const CvmInsn *d;
    unsigned offsets[3];

    stack = cvm_size(v,1);
    output = cvm_size(v,2);
    if (!seen || bytes < stack || bytes-stack < output) return CVM_LIMIT;
    memset(seen,0,stack+output);
    touched[1] = touched[2] = 0;
    q->rc_min = 65535;
    q->rc_max = 0;
    for (i = 0; i < rows; ++i) {
        if (trace[i].pc.seg || trace[i].pc.off >= v->program->count)
            return CVM_ADDRESS;
        plan = v->program->plan+trace[i].pc.off;
        d = &plan->insn;
        if (!plan->valid || d->ext || !cvm_supported(d)) return CVM_INSTRUCTION;
        offsets[0] = d->dst + 32768;
        offsets[1] = d->op0 + 32768;
        offsets[2] = d->op1 + 32768;
        TRY(cvm_operands_at(v,trace+i,d,at));
        for (j = 0; j < 3; ++j) {
            if (offsets[j] < q->rc_min) q->rc_min = offsets[j];
            if (offsets[j] > q->rc_max) q->rc_max = offsets[j];
            if (!at[j].seg) continue;
            if ((unsigned long)at[j].seg > 2 ||
                at[j].off >= cvm_size(v,at[j].seg)) return CVM_ADDRESS;
            k = at[j].off + (at[j].seg == 2 ? stack : 0);
            if (!seen[k]) {
                ++touched[at[j].seg];
                seen[k] = 1;
            }
        }
    }
    q->holes = touched[1] ? stack-touched[1] : 0;
    if (touched[2]) q->holes += output-touched[2];
    return CVM_OK;
}

/* In both layouts 3 of 16 range-check units and 4 of 8 memory units
 * go to the CPU. Public memory takes 2 more. Small reserves three
 * cells per 8 steps for Pedersen, one per 8 for range checks, and
 * two per 512 for ECDSA. Only output may have used cells here. */
static int enough(const CvmProof *q, size_t steps, int small)
{
    size_t available;
    if (13*steps < q->rc_max-q->rc_min) return 0;
    available = 2*steps;
    if (small) {
        if (steps < 512) return 0;
        available -= 4*(steps/8) + 2*(steps/512);
    }
    return q->holes <= available;
}

CvmError cvm_proof_run(Cvm *v, const CvmConfig *cfg, size_t limit,
                       CvmRegs *trace, unsigned char *seen, size_t bytes,
                       CvmProof *out, int fast)
{
    CvmRunner runner;
    CvmProof q;
    CvmRegs last;
    const CvmValue *code;
    size_t i, n;
    int small;
    if (!v || !out || !cfg || !cfg->layout || !trace || !cfg->proof ||
        cfg->allow_missing || v->assigned_only) return CVM_OPERAND;
    if (!limit || limit > 0x1fffffffUL) return CVM_LIMIT;
    small = !strcmp(cfg->layout,"small");
    if ((!small && strcmp(cfg->layout,"plain")) || cfg->count > 1 ||
        (cfg->count && (!cfg->declared || cfg->declared[0] != CVM_OUTPUT)))
        return CVM_BUILTIN;
    TRY(cvm_prepare_runner(&runner,cfg));
    if (v->count != runner.segments || cfg->entry >= v->program->count ||
        cfg->finish >= v->program->count ||
        v->program->count-cfg->finish < 2) return CVM_ADDRESS;
    code = v->program->image+cfg->finish;
    if (!FITS_WORD(code[0].as.f) || code[0].as.f.limb[0] != 0x010780017fff7fffUL ||
        !FITS_WORD(code[1].as.f) || code[1].as.f.limb[0]) return CVM_INSTRUCTION;
    memset(&q,0,sizeof q);
    TRY(cvm_initialize(v,&runner));
    TRY(cvm_run(v,limit,&runner.target,trace,&n,fast));
    if (n == limit || !SAME(v->r.pc,runner.target)) return CVM_LIMIT;
    TRY(cvm_finish(v,&runner,&q.return_base));
    for (i = 0; i < v->count; ++i) {
        q.sizes[i] = cvm_size(v,(long)i);
        if (i >= 2+cfg->count && q.sizes[i]) return CVM_BUILTIN;
    }

    /* A canonical end loop reads [fp-1] and jumps by zero. Execute
     * it once through the reference decoder. Every further iteration
     * reads the same immutable cells and leaves those registers fixed. */
    last = v->r;
    TRY(cvm_step(v));
    if (!SAME(v->r.pc,last.pc) || v->r.fp != last.fp || v->r.ap != last.ap)
        return CVM_ASSERT;
    trace[n] = last;
    TRY(usage(v,trace,n+1,seen,bytes,&q));
    q.steps = 1;
    while (q.steps <= n || !enough(&q,q.steps,small)) {
        if (q.steps > limit/2) return CVM_LIMIT;
        q.steps *= 2;
    }
    q.padding = q.steps-n;
    if (small) {
        q.sizes[3] = 3*(q.steps/8);
        q.sizes[4] = q.steps/8;
        q.sizes[5] = 2*(q.steps/512);
    }
    for (i = n+1; i < q.steps; ++i) trace[i] = last;
    *out = q;
    return CVM_OK;
}
