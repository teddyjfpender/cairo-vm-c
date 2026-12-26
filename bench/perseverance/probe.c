/* Drive one C VM's EC_OP segment and FieldSqrt from the Rust benchmark. */
#include <stdlib.h>
#include "builtin.h"
#include "ec.h"

typedef struct {
    CvmProgram *program;
    Cvm *vm;
    size_t count;
} Probe;

static CvmCurveTable *table;
static CvmBases *bases;

/* in holds five canonical inputs per instance. fast selects the tables. */
Probe *probe_new(const Felt *in, size_t n, int fast)
{
    static const Felt ret = {{0x208b7fff7fff7ffeUL,0,0,0}};
    size_t caps[3], i, j;
    CvmAddr a;
    CvmValue x;
    Probe *p;
    if (!table && !(table = cvm_curve_table_new())) return NULL;
    if (!bases && !(bases = cvm_bases_new(CVM_BASES))) return NULL;
    p = calloc(1,sizeof *p);
    if (!p || !(p->program = cvm_program(&ret,1))) return NULL;
    caps[0] = 1;
    caps[1] = 1;
    caps[2] = 7*n;
    p->vm = cvm_new(p->program,caps,3,0);
    p->count = n;
    if (!p->vm || cvm_bind(p->vm,2,CVM_EC_OP)) return NULL;
    if (fast) cvm_use_curve(p->vm,table,bases);
    a.seg = 2;
    x.kind = CVM_FELT;
    for (i = 0; i < n; ++i) for (j = 0; j < 5; ++j) {
        a.off = 7*i+j;
        x.as.f = in[5*i+j];
        if (cvm_write(p->vm,a,x)) return NULL;
    }
    return p;
}

void probe_free(Probe *p)
{
    cvm_free(p->vm);
    cvm_program_free(p->program);
    free(p);
}

/* Deduce output cell (0 or 1) of every instance. */
int probe_run(const Probe *p, int cell, Felt *out)
{
    CvmAddr a;
    CvmValue x;
    size_t i;
    a.seg = 2;
    for (i = 0; i < p->count; ++i) {
        a.off = 7*i+5+(size_t)cell;
        if (cvm_deduce(p->vm,a,&x)) return 0;
        out[i] = x.as.f;
    }
    return 1;
}

int probe_roots(const Felt *in, size_t n, int fast, Felt *out)
{
    size_t i;
    for (i = 0; i < n; ++i)
        if (!cvm_field_sqrt_fast(out+i,in+i,fast ? table : NULL)) return 0;
    return 1;
}
