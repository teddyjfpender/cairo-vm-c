#include <string.h>
#include "internal.h"
#include "proof.h"

/* Count a contiguous interval once, including overlaps with other operands. */
static size_t mark(unsigned char *seen, size_t count)
{
    size_t fresh = 0, i;
    if (count == 1) {
        fresh = !*seen;
        *seen = 1;
        return fresh;
    }
    for (i = 0; i < count; ++i) {
        fresh += !seen[i];
        seen[i] = 1;
    }
    return fresh;
}

/* Program words are marked at initialization. All other accesses in
 * this profile are CPU operands. Reconstruct those addresses from each
 * pre-step row and write-once memory, including indirect operands.
 * No unobserved initialized stack cell is counted as an access. */
#ifdef __GNUC__
__attribute__((hot,noinline))   /* it reads every row, its only caller is cold */
#endif
static CvmError usage(const Cvm *v, const CvmRegs *trace, size_t rows,
                      unsigned char *seen, size_t bytes, CvmProof *q, int fast)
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
        offsets[0] = d->dst + 32768;
        offsets[1] = d->op0 + 32768;
        offsets[2] = d->op1 + 32768;
        for (j = 0; j < 3; ++j) {
            if (offsets[j] < q->rc_min) q->rc_min = offsets[j];
            if (offsets[j] > q->rc_max) q->rc_max = offsets[j];
        }
        /* Only the successful, hint-free trace from to_end enters here.
         * A direct APPEND plan proves a supported instruction, AP++ and
         * fall-through. Its argument counts identical words and immediate
         * data. The three raw offsets therefore have the same range in
         * every row. An AP source walks with AP, an FP source stays put.
         * Leave the reference path independent of this reconstruction. */
        if (fast && plan->kind == CVM_APPEND && trace[i].fp <= ULONG_MAX/2) {
            size_t n, ap, fp, a, b, na, nb;
            n = plan->argument;
            if (n > rows-i) n = rows-i;
            ap = trace[i].ap;
            fp = trace[i].fp;
            if (ap >= stack || n > stack-ap) return CVM_ADDRESS;
            a = (d->op0_fp ? fp : ap)+(size_t)d->op0;
            na = d->op0_fp ? 1 : n;
            if (a >= stack || na > stack-a) return CVM_ADDRESS;
            touched[1] += mark(seen+ap,n);
            touched[1] += mark(seen+a,na);
            if (d->source != 1) {
                b = (d->source == 2 ? fp : ap)+(size_t)d->op1;
                nb = d->source == 2 ? 1 : n;
                if (b >= stack || nb > stack-b) return CVM_ADDRESS;
                touched[1] += mark(seen+b,nb);
            }
            i += n-1;
            continue;
        }
        if (!plan->valid || d->ext || !cvm_supported(d)) return CVM_INSTRUCTION;
        TRY(cvm_operands_at(v,trace+i,d,at));
        for (j = 0; j < 3; ++j) {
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

/* What both paths need from the caller. */
static CvmError ready(const Cvm *v, const CvmConfig *cfg)
{
    return !cfg->layout || !cfg->proof || cfg->allow_missing || v->assigned_only ?
        CVM_OPERAND : CVM_OK;
}

/* Run to the first arrival at __end__ and check how the program left. Then
 * execute the end loop once. n is the number of rows before that step. With
 * complete, missing builtin outputs are written. */
CVM_COLD
static CvmError to_end(Cvm *v, const CvmConfig *cfg, size_t limit, CvmRegs *trace,
                       int fast, int complete, CvmRunner *q, size_t *n, size_t *base)
{
    CvmRegs last;
    const CvmValue *code;
    TRY(cvm_prepare_runner(q,cfg));
    if (v->count != q->segments || cfg->entry >= v->program->count ||
        cfg->finish >= v->program->count ||
        v->program->count-cfg->finish < 2) return CVM_ADDRESS;
    code = v->program->image+cfg->finish;
    if (!FITS_WORD(code[0].as.f) || code[0].as.f.limb[0] != 0x010780017fff7fffUL ||
        !FITS_WORD(code[1].as.f) || code[1].as.f.limb[0]) return CVM_INSTRUCTION;
    TRY(cvm_initialize(v,q));
    TRY(cvm_run(v,limit,&q->target,trace,n,fast));
    if (*n == limit || !SAME(v->r.pc,q->target)) return CVM_LIMIT;
    TRY(complete ? cvm_finish_complete(v,q,base) : cvm_finish(v,q,base));

    /* A canonical end loop reads [fp-1] and jumps by zero. Execute
     * it once through the reference decoder. Every further iteration
     * reads the same immutable cells and leaves those registers fixed. */
    last = v->r;
    TRY(cvm_step(v));
    if (!SAME(v->r.pc,last.pc) || v->r.fp != last.fp || v->r.ap != last.ap)
        return CVM_ASSERT;
    trace[*n] = last;
    return CVM_OK;
}

CVM_COLD
CvmError cvm_proof_run(Cvm *v, const CvmConfig *cfg, size_t limit,
                       CvmRegs *trace, unsigned char *seen, size_t bytes,
                       CvmProof *out, int fast)
{
    CvmRunner runner;
    CvmProof q;
    size_t i, n;
    int small;
    if (!v || !out || !cfg || !trace) return CVM_OPERAND;
    TRY(ready(v,cfg));
    if (!limit || limit > 0x1fffffffUL) return CVM_LIMIT;
    small = !strcmp(cfg->layout,"small");
    if ((!small && strcmp(cfg->layout,"plain")) || cfg->count > 1 ||
        (cfg->count && (!cfg->declared || cfg->declared[0] != CVM_OUTPUT)))
        return CVM_BUILTIN;
    memset(&q,0,sizeof q);
    TRY(to_end(v,cfg,limit,trace,fast,0,&runner,&n,&q.return_base));
    for (i = 0; i < v->count; ++i) {
        q.sizes[i] = cvm_size(v,(long)i);
        if (i >= 2+cfg->count && q.sizes[i]) return CVM_BUILTIN;
    }
    TRY(usage(v,trace,n+1,seen,bytes,&q,fast));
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
    for (i = n+1; i < q.steps; ++i) trace[i] = trace[n];
    *out = q;
    return CVM_OK;
}

/* cairo-vm reserves 2^k instances for a builtin that was used, at least 16.
 * Output keeps its size. A segment without a builtin is no instance either. */
static size_t reserved(CvmBuiltin kind, size_t used)
{
    size_t width, n;
    if (!used || kind == CVM_NONE || kind == CVM_OUTPUT) return used;
    width = cvm_builtin_width(kind);
    for (n = 16; n < used/width; n *= 2) ;
    return n*width;
}

CVM_COLD
CvmError cvm_proof_unpadded(Cvm *v, const CvmConfig *cfg, size_t limit,
                            CvmRegs *trace, CvmUnpadded *out, int fast)
{
    CvmRunner runner;
    CvmUnpadded q;
    CvmError e;
    size_t i, n;
    int strict;
    if (!out) return CVM_OPERAND;
    memset(out,0,sizeof *out);
    if (!v || !cfg || !trace) return CVM_OPERAND;
    TRY(ready(v,cfg));
    if (!limit) return CVM_LIMIT;
    if (!cfg->modular || (strcmp(cfg->layout,"all_cairo_stwo") &&
                          strcmp(cfg->layout,"stwo_no_ecop"))) return CVM_BUILTIN;
    memset(&q,0,sizeof q);
    strict = v->strict_v4;
    v->strict_v4 = 1;
    e = to_end(v,cfg,limit,trace,fast,1,&runner,&n,&q.return_base);
    v->strict_v4 = strict;
    if (e) return e;
    q.steps = n+1;
    q.segments = v->count;
    q.start = 2+cfg->count;
    q.return_end = v->r.ap;
    q.output = cvm_size(v,2);
    for (i = 0; i < v->count; ++i)
        q.sizes[i] = reserved(v->segments[i].builtin,cvm_size(v,(long)i));
    *out = q;
    return CVM_OK;
}

static CvmAddr *cells_of(CvmAddr *to, long seg, size_t from, size_t end)
{
    for (; from < end; ++from, ++to) {
        to->seg = seg;
        to->off = from;
    }
    return to;
}

CVM_COLD
CvmError cvm_proof_public(const CvmUnpadded *run, CvmAddr *cells, size_t room,
                          size_t *count)
{
    if (!run || !count || !run->steps || (!cells && room)) return CVM_OPERAND;
    *count = run->sizes[0]+run->start+(run->return_end-run->return_base)+run->output;
    if (!cells) return CVM_OK;
    if (room < *count) return CVM_LIMIT;
    cells = cells_of(cells,0,0,run->sizes[0]);
    cells = cells_of(cells,1,0,run->start);
    cells = cells_of(cells,1,run->return_base,run->return_end);
    (void)cells_of(cells,2,0,run->output);
    return CVM_OK;
}
