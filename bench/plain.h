#ifndef CVM_BENCH_PLAIN_H
#define CVM_BENCH_PLAIN_H
#include "compact.h"

/* Same inputs, register checks and digest for either public worker.
 * Only the selected machine exists during a measurement. */
typedef struct { Cvm *regular; CvmCompact *small; } Plain;

static int plain_new(Plain *v, const CvmProgram *p, const size_t *caps, int compact)
{
    v->regular = NULL;
    v->small = NULL;
    if (compact) {
        v->small = cvm_compact_new(p,caps,2);
        if (!v->small) return 0;
        cvm_compact_require_v4(v->small,1);
    } else {
        v->regular = cvm_new(p,caps,2,0);
        if (!v->regular) return 0;
        cvm_require_v4(v->regular,1);
    }
    return 1;
}

static void plain_start(Plain *v, CvmRegs r)
{
    if (v->small) cvm_compact_start(v->small,r);
    else cvm_start(v->regular,r);
}

static CvmError plain_write(Plain *v, CvmAddr a, CvmValue x)
{
    return v->small ? cvm_compact_write(v->small,a,x) : cvm_write(v->regular,a,x);
}

static CvmValue plain_read(const Plain *v, CvmAddr a)
{
    return v->small ? cvm_compact_read(v->small,a) : cvm_read(v->regular,a);
}

static CvmError plain_run(Plain *v, size_t steps, size_t *done, int fast)
{
    if (v->small) return cvm_compact_run(v->small,steps,NULL,NULL,done,1);
    return cvm_run(v->regular,steps,NULL,NULL,done,fast);
}

static CvmRegs plain_regs(const Plain *v)
{
    return v->small ? cvm_compact_regs(v->small) : cvm_regs(v->regular);
}

static void plain_free(Plain *v)
{
    cvm_free(v->regular);
    cvm_compact_free(v->small);
}
#endif
