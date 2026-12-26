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

CvmError cvm_touch_rows(const Cvm *v, CvmTouch *t, const CvmRegs *rows, size_t n)
{
    CvmAddr at[3];
    const CvmInsn *d;
    CvmInsn other;
    CvmValue x;
    size_t i;
    int k;
    for (; n--; ++rows) {
        if (!rows->pc.seg && rows->pc.off < v->program->count)
            d = &v->program->plan[rows->pc.off].insn;
        else {
            x = cvm_read(v,rows->pc);
            if (x.kind != CVM_FELT ||
                !cvm_decode(&other,x.as.f.limb[0],x.as.f.limb[1])) return CVM_INSTRUCTION;
            d = &other;
            mark(v,t,rows->pc);
        }
        TRY(cvm_operands_at(v,rows,d,at));
        for (i = 0; i < 3; ++i) mark(v,t,at[i]);
        if (d->ext == 1 || d->ext == 2) {
            /* Blake writes eight words where [ap] points. */
            at[0].seg = 1;
            at[0].off = rows->ap;
            x = cvm_read(v,at[0]);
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
