#ifndef CVM_ASSIGNED_H
#define CVM_ASSIGNED_H

/* Assigned-memory replay. Only opt in when the caller supplies all
 * operands. An unknown, failed or unsupported case re-enters cvm_step
 * at the original registers. No access in this loop populates a hole. */
static int same_value(const Value *a, const Value *b)
{
    if (!a->kind || a->kind != b->kind) return 0;
    if (a->kind == CVM_PTR) return SAME(a->as.p,b->as.p);
    return a->as.f.limb[0] == b->as.f.limb[0] &&
           a->as.f.limb[1] == b->as.f.limb[1] &&
           a->as.f.limb[2] == b->as.f.limb[2] &&
           a->as.f.limb[3] == b->as.f.limb[3];
}

static CvmError assigned_run(Cvm *v, size_t budget, const Addr *stop,
                             CvmRegs *trace, size_t *done)
{
    CvmRegs r, old;
    const CvmProgram *p;
    const Plan *q;
    const CvmInsn *d;
    const Segment *s, *other;
    const Value *stack_data, *a, *b, *dst;
    Value t;
    Addr at;
    size_t n, i, j, k, ap, fp, pc;
    CvmError err;

    p = v->program;
    s = v->segments+1;
    stack_data = s->data;
    r = v->r;
    err = CVM_OK;
    for (n = 0; n < budget && (!stop || !SAME(r.pc,*stop)); ++n) {
        old = r;
        pc = r.pc.off;
        ap = r.ap;
        fp = r.fp;
        if (r.pc.seg || pc >= p->count || (ap | fp) > ULONG_MAX/2)
            goto general;
        q = p->plan+pc;
        d = &q->insn;
        switch (q->kind) {
        case CVM_APPEND: case CVM_EQUATION: case CVM_INDIRECT:
            /* The same low-half test as cvm_equation guards both sums. */
            i = (d->op0_fp ? fp : ap) + (size_t)d->op0;
            k = (d->dst_fp ? fp : ap) + (size_t)d->dst;
            if (i >= s->used || k >= s->used) goto general;
            a = stack_data+i;
            dst = stack_data+k;
            if (!a->kind || !dst->kind) goto general;
            if (!d->source) {
                if (a->kind != CVM_PTR) goto general;
                at = a->as.p;
                if (at.seg < 1 || (size_t)at.seg >= v->count ||
                    !cvm_index(at.off,d->op1,&j)) goto general;
                other = v->segments+at.seg;
                if (j >= other->used) goto general;
                b = other->data+j;
            } else if (d->source == 1) b = p->image+pc+1;
            else {
                j = (d->source == 2 ? fp : ap) + (size_t)d->op1;
                if (j >= s->used) goto general;
                b = stack_data+j;
            }
            if (!b->kind) goto general;
            if (d->res) {
                if (!cvm_result(&t,a,b,d->res)) goto general;
                b = &t;
            }
            if (!same_value(dst,b)) goto general;
            r.ap += d->ap == 2;
            r.pc.off += 1+(d->source == 1);
            break;
        case CVM_CALL:
            if (ap+2 > s->used) goto general;
            a = stack_data+ap;
            if (a[0].kind != CVM_PTR || a[1].kind != CVM_PTR ||
                a[0].as.p.seg != 1 || a[0].as.p.off != fp ||
                a[1].as.p.seg != 0 || a[1].as.p.off != pc+2) goto general;
            r.fp = r.ap = ap+2;
            r.pc.off = q->argument;
            break;
        case CVM_RET:
            if (fp < 2 || fp > s->used) goto general;
            a = stack_data+(fp-2);
            if (a[0].kind != CVM_PTR || a[1].kind != CVM_PTR) goto general;
            r.fp = a[0].as.p.off;
            r.pc = a[1].as.p;
            break;
        case CVM_BRANCH: case CVM_JUMP: case CVM_ADVANCE:
            if (!fp || fp > s->used || !stack_data[fp-1].kind) goto general;
            if (q->kind == CVM_JUMP) r.pc.off = q->argument;
            else if (q->kind == CVM_ADVANCE) {
                if (ap > ULONG_MAX-q->argument) goto general;
                r.ap += q->argument;
                r.pc.off += 2;
            } else {
                k = (d->dst_fp ? fp : ap) + (size_t)d->dst;
                if (k >= s->used || !stack_data[k].kind) goto general;
                r.pc.off = zero(stack_data+k) ? pc+2 : q->argument;
                r.ap += d->ap == 2;
            }
            break;
        default:
        general:
            v->r = r;
            err = cvm_step(v);
            if (err) goto finish;
            r = v->r;
            break;
        }
        if (trace) trace[n] = old;
    }
finish:
    v->r = r;
    *done = n;
    return err;
}
#endif
