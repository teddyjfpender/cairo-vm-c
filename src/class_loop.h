#ifndef CVM_CLASS_LOOP_H
#define CVM_CLASS_LOOP_H
/* The loop that runs a compiled class. Two files compile it: cpu.c passes no
 * rows and gets a loop without any test for them, touch.c passes rows and
 * either records every step or directly accounts for guarded steps.
 * In metering mode marks points at the first stack byte. At the start
 * of each iteration n steps have committed, omit of them have already
 * been marked, and rows[0..n-omit) remains for cvm_touch_rows. The next
 * slot may be overwritten until a deferred step commits.
 * touch.c defines CVM_KEEP_ROWS for what a group of steps needs beside that. The
 * other loop is compiled without those lines. None would ever run there, but the
 * code that GCC made with them needed up to 7% more for calls and jumps. */
#include <string.h>
#include "copy_limit.h"
#include "internal.h"
#include "quick.h"
#include "touch.h"

/* Is there another turn of the loop? formal/source/grouped.c takes the first turn only and
 * compares it with single steps. */
#ifndef CVM_MORE
#define CVM_MORE(n,budget) ((n) < (budget))
#endif

/* The registers before each of n > 0 steps that ran together from r. In such a
 * group only the last instruction may do more than go to the next one, with AP
 * the same, one higher, or higher by its own constant. So the plan alone gives
 * every row, and the run itself has no work for them. */
static void group_rows(const CvmProgram *p, CvmRegs *rows, CvmRegs r, size_t n)
{
    const Plan *z;
    for (;;) {
        *rows++ = r;
        if (!--n) return;
        z = p->plan+r.pc.off;
        r.pc.off += 1+(z->insn.source == 1);
        if (z->insn.ap == 2) ++r.ap;
        else if (z->kind == CVM_ADVANCE) r.ap += z->argument;
    }
}

/* The plan proves that every step reads the same op0 slot and targets
 * the next offset. The non-stack segment is disjoint from every
 * stack cell. A load cannot replace an assigned stack pointer.
 * The hint at entry has already run. */
CVM_APART
static size_t indirect_run(Cvm *v, const Plan *plan, size_t budget,
                           const CvmAddr *stop, const CvmHints *h,
                           CvmRegs *rows, unsigned char *marks, CvmTouch *touch)
{
    const CvmInsn *d;
    CvmValue *x;
    CvmAddr a;
    Segment *s, *t;
    size_t ap, fp, pc, i, j, n, pointer;
    int range, load;
    CvmValue *cells;
    ap = v->r.ap;
    fp = v->r.fp;
    if (v->module || v->assigned_only || (ap | fp) > ULONG_MAX/2) return 0;
    s = v->segments+1;
    d = &plan->insn;
    i = (d->op0_fp ? fp : ap) + (size_t)d->op0;
    if (i >= s->used || s->data[i].kind != CVM_PTR) return 0;
    pointer = i;
    a = s->data[i].as.p;
    if (a.seg < 2 || (size_t)a.seg >= v->count || a.off > ULONG_MAX/2) return 0;
    t = v->segments+a.seg;
    range = t->builtin == CVM_RANGE128;
    if (!range && t->builtin != CVM_NONE && t->builtin != CVM_PEDERSEN) return 0;
    a.off += (size_t)d->op1;
    pc = v->r.pc.off;
    n = plan->argument;
    if (n > budget) n = budget;
    load = a.off < t->used;
    if (load) {
        if (t->builtin != CVM_NONE) return 0;
        if (n > t->used-a.off) n = t->used-a.off;
    } else {
        if (a.off != t->used) return 0;
        if (t->builtin == CVM_PEDERSEN) {
            /* The two inputs have no deduction. Leave the output
             * and all cache effects to the ordinary indirect step. */
            if (a.off % 3) return 0;
            if (n > 2) n = 2;
        }
        if (n > t->cap-t->used) n = t->cap-t->used;
    }
    /* The span is inside the immutable image. A stop behind PC
     * wraps beyond any such span (CGuards.distance). */
    if (stop && !stop->seg && stop->off-pc < n)
        n = stop->off-pc;
    if (!n) return 0;
    cells = t->data+a.off;
    /* An increasing sequence of signed 16-bit op1 offsets has at most
     * 65536 steps, so AP and positive dst offsets cannot wrap here. */
    for (i = 0; i < n; ++i) {
        /* CGuards.barriers. The hint at i == 0 has already run. */
        if (h && i && h->ops[pc+i] >= OP_HINT) break;
        d = &plan[i].insn;
        j = (d->dst_fp ? fp : ap) + (size_t)d->dst;
        if (load) {
            if (j >= s->cap || !cells[i].kind) break;
            x = s->data+j;
            if (x->kind) {
                if (!cvm_equal(x,cells+i)) break;
            } else {
                *x = cells[i];
                if (j >= s->used) s->used = j+1;
            }
        } else {
            if (j >= s->used) break;
            x = s->data+j;
            if (range) {
                if (x->kind != CVM_FELT || (x->as.f.limb[3] | x->as.f.limb[2])) break;
            } else if (!x->kind) break;
            cells[i] = *x;
        }
        if (marks) marks[j] = 1;
        else if (rows && i) {
            rows[i] = v->r;
            rows[i].pc.off = pc+i;
            rows[i].ap = ap;
        }
        ap += d->ap == 2;
    }
    if (!load) t->used += i;
    if (marks && i) {
        /* The run reads one pointer and a contiguous, bounded interval
         * outside the stack. Never count an uncommitted suffix. */
        marks[pointer] = 1;
#ifdef CVM_KEEP_ROWS
        if (!t->builtin) mark_interval(v,touch,a,i);
#else
        (void)touch;
#endif
    }
    v->r.pc.off += i;
    v->r.ap = ap;
    return i;
}

/* OP_BUMP supplies an immediate k or p-k for a word k. Treat p-k
 * as subtraction. Keep a pointer in range, and a felt canonical.
 * If a carry, a borrow or the field boundary needs more than one
 * word, defer to ordinary field addition. dst is a fresh cell. */
static int append_adjustment(CvmValue *dst, const CvmValue *x, const Felt *n)
{
    CvmWord a, k, result;
    a = x->kind == CVM_PTR ? x->as.p.off : x->as.f.limb[0];
    if (n->limb[3]) {
        k = 1-n->limb[0];
        if (a < k) goto wide;
        result = a-k;
    } else {
        result = a+n->limb[0];
        if (result < a || (x->kind == CVM_FELT && x->as.f.limb[3])) goto wide;
    }
    *dst = *x;
    if (x->kind == CVM_PTR) dst->as.p.off = result;
    else dst->as.f.limb[0] = result;
    return 1;
wide:
    if (x->kind != CVM_FELT) return 0;
    dst->kind = CVM_FELT;
    felt_add(&dst->as.f,&x->as.f,n);
    return 1;
}

#if defined(CVM_LEND) || defined(CVM_BORROW)
/* Shared by both files, see CVM_LENT, so it needs a name that no caller has. */
#define compare_branch cvm_compare_branch
int compare_branch(Cvm *v, const Plan *z, const CvmHint *h, unsigned tag);
#endif

#ifndef CVM_BORROW
/* A single comparison hint often supplies the predicate for a
 * relative jump. Resolve both from the same bit. Its value is still
 * published for future reads. No write or PC change on a guard miss. */
CVM_APART
CVM_LENT int compare_branch(Cvm *v, const Plan *z, const CvmHint *h, unsigned tag)
{
    const Felt *a, *b;
    CvmValue *dst;
    Segment *s;
    size_t i;
    int take;
    if (tag != CVM_LT && tag != CVM_LE && tag != Q_LT128) return 0;
    if (z->insn.dst_fp != h->out[0].fp || z->insn.dst != h->out[0].offset) return 0;
    s = v->segments+1;
    /* Validate the dummy [fp-1] before fusing the instruction. On
     * failure the ordinary path still executes its hint first. */
    if (!quick_registers(v) || !cvm_frame_ready(s,v->r.fp) ||
        !stack_slot(v,h->out,&i) || s->data[i].kind) return 0;
    a = simple_input(v,h->args);
    if (!a) return 0;
    if (tag == Q_LT128) take = !(a->limb[2] | a->limb[3]);
    else {
        b = simple_input(v,h->args+1);
        if (!b) return 0;
        take = quick_order(a,b,tag == CVM_LE);
    }
    dst = s->data+i;
    dst->kind = CVM_FELT;
    dst->as.f.limb[0] = take;
    dst->as.f.limb[1] = dst->as.f.limb[2] = dst->as.f.limb[3] = 0;
    v->r.pc.off = take ? z->argument : v->r.pc.off+2;
    if (i >= s->used) s->used = i+1;
    v->r.ap += z->insn.ap == 2;
    return 1;
}
#endif

/* A call whose first instruction is a return. The return runs at once if
 * `both` says that it is in budget and no stop. The result is the number of
 * steps. Apart from the loop, which would keep its registers less well. */
CVM_APART
static size_t short_call(Cvm *v, const Plan *z, int both,
                         CvmRegs *rows, unsigned char *marks)
{
    size_t ap, fp, pc;
    ap = v->r.ap;
    fp = v->r.fp;
    pc = v->r.pc.off;
    if (!cvm_call(v,z->argument)) return 0;
    if (marks) marks[ap] = marks[ap+1] = 1;
    if (!both) return 1;
    if (rows && !marks) rows[1] = v->r;
    /* Both operands of the return are the pair just written. */
    v->r.fp = fp;
    v->r.pc.off = pc+2;
    return 2;
}

/* The second operand of an append: an immediate or an assigned stack cell
 * below ap. NULL if it is missing. */
CVM_HOT
static const CvmValue *append_input(const CvmProgram *p, const CvmInsn *d, const CvmValue *mem,
                                    size_t pc, size_t ap, size_t fp)
{
    size_t j;
    if (d->source == 1) return p->image+pc+1;
    j = (d->source == 2 ? fp : ap) + (size_t)d->op1;
    return j < ap && mem[j].kind ? mem+j : NULL;
}

/* Only this mutable class runner uses the hint-specific plan.
 * A successful hint is never reissued if the following instruction has
 * to fall back. Generated modules retain their own dispatch priority. */
#if defined(__GNUC__) && !defined(__CPROVER__)
__attribute__((always_inline)) __inline__
#endif
static CvmError run_class(Cvm *v, const CvmHints *h, CvmHost *host,
                          size_t budget, const CvmAddr *stop, size_t *done,
                          CvmRegs *rows, unsigned char *marks, size_t *skipped, CvmTouch *touch)
{
    const CvmProgram *p;
    const Plan *plan, *z;
    const unsigned char *ops;
    const CvmInsn *d;
    Segment *s;
    CvmValue *mem, *x, *dst;
    const CvmValue *src;
    CvmError err;
    CvmDivisors divisors;
    size_t pc, ap, fp, i, j, n, end, limit, halt;
    int op;
    CvmRegs *row;
    size_t omit = 0;
    p = v->program;
    /* Neither the program nor its table changes during a run. The compiler cannot
     * know that and would load these two again after each write to a cell. */
    plan = p->plan;
    ops = h->ops;
    s = v->segments+1;
    mem = s->data;
    halt = stop && !stop->seg ? stop->off : (size_t)-1;
    divisors.count = 0;
    err = CVM_OK;
    for (n = 0; CVM_MORE(n,budget); ++n) {
        pc = v->r.pc.off;
        if (v->r.pc.seg || pc >= p->count) {
            if (stop && SAME(*stop,v->r.pc)) break;
            if (rows) rows[n-omit] = v->r;
            err = cvm_step(v);
            if (err) break;
            continue;
        }
        if (pc == halt) break;
        /* Only tracing always needs a row. In metered runs, defer the
         * copy until a step may actually use it. Guarded steps normally
         * mark the cells directly from their entry AP and FP. */
        if (rows && !marks) rows[n-omit] = v->r;
        z = plan+pc;
        d = &z->insn;
        op = ops[pc];
        if (op >= OP_HINT) {
            /* cvm_hints tags a PC only for a nonempty hint interval.
             * Keep the last successful hint separate from fallback. */
#ifdef CVM_KEEP_ROWS
            if (marks && op == OP_FUSED) rows[n-omit] = v->r;
#endif
            i = h->bounds[pc];
            end = h->bounds[pc+1];
            if (op == OP_FUSED && !v->module &&
                compare_branch(v,z,h->hints+i,h->direct[i])) {
                if (marks) {
                    const CvmRegs *r = rows+(n-omit);
                    marks[r->fp-1] = 1;
                    marks[(d->dst_fp ? r->fp : r->ap)+(size_t)d->dst] = 1;
                    ++omit;
                }
                continue;
            }
            do {
                if (simple_hint(v,h->hints+i,h->direct[i])) continue;
                /* A syscall can observe the completed prefix. */
                if (h->hints[i].kind == CVM_SYSCALL) *done = n;
                err = cvm_hint_run(v,h->hints+i,host);
                if (err) break;
                /* A syscall may update the host-owned stop through
                 * its context. Apply it from the next fetch, as in drive. */
                if (stop && h->hints[i].kind == CVM_SYSCALL)
                    halt = stop->seg ? (size_t)-1 : stop->off;
#ifdef CVM_KEEP_ROWS
                /* It may also set AP and FP, before the instruction runs. */
                if (rows && !marks && h->hints[i].kind == CVM_SYSCALL)
                    rows[n-omit] = v->r;
#endif
                if (v->r.pc.seg || v->r.pc.off != pc || v->assigned_only) {
                    err = CVM_HINT;
                    break;
                }
            } while (++i < end);
            if (err) break;
            op = z->kind;
        } else if (op == CVM_EQUATION && !v->module) {
            /* The direct assertion tag excludes hints. */
            goto equation;
        }
        if (v->module) {
            if (!z->valid) { err = CVM_INSTRUCTION; break; }
#ifdef CVM_KEEP_ROWS
            if (marks) rows[n-omit] = v->r;
#endif
            i = v->module->dispatch(v,budget-n,stop,h);
            if (i) {
#ifdef CVM_KEEP_ROWS
                if (rows) group_rows(p,rows+(n-omit),rows[n-omit],i);
#endif
                n += i-1;
                continue;
            }
            op = z->kind;
        }
        ap = v->r.ap;
        fp = v->r.fp;
        /* OP_HINT has already resolved to a base kind. Keep append
         * groups out of the control-transfer switch. OP_REPEAT is
         * above this family and has its own bounded copy path below.
         * A failed first guard still permits inverse deduction. */
        if (op >= OP_AP && op <= OP_ARITH) { /* CGuards.resolved */
            if (ap < s->used || ap >= s->cap || !cvm_frame_ready(s,fp)) goto equation;
            /* Copies need [fp-1]. Requiring it for the whole group
             * also bounds both register bases by the stack capacity.
             * Negative wrap therefore always fails the < AP test.
             * A source may be an output of the immediately prior step. */
            limit = s->cap;
            if (budget-n < limit-ap) limit = ap+(budget-n);
            row = rows && !marks ? rows+n : NULL;
            do {
                d = &plan[pc].insn;
                if (rows && !marks) {
                    /* The first row is there already. To ask whether this
                     * is the first costs more than to write it again. */
                    row->pc.seg = 0;
                    row->pc.off = pc;
                    row->ap = ap;
                    row->fp = fp;
                    ++row;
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
                } else if (op == OP_ARITH) {
                    i = (d->op0_fp ? fp : ap) + (size_t)d->op0;
                    if (i >= ap || !mem[i].kind) break;
                    src = append_input(p,d,mem,pc,ap,fp);
                    if (!src || !cvm_result(dst,mem+i,src,d->res)) break;
                    pc += 1+(d->source == 1);
                } else {
                    /* Ordinary append plans write [ap]. OP_SOLVE
                     * instead solves for its fresh op0 at [ap], with
                     * the original dst as the minuend. */
                    i = op == OP_BUMP ? (d->op0_fp ? fp : ap) + (size_t)d->op0 :
                                        (d->dst_fp ? fp : ap) + (size_t)d->dst;
                    if (i >= ap || !mem[i].kind) break;
                    x = mem+i;
                    if (op == OP_BUMP) {
                        if (!append_adjustment(dst,x,&p->image[pc+1].as.f)) break;
                        pc += 2;
                    } else {
                        src = append_input(p,d,mem,pc,ap,fp);
                        if (!src || !cvm_inverse(dst,x,src,1,NULL)) break;
                        pc += 1+(d->source == 1);
                    }
                }
                if (marks) {
                    /* Successful append. The source checks already bounded
                     * all stack addresses. Immediate words are in segment
                     * zero, which is always fully accounted for. */
                    marks[ap] = 1;
                    if (op <= OP_CONSTANT) {
                        marks[fp-1] = 1;
                        if (op != OP_CONSTANT)
                            marks[(op == OP_AP ? ap : fp)+(size_t)d->op1] = 1;
                    } else {
                        marks[i] = 1;
                        if (d->source != 1)
                            marks[(d->source == 2 ? fp : ap)+(size_t)d->op1] = 1;
                    }
                }
                ++ap;
                op = ops[pc];
            } while ((op >= OP_AP && op <= OP_ARITH) && ap < limit && pc != halt);
            /* A first-step miss leaves d at this instruction. On a
             * later miss, publish only the successful prefix and resume
             * from the untouched instruction on the next iteration. */
            if (ap == v->r.ap) goto equation;
            if (marks) omit += ap-v->r.ap;
            n += ap-v->r.ap-1;
            s->used = v->r.ap = ap;
            v->r.pc.off = pc;
            /* The append loop has already fetched the next tag. Ordinary
             * plans in this range are in the image, have no hint and need
             * no module dispatch (only the hint table admits the group).
             * A missed append still has its append tag. The end sentinel
             * is CVM_PLAIN. Both therefore go through the regular fetch.
             * Each successful append consumed one unit of the same budget
             * as one AP slot, so ap < limit leaves room for another row. */
            if (op < CVM_CALL || op > OP_TEST || ap >= limit || pc == halt)
                continue;
            ++n;
            if (rows && !marks) rows[n-omit] = v->r;
            z = plan+pc;
            d = &z->insn;
            /* A jump may test the last value just appended. The frame
             * was ready on entry, AP stayed within capacity, and the
             * committed append already marked this assigned operand. */
            if (op == CVM_BRANCH && !d->dst_fp && d->dst == -1) {
                cvm_branch_value(v,d,z->argument,mem+(ap-1));
                if (marks) {
                    marks[fp-1] = 1;
                    ++omit;
                }
                continue;
            }
            if (op == OP_TEST) goto tested;
        }
        /* The most frequent transfer of control comes first. With more
         * cases in the switch GCC looks for it later on ARM64. */
        if (op == CVM_BRANCH) {
            if (cvm_branch(v,d,z->argument)) {
                if (marks) {
                    marks[fp-1] = 1;
                    marks[(d->dst_fp ? fp : ap)+(size_t)d->dst] = 1;
                    ++omit;
                }
                continue;
            }
        } else switch (op) {
        case OP_TEST:
            /* [ap] = x + constant, ap++, then a jump that tests the new
             * cell. The plan has checked that the jump has no hint and
             * leaves AP alone. An append group comes in behind the guards. */
            if (ap < s->used || ap >= s->cap || !cvm_frame_ready(s,fp)) goto equation;
tested:
            i = (d->op0_fp ? fp : ap)+(size_t)d->op0;
            if (i >= ap || !mem[i].kind) goto equation;
            dst = mem+ap;
            if (!append_adjustment(dst,mem+i,&p->image[pc+1].as.f)) goto equation;
            pc += 2;
            s->used = v->r.ap = ap+1;
            v->r.pc.off = pc;
            if (marks) {
                marks[ap] = marks[i] = 1;
                ++omit;
            }
            if (n+1 < budget && pc != halt) {
                ++n;
                if (marks) {
                    marks[fp-1] = 1;
                    ++omit;
                } else if (rows) rows[n] = v->r;
                z += 2;
                cvm_branch_value(v,&z->insn,z->argument,dst);
            }
            continue;
        case OP_REPEAT:
            /* Reuse the unhinted append guards and publish only a
             * completed prefix. A halt inside immediate data is skipped. */
            i = cvm_copy_limit(pc,halt,z->argument,budget-n,d->source == 1);
            i = cvm_append(v,d,i);
            if (i) {
                /* Check the committed prefix, including a capacity cut.
                 * Immediate data takes a word but never a trace row. */
                if (marks) {
                    /* OP_REPEAT copies an immediate, a fixed FP slot or
                     * [ap-1]. In the last case every later input is also
                     * a destination. cvm_append bounded the interval. */
                    marks[fp-1] = 1;
                    if (d->source == 2) marks[fp+(size_t)d->op1] = 1;
                    if (d->source == 4) marks[ap-1] = 1;
                    memset(marks+ap,1,i);
                    omit += i;
                } else if (rows) for (j = 1; j < i; ++j) {
                    rows[n+j] = rows[n];
                    rows[n+j].pc.off = pc+j*(1+(d->source == 1));
                    rows[n+j].ap += j;
                }
                n += i-1;
                continue;
            }
            break;
        case OP_LEAF:
            /* A module gives the ordinary opcode, a hint at either end too. */
            i = short_call(v,z,n+1 < budget && z->argument != halt,
                           rows ? rows+(n-omit) : NULL,marks);
            if (i) {
                if (marks) omit += i;
                n += i-1;
                continue;
            }
            break;
        case CVM_CALL:
            if (cvm_call(v,z->argument)) {
                if (marks) {
                    marks[ap] = marks[ap+1] = 1;
                    ++omit;
                }
                continue;
            }
            break;
        case CVM_RET:
            if (cvm_ret(v)) {
                if (marks) {
                    marks[fp-2] = marks[fp-1] = 1;
                    ++omit;
                }
#ifndef CVM_KEEP_ROWS
                /* Tail-recursive returns keep landing on the same
                 * instruction. Compare that address first, before
                 * loading the plan for an unrelated continuation. */
                if (v->r.pc.off == pc && !v->module && pc != halt && ops[pc] == CVM_RET) {
                    while (!v->r.pc.seg && n+1 < budget && cvm_ret(v)) {
                        ++n;
                        if (v->r.pc.off != pc) break;
                    }
                }
#else
                /* Unwind adjacent returns without full dispatch. The
                 * target is dynamic, so check the image, hint tag, stop
                 * and remaining budget again after each committed RET.
                 * A malformed frame goes back to ordinary deduction. */
                while (!v->module && n+1 < budget && !v->r.pc.seg &&
                       v->r.pc.off < p->count && v->r.pc.off != halt &&
                       ops[v->r.pc.off] == CVM_RET) {
                    fp = v->r.fp;
                    if (rows && !marks) rows[n+1] = v->r;
                    if (!cvm_ret(v)) break;
                    if (marks) {
                        marks[fp-2] = marks[fp-1] = 1;
                        ++omit;
                    }
                    ++n;
                }
#endif
                continue;
            }
            break;
        case CVM_ADVANCE:
            if (cvm_advance(v,z->argument)) {
                if (marks) {
                    marks[fp-1] = 1;
                    ++omit;
                }
                continue;
            }
            break;
        case CVM_JUMP:
            if (cvm_jump(v,z->argument)) {
                if (marks) {
                    marks[fp-1] = 1;
                    ++omit;
                }
                continue;
            }
            break;
        case CVM_INDIRECT:
            if (z->argument) {
                i = indirect_run(v,z,budget-n,stop,h,rows ? rows+(n-omit) : NULL,marks,touch);
                if (i) {
                    if (marks) omit += i;
                    n += i-1;
                    continue;
                }
            }
            if (cvm_indirect(v,d)) {
                if (marks) {
                    CvmAddr a;
                    i = (d->op0_fp ? fp : ap)+(size_t)d->op0;
                    /* cvm_indirect has established both stack coordinates.
                     * Its pointer input was assigned and cannot change. */
                    marks[i] = 1;
                    marks[(d->dst_fp ? fp : ap)+(size_t)d->dst] = 1;
                    a = mem[i].as.p;
                    a.off += (size_t)d->op1;
                    cvm_touch_cell(v,touch,a);
                    ++omit;
                }
                continue;
            }
            break;
        case CVM_EQUATION:
        case CVM_APPEND:
equation:
            ap = v->r.ap;
            fp = v->r.fp;
            if (cvm_equation_with(v,d,&divisors)) {
                if (marks) {
                    /* Use the entry AP even if this step filled its
                     * missing operand there before advancing it. */
                    marks[(d->op0_fp ? fp : ap)+(size_t)d->op0] = 1;
                    marks[(d->dst_fp ? fp : ap)+(size_t)d->dst] = 1;
                    if (d->source != 1)
                        marks[(d->source == 2 ? fp : ap)+(size_t)d->op1] = 1;
                    ++omit;
                }
                continue;
            }
            break;
        default:
            if (!z->valid) err = CVM_INSTRUCTION;
#if defined(CVM_BLAKE_WIDTH) && CVM_BLAKE_WIDTH >= 8
#ifdef CVM_KEEP_ROWS
            else if (d->ext == 1 || d->ext == 2) {
                if (marks) rows[n-omit] = v->r;
#else
            else if (!rows && (d->ext == 1 || d->ext == 2)) {
#endif
                i = cvm_blake_run(v,budget-n,stop,h);
                if (i) {
#ifdef CVM_KEEP_ROWS
                    /* A meter needs all of them too: it finds the digests by AP. */
                    if (rows) group_rows(p,rows+(n-omit),rows[n-omit],i);
#endif
                    n += i-1;
                    continue;
                }
            }
#endif
        }
        if (err) break;
#ifdef CVM_KEEP_ROWS
        if (marks) rows[n-omit] = v->r;
#endif
        err = cvm_execute(v,d);
        if (err) break;
    }
    if (skipped) *skipped = omit;
    *done = n;
    return err;
}
#endif
