#include "copy_limit.h"
#include "internal.h"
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

/* Blake.executeDecoded checks all input and output cells before finish.
 * Keep its staged 8-word write set off the ordinary instruction path. */
static CvmError blake_step(Cvm *v, const CvmInsn *d, Value x[3])
{
    Addr dst;
    unsigned out[8];
    CvmRegs next;
    TRY(cvm_blake(v,x,d->ext == 2,&dst,out));
    next = v->r;
    TRY(update(&next,d,x,x+1));
    cvm_blake_store(v,dst,out);
    ++v->blake_instances;
    v->r = next;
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
    pending = 0;
    for (i = 0; i < 3; ++i) {
        x[i] = cvm_read(v, a[i]);
        if (!x[i].kind) {
            if (v->assigned_only || d->ext == 1 || d->ext == 2) return CVM_MISSING;
            pending |= 1 << i;
            if (i < 2 && a[i].seg >= 2 && (size_t)a[i].seg < v->count) {
                e = cvm_deduce(v, a[i], x+i);
                if (e && e != CVM_MISSING) return e;
            }
        }
    }
    if (d->ext == 1 || d->ext == 2) return blake_step(v,d,x);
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

/* The plan proves that every step reads the same op0 slot and targets
 * the next offset. A fresh non-stack destination cannot overwrite that
 * pointer or any stack input. The hint at entry has already run. */
static size_t indirect_run(Cvm *v, const Plan *plan, size_t budget,
                           const CvmAddr *stop, const CvmHints *h,
                           CvmRegs *rows)
{
    const CvmInsn *d;
    const CvmValue *x;
    CvmAddr a;
    Segment *s, *t;
    size_t ap, fp, pc, i, j, n;
    int range;
    CvmValue *out;
    ap = v->r.ap;
    fp = v->r.fp;
    if (v->module || v->assigned_only || (ap | fp) > ULONG_MAX/2) return 0;
    s = v->segments+1;
    d = &plan->insn;
    i = (d->op0_fp ? fp : ap) + (size_t)d->op0;
    if (i >= s->used || s->data[i].kind != CVM_PTR) return 0;
    a = s->data[i].as.p;
    if (a.seg < 2 || (size_t)a.seg >= v->count || a.off > ULONG_MAX/2) return 0;
    t = v->segments+a.seg;
    range = t->builtin == CVM_RANGE128;
    if ((!range && t->builtin != CVM_NONE) || a.off+(size_t)d->op1 != t->used)
        return 0;
    pc = v->r.pc.off;
    n = plan->argument;
    if (n > budget) n = budget;
    if (n > t->cap-t->used) n = t->cap-t->used;
    /* The span is inside the immutable image. A stop behind PC
     * wraps beyond any such span (CGuards.distance). */
    if (stop && !stop->seg && stop->off-pc < n)
        n = stop->off-pc;
    if (!n) return 0;
    out = t->data+t->used;
    /* An increasing sequence of signed 16-bit op1 offsets has at most
     * 65536 steps, so AP and positive dst offsets cannot wrap here. */
    for (i = 0; i < n; ++i) {
        /* CGuards.barriers. The hint at i == 0 has already run. */
        if (h && i && h->ops[pc+i] == OP_HINT) break;
        d = &plan[i].insn;
        j = (d->dst_fp ? fp : ap) + (size_t)d->dst;
        if (j >= s->used) break;
        x = s->data+j;
        if (range) {
            if (x->kind != CVM_FELT || (x->as.f.limb[3] | x->as.f.limb[2])) break;
        } else if (!x->kind) break;
        if (rows && i) {
            rows[i] = v->r;
            rows[i].pc.off = pc+i;
            rows[i].ap = ap;
        }
        out[i] = *x;
        ap += d->ap == 2;
    }
    t->used += i;
    v->r.pc.off += i;
    v->r.ap = ap;
    return i;
}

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
                e = cvm_hint(v,h->hints+i,host);
                if (e) break;
            }
            if (e) break;
        }
        old = v->r;
        if (fast && !old.pc.seg && old.pc.off < v->program->count) {
            plan = v->program->plan + old.pc.off;
            if (!plan->valid) { e = CVM_INSTRUCTION; break; }
            n = v->module ? v->module->dispatch(v,
                    trace ? 1 : budget-completed,stop,h) : 0;
            if (!n && !trace && plan->kind == CVM_INDIRECT && plan->argument)
                n = indirect_run(v,plan,budget-completed,stop,h,NULL);
            if (!n && plan->kind == CVM_APPEND) {
                n = budget - completed;
                if (n > plan->argument) n = plan->argument;
                if (trace || stop || h) n = 1;
                n = cvm_append(v, &plan->insn, n);
                if (!n) n = cvm_equation(v,&plan->insn);
            } else if (!n && plan->kind)
                n = cvm_control(v, plan->kind, plan->argument);
            if (n) {
                if (trace) trace[completed] = old;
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

CvmError cvm_run(Cvm *v, size_t budget, const CvmAddr *stop,
                 CvmRegs *trace, size_t *done, int fast)
{
    if (fast && v->assigned_only && !v->module)
        return assigned_run(v,budget,stop,trace,done);
    return drive(v,budget,stop,trace,done,fast,NULL,NULL);
}

/* Only the untraced mutable class runner uses the hint-specific plan.
 * A successful hint is never reissued if the following instruction has
 * to fall back. Generated modules retain their own dispatch priority. */
static CvmError run_class(Cvm *v, const CvmHints *h, CvmHost *host,
                          size_t budget, const CvmAddr *stop, size_t *done,
                          CvmRegs *rows)
{
    const CvmProgram *p;
    const Plan *z;
    const CvmInsn *d;
    Segment *s;
    Value *mem, *x, *dst;
    const Value *src;
    CvmError err;
    size_t pc, ap, fp, i, j, n, end, limit, off, halt;
    int op;
    p = v->program;
    s = v->segments+1;
    mem = s->data;
    halt = stop && !stop->seg ? stop->off : (size_t)-1;
    err = CVM_OK;
    for (n = 0; n < budget; ++n) {
        pc = v->r.pc.off;
        if (v->r.pc.seg || pc >= p->count) {
            if (stop && SAME(*stop,v->r.pc)) break;
            if (rows) rows[n] = v->r;
            err = cvm_step(v);
            if (err) break;
            continue;
        }
        if (pc == halt) break;
        if (rows) rows[n] = v->r;
        z = p->plan+pc;
        d = &z->insn;
        op = h->ops[pc];
        if (op == OP_HINT) {
            end = h->bounds[pc+1];
            for (i = h->bounds[pc]; i < end; ++i) {
                if (simple_hint(v,h->hints+i,h->direct[i])) continue;
                /* A syscall can observe the completed prefix. */
                if (h->hints[i].kind == CVM_SYSCALL) *done = n;
                err = cvm_hint(v,h->hints+i,host);
                if (err) break;
                /* A syscall may update the host-owned stop through
                 * its context. Apply it from the next fetch, as in drive. */
                if (stop && h->hints[i].kind == CVM_SYSCALL)
                    halt = stop->seg ? (size_t)-1 : stop->off;
                if (v->r.pc.seg || v->r.pc.off != pc || v->assigned_only) {
                    err = CVM_HINT;
                    break;
                }
            }
            if (err) break;
            op = z->kind;
        }
        if (v->module) {
            if (!z->valid) { err = CVM_INSTRUCTION; break; }
            i = v->module->dispatch(v,budget-n,stop,h);
            if (i) {
                n += i-1;
                continue;
            }
            op = z->kind;
        }
        ap = v->r.ap;
        fp = v->r.fp;
        /* OP_HINT has already resolved to a base kind. Keep append
         * groups out of the control-transfer switch. A failed first
         * guard still permits inverse deduction in cvm_equation. */
        if (op >= OP_AP) { /* CGuards.resolved */
            if (ap < s->used || ap >= s->cap || !cvm_frame_ready(s,fp)) goto equation;
            /* Copies need [fp-1]. Requiring it for the whole group
             * also bounds both register bases by the stack capacity.
             * Negative wrap therefore always fails the < AP test.
             * A source may be an output of the immediately prior step. */
            limit = s->cap;
            if (budget-n < limit-ap) limit = ap+(budget-n);
            do {
                d = &p->plan[pc].insn;
                if (rows && ap != v->r.ap) {
                    i = n+(ap-v->r.ap);
                    rows[i] = v->r;
                    rows[i].pc.off = pc;
                    rows[i].ap = ap;
                }
                dst = mem+ap;
                if (op <= OP_CONSTANT) {
                    if (op == OP_CONSTANT) {
                        src = p->image+pc+1;
                        pc += 2;
                    } else {
                        i = (op == OP_AP ? ap : fp) + (size_t)d->op1;
                        if (i >= ap || !mem[i].kind) break;
                        src = mem+i;
                        ++pc;
                    }
                    *dst = *src;
                } else {
                    i = (d->op0_fp ? fp : ap) + (size_t)d->op0;
                    if (i >= ap || !mem[i].kind) break;
                    x = mem+i;
                    if (op == OP_BUMP && x->kind == CVM_PTR) {
                        off = p->image[pc+1].as.f.limb[0];
                        if (off > ULONG_MAX-x->as.p.off) break;
                        dst->kind = CVM_PTR;
                        dst->as.p.seg = x->as.p.seg;
                        dst->as.p.off = x->as.p.off+off;
                        pc += 2;
                    } else {
                        if (d->source == 1) src = p->image+pc+1;
                        else {
                            j = (d->source == 2 ? fp : ap) + (size_t)d->op1;
                            if (j >= ap || !mem[j].kind) break;
                            src = mem+j;
                        }
                        if (!cvm_result(dst,x,src,d->res)) break;
                        pc += 1+(d->source == 1);
                    }
                }
                ++ap;
                op = h->ops[pc];
            } while ((op >= OP_AP && op <= OP_ARITH) && ap < limit && pc != halt);
            /* A first-step miss leaves d at this instruction. On a
             * later miss, publish only the successful prefix and resume
             * from the untouched instruction on the next iteration. */
            if (ap == v->r.ap) goto equation;
            n += ap-v->r.ap-1;
            s->used = v->r.ap = ap;
            v->r.pc.off = pc;
            continue;
        }
        switch (op) {
        case OP_REPEAT:
            /* Reuse the unhinted append guards and publish only a
             * completed prefix. A halt inside immediate data is skipped. */
            i = cvm_copy_limit(pc,halt,z->argument,budget-n,d->source == 1);
            i = cvm_append(v,d,i);
            if (i) {
                /* Check the committed prefix, including a capacity cut.
                 * Immediate data takes a word but never a trace row. */
                if (rows) for (j = 1; j < i; ++j) {
                    rows[n+j] = rows[n];
                    rows[n+j].pc.off = pc+j*(1+(d->source == 1));
                    rows[n+j].ap += j;
                }
                n += i-1;
                continue;
            }
            break;
        case CVM_CALL:
            if (cvm_call(v,z->argument)) continue;
            break;
        case CVM_RET:
            if (cvm_ret(v)) continue;
            break;
        case CVM_BRANCH:
            if (cvm_branch(v,d,z->argument)) continue;
            break;
        case CVM_ADVANCE:
            if (cvm_advance(v,z->argument)) continue;
            break;
        case CVM_JUMP:
            if (cvm_jump(v,z->argument)) continue;
            break;
        case CVM_INDIRECT:
            if (z->argument) {
                i = indirect_run(v,z,budget-n,stop,h,rows ? rows+n : NULL);
                if (i) {
                    n += i-1;
                    continue;
                }
            }
            if (cvm_indirect(v,d)) continue;
            break;
        case CVM_EQUATION:
        case CVM_APPEND:
equation:
            if (cvm_equation(v,d)) continue;
            break;
        default:
            if (!z->valid) err = CVM_INSTRUCTION;
        }
        if (err) break;
        err = cvm_execute(v,d);
        if (err) break;
    }
    *done = n;
    return err;
}

CvmError cvm_run_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                        size_t budget, const CvmAddr *stop, CvmRegs *trace,
                        size_t *done, int fast)
{
    *done = 0;
    if (!h || h->program != v->program) return CVM_IDENTITY;
    if (fast && !trace && !v->assigned_only && host)
        return run_class(v,h,host,budget,stop,done,NULL);
    return drive(v,budget,stop,trace,done,fast,h,host);
}

#ifdef CVM_AUDIT_LOOP
/* Test-only entry. Observe the grouped loop without routing to drive.
 * The caller provides budget scratch rows. Only the first *done rows
 * are committed. All production call sites pass a constant NULL. */
CvmError cvm_observe_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                            size_t budget, const CvmAddr *stop, CvmRegs *rows,
                            size_t *done)
{
    *done = 0;
    if (!h || h->program != v->program) return CVM_IDENTITY;
    if (!rows || !host || v->module || v->assigned_only) return CVM_HINT;
    return run_class(v,h,host,budget,stop,done,rows);
}
#endif
