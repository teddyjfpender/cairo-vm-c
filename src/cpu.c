#include "internal.h"
#define CVM_LEND
#include "quick.h"

typedef CvmWord Word;
typedef CvmValue Value;
typedef CvmAddr Addr;

static Addr stack(Word offset)
{
    Addr a;
    a.seg = 1;
    a.off = offset;
    return a;
}

static CvmError offset(Addr a, int k, Addr *out)
{
    if (k < 0 ? a.off < (Word)-k : a.off > ULONG_MAX - (Word)k)
        return CVM_ADDRESS;
    *out = a;
    out->off += (Word)k;
    return CVM_OK;
}

/* Address + field offset reduces in the Cairo field before narrowing.
 * In particular pc + (p-1) goes backwards by one when pc is positive. */
static CvmError shift(Addr base, const Value *n, int sub, Addr *out)
{
    Felt t = {{0,0,0,0}};
    if (n->kind != CVM_FELT) return CVM_OPERAND;
    t.limb[0] = base.off;
    if (sub) felt_sub(&t, &t, &n->as.f);
    else felt_add(&t, &t, &n->as.f);
    if (!FITS_WORD(t)) return CVM_ADDRESS;
    out->seg = base.seg;
    out->off = t.limb[0];
    return CVM_OK;
}

static CvmError calculate(int op, const Value *a, const Value *b, Value *r)
{
    Felt x = {{0,0,0,0}}, y = {{0,0,0,0}};
    if (op == 0) { *r = *b; return CVM_OK; }
    if (a->kind == CVM_FELT && b->kind == CVM_FELT) {
        r->kind = CVM_FELT;
        switch (op) {
        case 1: felt_add(&r->as.f, &a->as.f, &b->as.f); break;
        case 2: felt_mul(&r->as.f, &a->as.f, &b->as.f); break;
        case 3: felt_sub(&r->as.f, &a->as.f, &b->as.f); break;
        default:
            if (!felt_div(&r->as.f, &a->as.f, &b->as.f)) return CVM_MISSING;
        }
        return CVM_OK;
    }
    if (op == 4) return CVM_MISSING;
    if (op == 2) return CVM_OPERAND;
    if (a->kind == CVM_PTR && b->kind == CVM_PTR) {
        if (op != 3 || a->as.p.seg != b->as.p.seg) return CVM_OPERAND;
        x.limb[0] = a->as.p.off;
        y.limb[0] = b->as.p.off;
        r->kind = CVM_FELT;
        felt_sub(&r->as.f, &x, &y);
        return CVM_OK;
    }
    r->kind = CVM_PTR;
    if (a->kind == CVM_PTR) return shift(a->as.p, b, op == 3, &r->as.p);
    if (op == 3) return CVM_OPERAND;
    return shift(b->as.p, a, 0, &r->as.p);
}

CvmError cvm_operands_at(const Cvm *v, const CvmRegs *before,
                         const CvmInsn *d, Addr a[3])
{
    CvmRegs r;
    Value op0;
    Addr base;
    r = *before;
    TRY(offset(stack(d->dst_fp ? r.fp : r.ap), d->dst, &a[2]));
    TRY(offset(stack(d->op0_fp ? r.fp : r.ap), d->op0, &a[0]));
    /* Base.readOperands resolves both stack addresses before reading
     * dst and op0, then computes op1. In deduction mode holes are legal. */
    if (v->assigned_only && !d->ext &&
        (!cvm_read(v,a[2]).kind || !cvm_read(v,a[0]).kind)) return CVM_MISSING;
    switch (d->source) {
    case 0:
        op0 = cvm_read(v, a[0]);
        if (!op0.kind) return CVM_MISSING;
        if (op0.kind != CVM_PTR) return CVM_OPERAND;
        base = op0.as.p;
        break;
    case 1:
        if (d->op1 != 1) return CVM_OPERAND;
        base = r.pc;
        break;
    default:
        base = stack(d->source == 2 ? r.fp : r.ap);
    }
    return offset(base, d->op1, &a[1]);
}

static int zero(const Value *x)
{
    return x->kind == CVM_FELT && FITS_WORD(x->as.f) && !x->as.f.limb[0];
}

static CvmError update(CvmRegs *r, const CvmInsn *d, const Value *x,
                       const Value *res)
{
    Addr a;
    int width;
    width = 1 + (d->source == 1);
    if (d->opcode == 1) {
        TRY(offset(r->pc, width, &a));
        if (x[0].kind != CVM_PTR || !SAME(x[0].as.p, a) ||
            x[2].kind != CVM_PTR || x[2].as.p.seg != 1 ||
            x[2].as.p.off != r->fp) return CVM_ASSERT;
        if (r->ap > ULONG_MAX - 2) return CVM_ADDRESS;
        r->fp = r->ap += 2;
    } else if (d->opcode == 2) {
        if (x[2].kind == CVM_PTR) r->fp = x[2].as.p.off;
        else {
            if (!FITS_WORD(x[2].as.f)) return CVM_ADDRESS;
            r->fp = x[2].as.f.limb[0];
        }
    } else if (d->opcode == 4 && !cvm_equal(x+2, res)) return CVM_ASSERT;
    if (d->ap == 2) {
        if (r->ap == ULONG_MAX) return CVM_ADDRESS;
        ++r->ap;
    } else if (d->ap == 1) {
        TRY(shift(stack(r->ap), res, 0, &a));
        r->ap = a.off;
    }
    if (d->pc == 1) {
        if (res->kind != CVM_PTR) return CVM_OPERAND;
        r->pc = res->as.p;
        return CVM_OK;
    }
    if (d->pc == 2) return shift(r->pc, res, 0, &r->pc);
    if (d->pc == 4 && !zero(x+2)) return shift(r->pc, x+1, 0, &r->pc);
    return offset(r->pc, width, &r->pc);
}

static CvmError operation(const CvmInsn *d, int op, const Value *a,
                          const Value *b, Value *out)
{
    if (d->ext != 3) return calculate(op, a, b, out);
    if (op == 4 && (a->kind != CVM_FELT || zero(b) || b->kind != CVM_FELT))
        return CVM_MISSING;
    if (a->kind != CVM_FELT || b->kind != CVM_FELT) return CVM_OPERAND;
    out->kind = CVM_FELT;
    return cvm_qm(&out->as.f, &a->as.f, &b->as.f, op) ? CVM_OK : CVM_OPERAND;
}

/* Resolve in the same order as Execution/Deduction.lean. Inputs are
 * op0, op1, dst. Both inverse paths must satisfy the forward equation. */
static CvmError resolve(CvmRegs r, const CvmInsn *d, Value x[3], Value *res)
{
    CvmError e;
    if (!x[0].kind) {
        if (d->opcode == 1) {
            x[0].kind = CVM_PTR;
            TRY(offset(r.pc, 1 + (d->source == 1), &x[0].as.p));
        } else if (d->opcode == 4 && d->res && x[2].kind && x[1].kind) {
            TRY(operation(d, d->res + 2, x+2, x+1, x));
        } else return CVM_MISSING;
    }
    if (!x[1].kind) {
        if (d->opcode != 4 || d->pc == 4 || !x[2].kind) return CVM_MISSING;
        if (!d->res) x[1] = x[2];
        else {
            e = operation(d, d->res + 2, x+2, x, x+1);
            if (e) return d->res == 1 ? CVM_MISSING : e;
        }
    }
    if (d->pc == 4) res->kind = CVM_EMPTY;
    else TRY(operation(d, d->res, x, x+1, res));
    if (!x[2].kind) {
        if (d->opcode == 1) {
            x[2].kind = CVM_PTR;
            x[2].as.p = stack(r.fp);
        } else if (d->opcode == 4 && res->kind) x[2] = *res;
        else return CVM_MISSING;
    }
    return CVM_OK;
}

CvmError cvm_execute(Cvm *v, const CvmInsn *d)
{
    Addr a[3];
    Value x[3], res;
    CvmRegs next;
    CvmError e;
    int i, j, pending;
    if (v->strict_v4 && !cvm_supported(d)) return CVM_INSTRUCTION;
    if (d->ext && !(v->extensions & (1U << (d->ext - 1)))) return CVM_EXTENSION;
    TRY(cvm_operands_at(v, &v->r, d, a));
    if (d->ext == 1 || d->ext == 2) return cvm_blake_step(v,d,a);
    pending = 0;
    for (i = 0; i < 3; ++i) {
        x[i] = cvm_read(v, a[i]);
        if (!x[i].kind) {
            if (v->assigned_only) return CVM_MISSING;
            pending |= 1 << i;
            if (i < 2 && a[i].seg >= 2 && (size_t)a[i].seg < v->count) {
                e = cvm_deduce(v, a[i], x+i);
                if (e && e != CVM_MISSING) return e;
            }
        }
    }
    next = v->r;
    TRY(resolve(next, d, x, &res));
    /* A pair of absent aliases can receive different proposed values.
     * Preflight the full write set before changing memory or registers. */
    for (i = 0; i < 3; ++i) if (pending & (1 << i)) {
        TRY(cvm_check(v, a[i], x+i));
        for (j = 0; j < i; ++j)
            if (SAME(a[i], a[j]) && !cvm_equal(x+i, x+j)) return CVM_CONFLICT;
    }
    TRY(update(&next, d, x, &res));
    for (i = 0; i < 3; ++i)
        if (pending & (1 << i)) cvm_put(v, a[i], x[i]);
    v->r = next;
    return CVM_OK;
}

/* After CVM_INSTRUCTION: is it one that only the newer versions of the Rust VM refuse? */
int cvm_open_instruction(const Cvm *v)
{
    Value x;
    CvmInsn d;
    x = cvm_read(v, v->r.pc);
    return x.kind == CVM_FELT && !x.as.f.limb[2] && !x.as.f.limb[3] &&
           cvm_decode(&d, x.as.f.limb[0], x.as.f.limb[1]) &&
           (d.source != 1 || d.op1 == 1);       /* all refuse another immediate */
}

CvmError cvm_step(Cvm *v)
{
    Value x;
    CvmInsn d;
    x = cvm_read(v, v->r.pc);
    if (!x.kind) return CVM_MISSING;
    if (x.kind != CVM_FELT) return CVM_OPERAND;
    if (x.as.f.limb[2] || x.as.f.limb[3] ||
        !cvm_decode(&d, x.as.f.limb[0], x.as.f.limb[1])) return CVM_INSTRUCTION;
    return cvm_execute(v, &d);
}

#include "assigned.h"

#include "class_loop.h"

/* Apart from the loop of a class: together GCC keeps fewer values of that one in registers. */
CVM_APART
static CvmError drive(Cvm *v, size_t budget, const CvmAddr *stop,
                      CvmRegs *trace, size_t *done, int fast,
                      const CvmHints *h, CvmHost *host)
{
    CvmError e;
    CvmRegs old;
    const Plan *plan;
    size_t n, pc, i, completed;
    e = CVM_OK;
    completed = 0;
    while (completed < budget && (!stop || !SAME(*stop, v->r.pc))) {
        if (h && !v->r.pc.seg && v->r.pc.off < v->program->count) {
            pc = v->r.pc.off;
            for (i = h->bounds[pc]; i < h->bounds[pc+1]; ++i) {
                /* Expose the prefix to callbacks. Keep the budget and
                 * trace index independent of caller-owned storage. */
                if (h->hints[i].kind == CVM_SYSCALL) *done = completed;
                e = cvm_hint_run(v,h->hints+i,host);
                if (e) break;
            }
            if (e) break;
        }
        old = v->r;
        if (fast && !old.pc.seg && old.pc.off < v->program->count) {
            plan = v->program->plan + old.pc.off;
            if (!plan->valid) { e = CVM_INSTRUCTION; break; }
            n = v->module ? v->module->dispatch(v,budget-completed,stop,h) : 0;
            if (!n && plan->kind == CVM_INDIRECT && plan->argument)
                n = indirect_run(v,plan,budget-completed,stop,h,NULL,NULL,NULL);
            if (!n && plan->kind == CVM_APPEND) {
                /* The span may contain hints. The stop is found by its place. */
                n = 1;
                if (!h && plan->argument > 1)
                    n = cvm_copy_limit(old.pc.off,
                            stop && !stop->seg ? stop->off : (size_t)-1,
                            plan->argument,budget-completed,plan->insn.source == 1);
                n = cvm_append(v, &plan->insn, n);
                if (!n) n = cvm_equation(v,&plan->insn);
            } else if (!n && plan->kind)
                n = cvm_control(v, plan->kind, plan->argument);
#if defined(CVM_BLAKE_WIDTH) && CVM_BLAKE_WIDTH >= 8
            if (!n && (plan->insn.ext == 1 || plan->insn.ext == 2))
                n = cvm_blake_run(v,budget-completed,stop,h);
#endif
            if (n) {
                if (trace) {
                    trace[completed] = old;
                    if (n > 1) group_rows(v->program,trace+completed,old,n);
                }
                completed += n;
                continue;
            }
            e = cvm_execute(v, &plan->insn);
        } else e = cvm_step(v);
        if (e) break;
        if (trace) trace[completed] = old;
        ++completed;
    }
    *done = completed;
    return e;
}

/* Keep the untraced loop separate from the general driver and its
 * format checks so register allocation is local to this dispatch. */
CVM_APART
static CvmError class_run(Cvm *v, const CvmHints *h, CvmHost *host, size_t budget,
                          const CvmAddr *stop, size_t *done)
{
    return run_class(v,h,host,budget,stop,done,NULL,NULL,NULL,NULL);
}

CvmError cvm_run(Cvm *v, size_t budget, const CvmAddr *stop,
                 CvmRegs *trace, size_t *done, int fast)
{
    if (fast && v->assigned_only && !v->module)
        return assigned_run(v,budget,stop,trace,done);
    if (fast && !v->module && v->program->plain_ops) {
        CvmHints h;
        CvmHost host;
        /* No OP_HINT/OP_FUSED exists in this immutable table. Share the
         * mixed append loop with classes, including when no trace is
         * requested. Keep reference and generated-module runs on drive. */
        memset(&h,0,sizeof h);
        memset(&host,0,sizeof host);
        h.program = v->program;
        h.ops = v->program->plain_ops;
        if (!trace) return class_run(v,&h,&host,budget,stop,done);
        return cvm_observe_hinted(v,&h,&host,budget,stop,trace,done);
    }
    return drive(v,budget,stop,trace,done,fast,NULL,NULL);
}

CvmError cvm_run_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                        size_t budget, const CvmAddr *stop, CvmRegs *trace,
                        size_t *done, int fast)
{
    *done = 0;
    if (!h || h->program != v->program) return CVM_IDENTITY;
    if (fast && !trace && !v->assigned_only && host)
        return class_run(v,h,host,budget,stop,done);
    if (fast && !v->assigned_only && host)
        return cvm_observe_hinted(v,h,host,budget,stop,trace,done);
    return drive(v,budget,stop,trace,done,fast,h,host);
}
