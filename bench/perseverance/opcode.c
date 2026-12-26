/* A run of BLAKE2s instructions through the public C VM interface. */
#include <stdlib.h>
#include "cvm.h"

typedef struct { CvmProgram *program; Cvm *vm; size_t count; } Run;

/* Every instruction hashes the same state and a message of its own:
 * word = instruction, stack = state, count, message i, output i. */
Run *opcode_new(const Felt *code, size_t n, const unsigned *state, const unsigned *blocks)
{
    size_t caps[5], i;
    CvmAddr a;
    CvmValue x;
    static const Felt none = {{0,0,0,0}};
    Run *r;
    r = calloc(1,sizeof *r);
    if (!r || !(r->program = cvm_program(code,n))) return NULL;
    caps[0] = n; caps[1] = 3*n+8; caps[2] = 8; caps[3] = 16*n; caps[4] = 8*n;
    r->vm = cvm_new(r->program,caps,5,CVM_BLAKE | CVM_BLAKE_FINAL);
    r->count = n;
    if (!r->vm) return NULL;
    x.kind = CVM_FELT;
    x.as.f = none;
    for (i = 0; i < 8; ++i) {
        a.seg = 2; a.off = i;
        x.as.f.limb[0] = state[i];
        if (cvm_write(r->vm,a,x)) return NULL;
    }
    for (i = 0; i < 16*n; ++i) {
        a.seg = 3; a.off = i;
        x.as.f.limb[0] = blocks[i];
        if (cvm_write(r->vm,a,x)) return NULL;
    }
    return r;
}

/* The stack is written by the caller, as (kind, segment or value, offset). */
int opcode_stack(Run *r, const unsigned long *cells, size_t n)
{
    CvmAddr a;
    CvmValue x;
    static const Felt none = {{0,0,0,0}};
    size_t i;
    a.seg = 1;
    for (i = 0; i < n; ++i, cells += 3) {
        a.off = i;
        if (cells[0]) {
            x.kind = CVM_PTR;
            x.as.p.seg = (long)cells[1];
            x.as.p.off = cells[2];
        } else {
            x.kind = CVM_FELT;
            x.as.f = none;
            x.as.f.limb[0] = cells[1];
        }
        if (cvm_write(r->vm,a,x)) return 0;
    }
    return 1;
}

int opcode_run(Run *r, size_t ap, size_t fp)
{
    CvmRegs s;
    size_t done;
    s.pc.seg = 0; s.pc.off = 0;
    s.ap = ap; s.fp = fp;
    cvm_start(r->vm,s);
    return !cvm_run(r->vm,r->count,NULL,NULL,&done,1) && done == r->count;
}

void opcode_output(const Run *r, unsigned *out)
{
    CvmAddr a;
    CvmValue x;
    a.seg = 4;
    for (a.off = 0; a.off < 8*r->count; ++a.off) {
        x = cvm_read(r->vm,a);
        out[a.off] = (unsigned)x.as.f.limb[0];
    }
}

void opcode_free(Run *r)
{
    cvm_free(r->vm);
    cvm_program_free(r->program);
    free(r);
}
