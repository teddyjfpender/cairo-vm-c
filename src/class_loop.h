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

#ifdef CVM_KEEP_ROWS
/* The same for the n > 0 steps of a prepared run that follow its first one, whose row is
 * there. All of them are assertions: AP stays or goes up by one, and only an immediate has
 * an odd source. The runs are short: the loop costs less as it is than two rows a turn. */
CVM_HOT
static void run_rows(const Plan *plan, CvmRegs *at, size_t n, size_t pc, size_t ap, size_t fp)
{
#ifdef __clang__
#pragma clang loop unroll(disable)
#endif
    do {
        const CvmInsn *d = &plan[pc].insn;
        ++at;
        pc += 1+(d->source & 1);
        ap += d->ap > 1;        /* 0 or 2, see cvm_supported */
        at->pc.seg = 0;
        at->pc.off = pc;
        at->ap = ap;
        at->fp = fp;
    } while (--n);
}
#endif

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

/* The next three are lent like the two of specialize.h. They ask at run time
 * whether to mark, so one copy serves the loops with rows and without. */
#if defined(CVM_LEND) || defined(CVM_BORROW)
size_t cvm_append_run(Cvm *v, const CvmHints *h, unsigned tag, size_t remain,
                      size_t halt, unsigned char *marks);
size_t cvm_calculation_run(Cvm *v, const CvmHints *h, size_t n,
                           size_t halt, unsigned char *marks);
int cvm_compare_branch(Cvm *v, const Plan *z, const CvmHint *h, unsigned tag,
                       unsigned char *marks);
#endif

#ifndef CVM_BORROW
/* GCC would make two copies of a loop that asks whether to mark, and the test is
 * next to nothing. It may not know that the answer is always the same. */
#if defined(__GNUC__) && !defined(__clang__) && !defined(__CPROVER__) && !defined(CVM_NO_ASM)
#define ONE_LOOP(p) __asm__("" : "+r"(p))
#else
#define ONE_LOOP(p) ((void)0)
#endif

/* A straight run has no hints, extensions or control transfers. Its
 * inputs are constants or strictly earlier cells. Check freshness, the
 * entire AP range and the stop once. On a cut, take a valid prefix.
 * A stop in a literal is harmless. */
CVM_APART
CVM_LENT size_t cvm_append_run(Cvm *v, const CvmHints *h, unsigned tag, size_t remain,
                         size_t halt, unsigned char *marks)
{
    const CvmProgram *p = v->program;
    const CvmInsn *d;
    Segment *s = v->segments+1;
    CvmValue *mem = s->data;
    size_t i, k, n, pc, ap, fp, base[2];
    const CvmPrepared *push;
    unsigned only_adjustments = PUSH_ADJUST;

    pc = v->r.pc.off;
    ap = v->r.ap;
    fp = v->r.fp;
    if (ap < s->used || ap >= s->cap || !cvm_frame_ready(s,fp)) return 0;
    if (tag >= OP_MOVE-OP_RUN) {
        size_t distance, chunk;
        n = tag == OP_PERIOD-OP_RUN ? p->plan[pc].argument : tag-(OP_MOVE-OP_RUN)+3;
        if (n > remain) n = remain;
        if (n > s->cap-ap) n = s->cap-ap;
        if (n > halt-pc) n = halt-pc;
        d = &p->plan[pc].insn;
        k = (d->source == 2 ? fp : ap) + (size_t)d->op1;
        if (k >= ap) return 0;
        distance = ap-k;
        /* A tail may read an earlier write. First copy the assigned,
         * disjoint seed, stopping at the first hole. A full seed makes
         * the rest periodic by write-once memory and the fixed gap. */
        for (i = 0; i < n && i < distance; ++i)
            if (!mem[k+i].kind) break;
        if (!i) return 0;
        memcpy(mem+ap,mem+k,i*sizeof *mem);
        /* Double a complete period, with a possibly short tail.
         * chunk <= i keeps the source and destination disjoint. */
        if (i == distance) {
            while (i < n) {
                chunk = n-i < i ? n-i : i;
                memcpy(mem+ap+i,mem+ap,chunk*sizeof *mem);
                i += chunk;
            }
        }
        if (marks) {
            marks[fp-1] = 1;
            if (i >= distance) memset(marks+k,1,distance+i);
            else {
                memset(marks+k,1,i);
                memset(marks+ap,1,i);
            }
        }
        s->used = v->r.ap = ap+i;
        v->r.pc.off = pc+i;
        return i;
    }
    n = 3 + (tag >> 3);
    if (n > remain) n = remain;
    if (n > s->cap-ap) n = s->cap-ap;
    push = h->prepared+pc;
    base[0] = ap;
    base[1] = fp;
    if (fp < ((size_t)1 << (tag & 7)) || halt-pc < 2*n) {
        /* A short frame can still cover every source in a prefix.
         * No append uses a nonnegative offset from its own AP or FP. */
        size_t at = pc;
        for (i = 0; i < n && at != halt; ++i) {
            unsigned code = push[i].code;
            if (base[code & PUSH_FP]+push[i].delta < 128) break;
            at = pc+i+1+(code >> 3);
        }
        n = i;
    }
    for (i = 0; i < n; ++i) {
        unsigned code = push[i].code;
        ONE_LOOP(marks);
        k = base[code & PUSH_FP]+push[i].delta-128;
        if (!mem[k].kind) break;
        /* A stack copy needs no image address. For both immediate
         * forms the final word is the literal (CGuards.push_width). */
        if (!(code & (PUSH_LITERAL | PUSH_ADJUST))) {
            mem[ap+i] = mem[k];
        } else if (code & PUSH_ADJUST) {
            if (!append_adjustment(mem+ap+i,mem+k,&p->image[pc+i+(code >> 3)].as.f)) break;
        } else mem[ap+i] = p->image[pc+i+(code >> 3)];
        if (marks) {
            marks[k] = 1;
            only_adjustments &= code;
        }
    }
    if (i) {
        /* A copy also reads the dummy [fp-1]. An adjustment does
         * not. Only the committed prefix contributes to this flag. */
        if (marks && !only_adjustments) marks[fp-1] = 1;
        if (marks) memset(marks+v->r.ap,1,i);
        s->used = v->r.ap = ap+i;
        v->r.pc.off = pc+i+(push[i-1].code >> 3);
    }
    return i;
}

/* Checked integer products by powers of two used to reconstruct
 * witnesses. Return zero before writing if bit 251 could be set.
 * CGuards.witness_products proves the limb identities and bounds. */
static int witness_product(Felt *out, const Felt *a, unsigned shift)
{
    CvmWord lo = a->limb[0], hi = a->limb[1];
    if (a->limb[2] | a->limb[3]) return 0;
    /* A zero witness needs no shift or multiplier dispatch. The
     * caller already checked both operands and the fresh output. */
    if (!(lo | hi)) { *out = *a; return 1; }
    if (shift == 64) {
        out->limb[1] = lo;
        out->limb[2] = hi;
        out->limb[3] = 0;
    } else if (shift == 123) {
        out->limb[1] = lo << 59;
        out->limb[2] = (lo >> 5) + (hi << 59);
        out->limb[3] = hi >> 5;
    } else if (shift == 128 && !(hi >> 59)) {
        out->limb[1] = 0;
        out->limb[2] = lo;
        out->limb[3] = hi;
    } else return 0;
    out->limb[0] = 0;
    return 1;
}

/* The entry hints have committed, so return the exact successful
 * prefix. With a low starting AP, the bounded number of increments
 * and the positive signed-16 offsets cannot overflow. Any wrapped
 * negative offset exceeds a segment capacity. */
CVM_APART
CVM_LENT size_t cvm_calculation_run(Cvm *v, const CvmHints *h, size_t n,
                              size_t halt, unsigned char *marks)
{
    const CvmProgram *p = v->program;
    Segment *s = v->segments+1;
    CvmValue *mem = s->data;
    size_t j, k, i, pc, step, base[2];
    if ((v->r.ap | v->r.fp) > ULONG_MAX/2) return 0;
    pc = v->r.pc.off;
    base[0] = v->r.ap;
    base[1] = v->r.fp;
    for (step = 0; step < n && pc != halt; ++step) {
        const CvmInsn *d = &p->plan[pc].insn;
        const CvmValue *a, *b;
        CvmValue *dst;
        ONE_LOOP(marks);
        i = base[d->op0_fp]+(size_t)d->op0;
        k = base[d->dst_fp]+(size_t)d->dst;
        if (i >= s->cap || k >= s->cap) break;
        a = mem+i;
        dst = mem+k;
        if (!d->source) {
            CvmAddr at;
            Segment *t;
            if (a->kind != CVM_PTR || dst->kind != CVM_FELT ||
                (dst->as.f.limb[2] | dst->as.f.limb[3])) break;
            at = a->as.p;
            if (at.seg < 2 || (size_t)at.seg >= v->count || at.off > ULONG_MAX/2) break;
            at.off += (size_t)d->op1;
            t = v->segments+at.seg;
            if (t->builtin != CVM_RANGE128 || at.off != t->used || at.off >= t->cap) break;
            /* Three consecutive range witnesses often share a pointer.
             * The plan proved equal op0 addresses, including AP updates,
             * and consecutive offsets (CGuards.range_pointer). Check
             * the hint-free span, fuel and stop before reading the tail
             * (CGuards.range_three). On any miss, commit just the first
             * store and recheck the suffix on the next iteration. */
            if (p->plan[pc].argument >= 3 && n-step >= 3 &&
                halt-pc >= 3 && t->cap-at.off >= 3) {
                const CvmInsn *e = &p->plan[pc+1].insn;
                const CvmInsn *f = &p->plan[pc+2].insn;
                size_t ap1 = base[0]+(d->ap == 2), ap2 = ap1+(e->ap == 2);
                size_t u = (e->dst_fp ? base[1] : ap1)+(size_t)e->dst;
                size_t w = (f->dst_fp ? base[1] : ap2)+(size_t)f->dst;
                if (u < s->cap && w < s->cap &&
                    mem[u].kind == CVM_FELT && mem[w].kind == CVM_FELT &&
                    !(mem[u].as.f.limb[2] | mem[u].as.f.limb[3] |
                      mem[w].as.f.limb[2] | mem[w].as.f.limb[3])) {
                    t->data[at.off] = *dst;
                    t->data[at.off+1] = mem[u];
                    t->data[at.off+2] = mem[w];
                    t->used += 3;
                    if (marks) {
                        marks[i] = 1;
                        marks[k] = 1;
                        marks[u] = 1;
                        marks[w] = 1;
                    }
                    pc += 3;
                    base[0] = ap2+(f->ap == 2);
                    step += 2;
                    continue;
                }
            }
            t->data[t->used++] = *dst;
        } else {
            if (a->kind != CVM_FELT) break;
            if (d->source == 1) {
                b = p->image+pc+1;
                j = 0;
            } else {
                j = base[d->source == 2]+(size_t)d->op1;
                if (j >= s->cap || mem[j].kind != CVM_FELT) break;
                b = mem+j;
            }
            if (dst->kind) {
                Felt result;
                if (dst->kind != CVM_FELT) break;
                cvm_felt_result(&result,&a->as.f,&b->as.f,d->res);
                if (!cvm_felt_equal(&result,&dst->as.f)) break;
            } else {
                if (d->res != 2 || d->source != 1 ||
                    !witness_product(&dst->as.f,&a->as.f,h->prepared[pc].code))
                    cvm_felt_result(&dst->as.f,&a->as.f,&b->as.f,d->res);
                dst->kind = CVM_FELT;
                if (k >= s->used) s->used = k+1;
            }
            if (marks && d->source != 1) marks[j] = 1;
        }
        if (marks) {
            marks[i] = 1;
            marks[k] = 1;
        }
        pc += 1+(d->source == 1);
        base[0] += d->ap == 2;
    }
    v->r.pc.off = pc;
    v->r.ap = base[0];
    return step;
}

/* The operands of a prepared sum comparison must still be assigned
 * felts. A pointer addition or a missing input takes the full handler,
 * with no effect on the predicate or instruction. */
static int compare_sum(const Cvm *v, const CvmHint *h, int *take)
{
    const CvmExpr *e;
    const CvmValue *mem;
    const Felt *b;
    Felt sum;
    size_t i, j;
    int right = h->args[0].kind == CVM_IMM;
    e = h->args+right;
    mem = v->segments[1].data;
    if (!stack_slot(v,&e->a,&i) || mem[i].kind != CVM_FELT) return 0;
    if (e->kind == CVM_ADD_REF) {
        if (!stack_slot(v,&e->b,&j) || mem[j].kind != CVM_FELT) return 0;
        b = &mem[j].as.f;
    } else b = &e->imm;
    cvm_felt_result(&sum,&mem[i].as.f,b,1);
    *take = right ? quick_order(&h->args[0].imm,&sum,h->kind == CVM_LE) :
                    quick_order(&sum,&h->args[1].imm,h->kind == CVM_LE);
    return 1;
}

/* A single comparison hint often supplies the predicate for a
 * relative jump. Resolve both from the same bit. Its value is still
 * published for future reads. No write or PC change on a guard miss. */
CVM_APART
CVM_LENT int cvm_compare_branch(Cvm *v, const Plan *z, const CvmHint *h, unsigned tag,
                          unsigned char *marks)
{
    const Felt *a, *b;
    CvmValue *dst;
    Segment *s;
    size_t i;
    int take;
    s = v->segments+1;
    /* OP_FUSED certifies the comparison tag and matching destination.
     * Validate the dummy [fp-1] before fusing the instruction. On
     * failure the ordinary path still executes its hint first. */
    if (!quick_registers(v) || !cvm_frame_ready(s,v->r.fp) ||
        !stack_slot(v,h->out,&i) || s->data[i].kind) return 0;
    if (!tag) {
        if (!compare_sum(v,h,&take)) return 0;
    } else {
        a = simple_input(v,h->args);
        if (!a) return 0;
        if (tag == Q_LT128) take = !(a->limb[2] | a->limb[3]);
        else {
            b = simple_input(v,h->args+1);
            if (!b) return 0;
            take = quick_order(a,b,tag == CVM_LE);
        }
    }
    dst = s->data+i;
    dst->kind = CVM_FELT;
    dst->as.f.limb[0] = take;
    dst->as.f.limb[1] = dst->as.f.limb[2] = dst->as.f.limb[3] = 0;
    /* The checked output index already uses the entry registers.
     * Mark it before the AP update without saving a scratch row. */
    if (marks) {
        marks[v->r.fp-1] = 1;
        marks[i] = 1;
    }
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
            i = h->bounds[pc];
            end = h->bounds[pc+1];
            if (op == OP_FUSED && !v->module &&
                cvm_compare_branch(v,z,h->hints+i,h->direct[i],marks)) {
                if (marks) ++omit;
                continue;
            }
            do {
                if (h->direct[i] && simple_hint(v,h->hints+i,h->direct[i])) continue;
                /* A syscall can observe the completed prefix. */
                if (h->hints[i].kind == CVM_SYSCALL) *done = n;
                err = cvm_class_hint(v,h->hints+i,host);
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
            /* Comparison, syscall and dictionary hints often precede
             * a reservation of locals. The next instruction is known
             * here. Use the post-hint registers, including syscall edits. */
            if (z->kind == CVM_ADVANCE && !v->module) {
                fp = v->r.fp;
                goto advance;
            }
            op = op >= OP_WITNESS && op < OP_FUSED ? OP_CALC+(op-OP_WITNESS) : z->kind;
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
        /* A preceding hint or module has been serviced. Keep append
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
                    if (!src) break;
                    /* Both inputs are assigned. Multiplication must be
                     * felt by felt, including when one input is zero. */
                    if (d->res == 2) {
                        if (mem[i].kind != CVM_FELT || src->kind != CVM_FELT) break;
                        dst->kind = CVM_FELT;
                        felt_mul(&dst->as.f,&mem[i].as.f,&src->as.f);
                    } else if (!cvm_result(dst,mem+i,src,1)) break;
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
                    /* cvm_append bounded both inputs and all outputs.
                     * A copy needs the dummy FP cell. Arithmetic always
                     * reads [ap-1] and may also read [ap-2]. Later AP
                     * inputs are already in this marked interval. */
                    marks[d->res ? ap-1 : fp-1] = 1;
                    if (d->source == 2) marks[fp+(size_t)d->op1] = 1;
                    if (d->source == 4) marks[ap+(size_t)d->op1] = 1;
                    memset(marks+ap,1,i);
                    omit += i;
                } else if (rows) for (j = 1; j < i; ++j) {
                    rows[n+j].pc.seg = 0;
                    rows[n+j].pc.off = pc+j*(1+(d->source == 1));
                    rows[n+j].ap = ap+j;
                    rows[n+j].fp = fp;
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
advance:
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
indirect:
            if (z->argument) {
                i = indirect_run(v,z,budget-n,stop,h,rows ? rows+(n-omit) : NULL,marks,touch);
                if (i) {
                    if (marks) omit += i;
                    n += i-1;
                    continue;
                }
            }
            if (cvm_indirect_step(v,d,marks,touch)) {
                if (marks) ++omit;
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
            /* Both kinds of prepared span use the same prefix accounting.
             * Keep the distinction out of every ordinary instruction. */
            if (op >= OP_RUN) {
                if (op >= OP_CALC) {
                    size_t length = 3+(op-OP_CALC);
                    if (length > budget-n) length = budget-n;
                    i = cvm_calculation_run(v,h,length,halt,marks);
                    /* The hint has run even when no step committed. A
                     * range pointer can require ordinary load deduction. */
                    if (!i && z->kind == CVM_INDIRECT) goto indirect;
                } else {
                    i = cvm_append_run(v,h,(unsigned)(op-OP_RUN),budget-n,halt,marks);
                }
                if (!i) goto equation;
                if (marks) omit += i;
#ifdef CVM_KEEP_ROWS
                else if (rows && i > 1) run_rows(plan,rows+n,i-1,pc,ap,fp);
#endif
                n += i-1;
                continue;
            }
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
