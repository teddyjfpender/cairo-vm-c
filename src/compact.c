#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "compact.h"
#include "copy_limit.h"
#include "packed.h"
#include "felt_sum.h"

/* The checked CPU only uses the shared read, check and put primitives.
 * Keep its Cvm private: class and builtin paths can borrow a CvmValue
 * array directly and must never be handed a compact worker. */
struct CvmCompact {
    Cvm core;
    Felt *pool;
};

void cvm_compact_free(CvmCompact *m)
{
    if (!m) return;
    free(m->pool);
    free(m->core.packed);
    free(m->core.segments);
    free(m);
}

CvmCompact *cvm_compact_new(const CvmProgram *p, const size_t *caps, size_t n)
{
    CvmCompact *m;
    Cvm *v;
    size_t i, total, cap;
    if (!p || !caps || n < 2 || n > (size_t)-1 / sizeof(Segment) ||
        caps[0] < p->count) return NULL;
    total = 0;
    for (i = 0; i < n; ++i) {
        cap = caps[i] - (i ? 0 : p->count);
        if (cap > (size_t)-1 / sizeof(Felt) - total) return NULL;
        total += cap;
    }
    m = calloc(1,sizeof *m);
    if (!m) return NULL;
    v = &m->core;
    v->program = p;
    v->count = n;
    v->segments = calloc(n,sizeof *v->segments);
    v->packed = calloc(n,sizeof *v->packed);
    if (total) m->pool = calloc(total,sizeof *m->pool);
    if (!v->segments || !v->packed || (total && !m->pool)) {
        cvm_compact_free(m);
        return NULL;
    }
    v->segments[0].used = p->count;
    total = 0;
    for (i = 0; i < n; ++i) {
        v->segments[i].cap = caps[i];
        cap = caps[i] - v->segments[i].used;
        if (cap) v->packed[i] = m->pool+total;
        total += cap;
    }
    return m;
}

void cvm_compact_reset(CvmCompact *m)
{
    Cvm *v = &m->core;
    size_t i, start;
    memset(&v->r,0,sizeof v->r);
    for (i = 0; i < v->count; ++i) {
        start = i ? 0 : v->program->count;
        if (v->segments[i].used > start)
            memset(v->packed[i],0,(v->segments[i].used-start)*sizeof(Felt));
        v->segments[i].used = start;
    }
}

CvmRegs cvm_compact_regs(const CvmCompact *m) { return m->core.r; }
void cvm_compact_start(CvmCompact *m, CvmRegs r) { m->core.r = r; }
void cvm_compact_require_v4(CvmCompact *m, int on) { m->core.strict_v4 = on != 0; }
void cvm_compact_assigned_only(CvmCompact *m, int on) { m->core.assigned_only = on != 0; }
size_t cvm_compact_size(const CvmCompact *m, long seg) { return cvm_size(&m->core,seg); }

CvmValue cvm_compact_read(const CvmCompact *m, CvmAddr a)
{
    const Cvm *v = &m->core;
    static const CvmValue empty = {0, {{{0,0,0,0}}}};
    if ((size_t)a.seg >= v->count || a.off >= v->segments[a.seg].used) return empty;
    if (!a.seg) {
        if (a.off < v->program->count) return v->program->image[a.off];
        a.off -= v->program->count;
    }
    return packed_value(v->packed[a.seg]+a.off);
}

CvmError cvm_compact_write(CvmCompact *m, CvmAddr a, CvmValue x)
{
    TRY(cvm_check(&m->core,a,&x));
    cvm_put(&m->core,a,x);
    return CVM_OK;
}

CvmError cvm_compact_step(CvmCompact *m) { return cvm_step(&m->core); }

/* A source is a number iff its biased top limb is in [1, ULONG_MAX).
 * Slot contents come exclusively from checked writes or the operations
 * below. Subtracting one makes a hole fail the same comparison. */
static int number(const Felt *x)
{
    return x->limb[3]-1 < ULONG_MAX-1;
}

/* An untagged pair stays in registers across this loop. Keeping the
 * call to the general multiplier out of it prevents spills on GCC. */
CVM_APART
static void pair_sum(Felt *out, size_t n)
{
    Felt a, b, z;
    size_t i;
    a = packed_as_felt(out[-1]);
    b = packed_as_felt(out[-2]);
    for (i = 0; i < n; ++i) {
        cvm_felt_sum(&z,&a,&b);
        out[i] = packed_number(z);
        b = a;
        a = z;
    }
}

/* Copies of an identical arithmetic instruction take both inputs from
 * earlier cells, or the first from [ap-1] and the second from a fixed
 * immediate. Once the first inputs are numbers all outputs are too.
 * The caller checked budget, capacity and stop, so n is positive. */
CVM_APART
static void chain(Felt *out, size_t n, const Felt *imm, int op)
{
    Felt a, b;
    size_t i;
    if (op == 2) {
        /* The last two results are still inputs. Leave them in field
         * form until the multiplier has read them for the last time.
         * This helper cannot fail or invoke an observer. */
        const Felt *x, *y;
        a = packed_as_felt(out[-1]);
        b = imm ? *imm : packed_as_felt(out[-2]);
        x = &a;
        y = &b;
        for (i = 0; i < n; ++i) {
            felt_mul(out+i,x,y);
            if (i >= 2) ++out[i-2].limb[3];
            if (!imm) y = x;
            x = out+i;
        }
        if (n >= 2) ++out[n-2].limb[3];
        ++out[n-1].limb[3];
        return;
    }
    if (!imm) {
        pair_sum(out,n);
        return;
    }
    a = packed_as_felt(out[-1]);
    b = *imm;
    i = 0;
    if (FITS_WORD(a) && FITS_WORD(b)) {
        /* End the short path before the first carry out of limb zero. */
        while (i < n && a.limb[0] <= ULONG_MAX-b.limb[0]) {
            a.limb[0] += b.limb[0];
            out[i++] = packed_number(a);
        }
    }
    for (; i < n; ++i) {
        cvm_felt_sum(&a,&a,&b);
        out[i] = packed_number(a);
    }
}

/* Only the plan builder's direct, supported [ap] = ...; ap++ forms get
 * here. A hole, a preassigned destination or pointer arithmetic returns
 * the uncommitted instruction to cvm_execute for deduction and errors. */
static size_t append(Cvm *v, size_t budget, size_t halt, CvmRegs *trace)
{
    const CvmProgram *p = v->program;
    Segment *s = v->segments+1;
    Felt *stack = v->packed[1];
    const Plan *plan;
    const CvmInsn *d;
    size_t pc, ap, fp, i, j, n, count, width;
    Felt x, y, z;
    const Felt *imm;
    pc = v->r.pc.off;
    ap = v->r.ap;
    fp = v->r.fp;
    if (ap < s->used || ap >= s->cap || fp > ULONG_MAX/2) return 0;
    if (budget > s->cap-ap) budget = s->cap-ap;
    n = 0;
    do {
        plan = p->plan+pc;
        d = &plan->insn;
        /* AP and FP are in the lower half. A negative overflow wraps
         * above both, and a positive 16-bit offset cannot wrap. */
        i = (d->op0_fp ? fp : ap) + (size_t)d->op0;
        if (i >= ap || !stack[i].limb[3]) break;
        imm = d->source == 1 ? &p->image[pc+1].as.f : NULL;
        width = imm ? 2 : 1;
        if (imm) y = packed_number(*imm);
        else {
            j = (d->source == 2 ? fp : ap) + (size_t)d->op1;
            if (j >= ap || !stack[j].limb[3]) break;
            y = stack[j];
        }
        count = 1;
        if (!d->res) stack[ap] = y;
        else {
            if (!number(stack+i) || !number(&y)) break;
            if (plan->argument >= 3 && !d->op0_fp && d->op0 == -1 &&
                (imm || (d->source == 4 && d->op1 == -2))) {
                count = cvm_copy_limit(pc,halt,plan->argument,budget-n,imm != NULL);
                chain(stack+ap,count,imm,d->res);
            } else {
                x = packed_as_felt(stack[i]);
                y = packed_as_felt(y);
                if (d->res == 1) cvm_felt_sum(&z,&x,&y);
                else felt_mul(&z,&x,&y);
                stack[ap] = packed_number(z);
            }
        }
        if (trace) for (j = 0; j < count; ++j) {
            trace[n+j].pc.seg = 0;
            trace[n+j].pc.off = pc+j*width;
            trace[n+j].ap = ap+j;
            trace[n+j].fp = fp;
        }
        pc += width*count;
        ap += count;
        n += count;
    } while (n < budget && pc < p->count && pc != halt && p->plan[pc].kind == CVM_APPEND);
    if (n) {
        v->r.pc.off = pc;
        v->r.ap = s->used = ap;
    }
    return n;
}

/* Each plan has already checked its instruction form and immediate
 * target. Fall back for preassigned frames and unusual return types. */
static int transfer(Cvm *v, const Plan *q)
{
    Segment *s = v->segments+1;
    Felt *stack = v->packed[1];
    size_t fp = v->r.fp, ap = v->r.ap, i;
    CvmAddr at;
    const Felt *x;
    if (q->kind == CVM_CALL) {
        if (ap < s->used || ap > s->cap || s->cap-ap < 2) return 0;
        at.seg = 1;
        at.off = fp;
        stack[ap] = packed_pointer(at);
        at.seg = 0;
        at.off = v->r.pc.off+2;
        stack[ap+1] = packed_pointer(at);
        v->r.ap = v->r.fp = s->used = ap+2;
        v->r.pc.off = q->argument;
        return 1;
    }
    if (q->kind == CVM_RET) {
        if (fp < 2 || fp > s->used || stack[fp-2].limb[3] != ULONG_MAX ||
            stack[fp-1].limb[3] != ULONG_MAX) return 0;
        v->r.fp = stack[fp-2].limb[1];
        v->r.pc = packed_address(stack+fp-1);
        return 1;
    }
    if (fp-1 >= s->used || !stack[fp-1].limb[3]) return 0;
    if (q->kind == CVM_ADVANCE) {
        if (q->argument > ULONG_MAX-ap) return 0;
        v->r.ap += q->argument;
        v->r.pc.off += 2;
    } else if (q->kind == CVM_BRANCH) {
        if (ap > ULONG_MAX/2) return 0;
        i = (q->insn.dst_fp ? fp : ap) + (size_t)q->insn.dst;
        if (i >= s->used || !stack[i].limb[3]) return 0;
        x = stack+i;
        v->r.pc.off = x->limb[3] == 1 && !(x->limb[0] | x->limb[1] | x->limb[2]) ?
            v->r.pc.off+2 : q->argument;
        v->r.ap += q->insn.ap == 2;
    } else if (q->kind == CVM_JUMP) v->r.pc.off = q->argument;
    else return 0;
    return 1;
}

CvmError cvm_compact_run(CvmCompact *m, size_t budget, const CvmAddr *stop,
                         CvmRegs *trace, size_t *done, int fast)
{
    Cvm *v = &m->core;
    const CvmProgram *p = v->program;
    const Plan *q;
    CvmRegs before;
    CvmError e = CVM_OK;
    size_t n, count, halt;
    if (!fast || v->assigned_only) return cvm_run(v,budget,stop,trace,done,0);
    halt = stop && !stop->seg ? stop->off : (size_t)-1;
    n = 0;
    while (n < budget && (!stop || !SAME(*stop,v->r.pc))) {
        before = v->r;
        if (before.pc.seg || before.pc.off >= p->count) e = cvm_step(v);
        else {
            q = p->plan+before.pc.off;
            if (!q->valid) { e = CVM_INSTRUCTION; break; }
            if (q->kind == CVM_APPEND) {
                count = append(v,budget-n,halt,trace ? trace+n : NULL);
                if (count) {
                    n += count;
                    continue;
                }
                e = cvm_execute(v,&q->insn);
            } else if (!transfer(v,q)) e = cvm_execute(v,&q->insn);
        }
        if (e) break;
        if (trace) trace[n] = before;
        ++n;
    }
    *done = n;
    return e;
}
