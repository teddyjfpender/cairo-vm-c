/* The class loop with a record of the registers before each step, and the
 * memory holes that follow from it. Memory is written once, so the addresses
 * of a step can be worked out later from its registers. */
#include <string.h>
#include "class_loop.h"
#include "touch.h"

CvmError cvm_observe_hinted(Cvm *v, const CvmHints *h, CvmHost *host,
                            size_t budget, const CvmAddr *stop, CvmRegs *rows,
                            size_t *done)
{
    (void)cvm_control;          /* only the traced loop of cpu.c needs it */
    *done = 0;
    if (!h || h->program != v->program) return CVM_IDENTITY;
    if (!rows || !host || v->module || v->assigned_only) return CVM_HINT;
    return run_class(v,h,host,budget,stop,done,rows);
}

/* Segment zero is touched as a whole and builtin segments do not count. */
static void mark(const Cvm *v, CvmTouch *t, CvmAddr a)
{
    const Segment *s;
    unsigned char *seen;
    if (a.seg < 1 || (size_t)a.seg >= v->count) return;
    s = v->segments+a.seg;
    if (s->builtin || a.off >= s->used) return;
    seen = t->seen + (s->data - v->segments[0].data) + a.off;
    t->count[a.seg] += !*seen;
    *seen = 1;
}

/* The same for cell i of the stack, where most operands are. Says if it is
 * the first touch. */
static size_t mark_stack(const Segment *s, unsigned char *seen, size_t i)
{
    size_t fresh;
    if (i >= s->used) return 0;
    fresh = !seen[i];
    seen[i] = 1;
    return fresh;
}

CvmError cvm_touch_rows(const Cvm *v, CvmTouch *t, const CvmRegs *rows, size_t n)
{
    const Segment *s;
    const CvmInsn *d;
    unsigned char *seen;
    CvmInsn other;
    CvmAddr a;
    CvmValue x;
    size_t op0;
    int k;
    s = v->segments+1;
    seen = t->seen + (s->data - v->segments[0].data);
    for (; n--; ++rows) {
        a = rows->pc;
        if (!a.seg && a.off < v->program->count)
            d = &v->program->plan[a.off].insn;
        else {
            x = cvm_read(v,a);
            if (x.kind != CVM_FELT ||
                !cvm_decode(&other,x.as.f.limb[0],x.as.f.limb[1])) return CVM_INSTRUCTION;
            d = &other;
            mark(v,t,a);
        }
        op0 = (d->op0_fp ? rows->fp : rows->ap) + (size_t)d->op0;
        t->count[1] += mark_stack(s,seen,(d->dst_fp ? rows->fp : rows->ap) + (size_t)d->dst);
        t->count[1] += mark_stack(s,seen,op0);
        if (d->source > 1)
            t->count[1] += mark_stack(s,seen,(d->source == 2 ? rows->fp : rows->ap) +
                                      (size_t)d->op1);
        else {
            if (!d->source) {
                if (op0 >= s->used || s->data[op0].kind != CVM_PTR) return CVM_OPERAND;
                a = s->data[op0].as.p;
            }
            a.off += (size_t)d->op1;
            if (a.seg) mark(v,t,a);
        }
        if (d->ext == 1 || d->ext == 2) {
            /* Blake writes eight words where [ap] points. */
            a.seg = 1;
            a.off = rows->ap;
            x = cvm_read(v,a);
            if (x.kind != CVM_PTR) return CVM_OPERAND;
            for (k = 0; k < 8; ++k, ++x.as.p.off) mark(v,t,x.as.p);
        }
    }
    return CVM_OK;
}

CvmWord cvm_touch_holes(const Cvm *v, CvmTouch *t, size_t args)
{
    const Segment *s;
    CvmAddr a;
    CvmWord holes;
    size_t i;
    a.seg = 1;
    for (a.off = 0; a.off < args; ++a.off) mark(v,t,a);
    holes = 0;
    for (i = 1; i < v->count; ++i) {
        s = v->segments+i;
        if (!t->count[i]) continue;
        if (!t->whole[i]) holes += s->used-t->count[i];
        memset(t->seen+(s->data-v->segments[0].data),0,s->used);
        t->count[i] = 0;
    }
    return holes;
}
