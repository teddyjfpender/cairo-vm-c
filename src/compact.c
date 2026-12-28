#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "compact.h"

/* The checked CPU only uses the shared read, check and put primitives.
 * Keep its Cvm private: class and builtin paths can borrow a CvmValue
 * array directly and must never be handed a compact worker. */
struct CvmCompact {
    Cvm core;
    Felt *pool;
};

void cvm_compact_free(CvmCompact *m)
{
    if (!m) return;
    free(m->pool);
    free(m->core.packed);
    free(m->core.segments);
    free(m);
}

CvmCompact *cvm_compact_new(const CvmProgram *p, const size_t *caps, size_t n)
{
    CvmCompact *m;
    Cvm *v;
    size_t i, total, cap;
    if (!p || !caps || n < 2 || n > (size_t)-1 / sizeof(Segment) ||
        caps[0] < p->count) return NULL;
    total = 0;
    for (i = 0; i < n; ++i) {
        cap = caps[i] - (i ? 0 : p->count);
        if (cap > (size_t)-1 / sizeof(Felt) - total) return NULL;
        total += cap;
    }
    m = calloc(1,sizeof *m);
    if (!m) return NULL;
    v = &m->core;
    v->program = p;
    v->count = n;
    v->segments = calloc(n,sizeof *v->segments);
    v->packed = calloc(n,sizeof *v->packed);
    if (total) m->pool = calloc(total,sizeof *m->pool);
    if (!v->segments || !v->packed || (total && !m->pool)) {
        cvm_compact_free(m);
        return NULL;
    }
    v->segments[0].used = p->count;
    total = 0;
    for (i = 0; i < n; ++i) {
        v->segments[i].cap = caps[i];
        cap = caps[i] - v->segments[i].used;
        if (cap) v->packed[i] = m->pool+total;
        total += cap;
    }
    return m;
}

void cvm_compact_reset(CvmCompact *m)
{
    Cvm *v = &m->core;
    size_t i, start;
    memset(&v->r,0,sizeof v->r);
    for (i = 0; i < v->count; ++i) {
        start = i ? 0 : v->program->count;
        if (v->segments[i].used > start)
            memset(v->packed[i],0,(v->segments[i].used-start)*sizeof(Felt));
        v->segments[i].used = start;
    }
}

CvmRegs cvm_compact_regs(const CvmCompact *m) { return m->core.r; }
void cvm_compact_start(CvmCompact *m, CvmRegs r) { m->core.r = r; }
void cvm_compact_require_v4(CvmCompact *m, int on) { m->core.strict_v4 = on != 0; }
void cvm_compact_assigned_only(CvmCompact *m, int on) { m->core.assigned_only = on != 0; }
size_t cvm_compact_size(const CvmCompact *m, long seg) { return cvm_size(&m->core,seg); }
CvmValue cvm_compact_read(const CvmCompact *m, CvmAddr a) { return cvm_read(&m->core,a); }

CvmError cvm_compact_write(CvmCompact *m, CvmAddr a, CvmValue x)
{
    TRY(cvm_check(&m->core,a,&x));
    cvm_put(&m->core,a,x);
    return CVM_OK;
}

CvmError cvm_compact_step(CvmCompact *m) { return cvm_step(&m->core); }

CvmError cvm_compact_run(CvmCompact *m, size_t budget, const CvmAddr *stop,
                         CvmRegs *trace, size_t *done, int fast)
{
    (void)fast;
    return cvm_run(&m->core,budget,stop,trace,done,0);
}
