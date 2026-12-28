#include "internal.h"

/* Walk backwards so every valid program counter, including an entry into
 * the middle of a fused sequence, has its own checked suffix. */
void cvm_prepare(CvmProgram *p)
{
    Plan *z;
    CvmInsn *d, *next;
    Felt from = {{0,0,0,0}}, to;
    size_t i, j, width;
    if (p->count > UINT_MAX/2) return;  /* spans in words fit too */
    for (i = p->count; i-- > 0;) {
        z = p->plan+i;
        d = &z->insn;
        /* Without an opcode only a step with a constant has a plan. Most words that
         * are constants themselves stop here. */
        if (!d->opcode && d->source != 1) continue;
        if (!z->valid || d->ext || !cvm_supported(d)) continue;
        width = d->source == 1 ? 2 : 1;
        j = i+width;
        if (j > p->count) continue;
        if (d->opcode == 4 && !d->dst && !d->dst_fp && d->ap == 2 && d->source) {
            z->kind = CVM_APPEND;
            z->argument = 1;
            if (j < p->count && p->plan[j].kind == CVM_APPEND &&
                cvm_equal(p->image+i, p->image+j) &&
                (width == 1 || cvm_equal(p->image+i+1, p->image+j+1)))
                z->argument += p->plan[j].argument;
        } else if (d->opcode == 4 && !d->source) {
            z->kind = CVM_INDIRECT;
            if (j < p->count && p->plan[j].kind == CVM_INDIRECT) {
                next = &p->plan[j].insn;
                /* Account for AP++ in the op0 addressing mode. */
                if (d->op0_fp == next->op0_fp &&
                    d->op0 == next->op0 + (!d->op0_fp && d->ap == 2) &&
                    d->op1 + 1 == next->op1)
                    z->argument = p->plan[j].argument ? p->plan[j].argument+1 : 2;
            }
        } else if (d->opcode == 2) z->kind = CVM_RET;
        else if (d->opcode == 4) z->kind = CVM_EQUATION;
        else if (!d->pc && d->ap == 1 && d->source == 1 &&
                 FITS_WORD(p->image[i+1].as.f) && p->image[i+1].as.f.limb[0] <= UINT_MAX) {
            z->kind = CVM_ADVANCE;
            z->argument = (unsigned)p->image[i+1].as.f.limb[0];
        } else if (d->source == 1 && (d->pc == 4 || (d->pc == 2 && !d->ap))) {
            from.limb[0] = i;
            felt_add(&to,&from,&p->image[i+1].as.f);
            if (!FITS_WORD(to) || to.limb[0] > UINT_MAX) continue;
            z->kind = d->opcode == 1 ? CVM_CALL :
                d->pc == 4 ? CVM_BRANCH : CVM_JUMP;
            z->argument = (unsigned)to.limb[0];
        }
    }
}
