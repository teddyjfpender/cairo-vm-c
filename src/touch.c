/* The class loop with a record of the registers before each step, and the
 * memory holes that follow from it. Memory is written once, so the addresses
 * of a step can be worked out later from its registers. */
#include <string.h>
#define CVM_KEEP_ROWS
#include "touch.h"

#ifndef CVM_OWN_BLOCKS
/* Zero-capacity slices have no backing pointer, in particular when
 * segment zero is exactly the immutable program. The first nonempty
 * slice starts at the allocation base. For any nonempty s the search
 * ends no later than s itself. Empty slices have no marks to index. */
static size_t cvm_cells_before(const Cvm *v, const Segment *s)
{
    const Segment *first = v->segments;
    if (!s->data) return 0;
    while (!first->data) ++first;
    return (size_t)(s->data-first->data);
}
#endif

/* indirect_run has bounded a committed interval in one nonbuiltin
 * segment beyond the stack. Count only the bytes not already marked. */
static void mark_interval(const Cvm *v, CvmTouch *t, CvmAddr a, size_t n)
{
    unsigned char *seen = t->seen+cvm_cells_before(v,v->segments+a.seg)+a.off;
    size_t fresh = 0, i;
    for (i = 0; i < n; ++i) {
        fresh += !seen[i];
        seen[i] = 1;
    }
    t->count[a.seg] += fresh;
}

#include "class_loop.h"

/* Specialize the class loop once for a full trace and once for
 * direct stack metering. Keeping the mode constant lets the compiler
 * drop the unused row stores and the per-step mode branches. */
CVM_HOT
static CvmError kept_rows(Cvm *v, const CvmHints *h, CvmHost *host, size_t budget,
                          const CvmAddr *stop, CvmRegs *rows, size_t *done,
                          CvmTouch *touch, size_t *skipped)
{
    *done = 0;
    if (!h || h->program != v->program) return CVM_IDENTITY;
    if (!rows || !host || v->assigned_only) return CVM_HINT;
    /* Full-width plans use all rows. cvm_meter_hinted has already
     * initialized the number of omitted rows to zero. */
    if (h->wide) return cvm_run_hinted(v,h,host,budget,stop,rows,done,1);
    return run_class(v,h,host,budget,stop,done,rows,
                     touch ? touch->seen+cvm_cells_before(v,v->segments+1) : NULL,skipped,touch);
}

CvmError cvm_observe_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                            size_t budget, const CvmAddr *stop, CvmRegs *rows,
                            size_t *done)
{
    (void)cvm_control;          /* only the traced loop of cpu.c needs it */
    return kept_rows(v,h,host,budget,stop,rows,done,NULL,NULL);
}

CvmError cvm_meter_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                          size_t budget, const CvmAddr *stop, CvmRegs *rows,
                          size_t *done, CvmTouch *touch, size_t *skipped)
{
    *skipped = 0;
    if (!touch) return cvm_observe_hinted(v,h,host,budget,stop,rows,done);
    return kept_rows(v,h,host,budget,stop,rows,done,touch,skipped);
}

/* Segment zero is touched as a whole and builtin segments do not count. */
void cvm_touch_cell(const Cvm *v, CvmTouch *t, CvmAddr a)
{
    const Segment *s;
    unsigned char *seen;
    if (a.seg < 1 || (size_t)a.seg >= v->count) return;
    s = v->segments+a.seg;
    if (s->builtin || a.off >= s->used) return;
    seen = t->seen + cvm_cells_before(v,s) + a.off;
    if (a.seg != 1) t->count[a.seg] += !*seen;
    *seen = 1;
}

/* Stack accesses dominate. Each step writes up to three bytes, often to
 * the same addresses as the step before it. Delay counting until the end
 * of the call so repeated marks need neither a load nor a counter update. */
static void mark_stack(const Segment *s, unsigned char *seen, size_t i)
{
    if (i < s->used) seen[i] = 1;
}

CvmError cvm_touch_rows(const Cvm *v, CvmTouch *t, const CvmRegs *rows, size_t n)
{
    const Segment *s;
    const CvmInsn *d;
    unsigned char *seen;
    CvmInsn other;
    CvmAddr a;
    CvmValue x;
    size_t op0, base[2];
    int k;
    s = v->segments+1;
    seen = t->seen + cvm_cells_before(v,s);
    for (; n--; ++rows) {
        a = rows->pc;
        if (!a.seg && a.off < v->program->count)
            d = &v->program->plan[a.off].insn;
        else {
            x = cvm_read(v,a);
            if (x.kind != CVM_FELT ||
                !cvm_decode(&other,x.as.f.limb[0],x.as.f.limb[1])) return CVM_INSTRUCTION;
            d = &other;
            cvm_touch_cell(v,t,a);
        }
        /* Both register selectors are single bits from cvm_decode. */
        base[0] = rows->ap;
        base[1] = rows->fp;
        op0 = base[d->op0_fp] + (size_t)d->op0;
        mark_stack(s,seen,base[d->dst_fp] + (size_t)d->dst);
        mark_stack(s,seen,op0);
        if (d->source > 1)
            mark_stack(s,seen,base[d->source == 2] + (size_t)d->op1);
        else {
            if (!d->source) {
                if (op0 >= s->used || s->data[op0].kind != CVM_PTR) return CVM_OPERAND;
                a = s->data[op0].as.p;
            }
            a.off += (size_t)d->op1;
            if (a.seg) cvm_touch_cell(v,t,a);
        }
        if (d->ext == 1 || d->ext == 2) {
            /* Blake writes eight words where [ap] points. */
            a.seg = 1;
            a.off = rows->ap;
            x = cvm_read(v,a);
            if (x.kind != CVM_PTR) return CVM_OPERAND;
            for (k = 0; k < 8; ++k, ++x.as.p.off) cvm_touch_cell(v,t,x.as.p);
        }
    }
    return CVM_OK;
}

CvmWord cvm_touch_holes(const Cvm *v, CvmTouch *t, size_t args)
{
    const Segment *s;
    CvmAddr a;
    CvmWord holes;
    size_t i, touched;
    unsigned char *stack;
    a.seg = 1;
    for (a.off = 0; a.off < args; ++a.off) cvm_touch_cell(v,t,a);
    /* Include stack cells reached through pointers and entry arguments
     * in the same union. As for every other segment, a completely
     * untouched stack contributes no holes. */
    s = v->segments+1;
    stack = t->seen+cvm_cells_before(v,s);
    touched = 0;
    for (i = 0; i < s->used; ++i) touched += stack[i];
    holes = touched && !t->whole[1] ? s->used-touched : 0;
    memset(stack,0,s->used);
    for (i = 2; i < v->count; ++i) {
        s = v->segments+i;
        if (!t->count[i]) continue;
        if (!t->whole[i]) holes += s->used-t->count[i];
        memset(t->seen+cvm_cells_before(v,s),0,s->used);
        t->count[i] = 0;
    }
    return holes;
}
