/* Restricted CairoVM.Relocation.Transfer: total, pointer-only rules staged
 * after execution. The hot path on ordinary segments needs no rule lookup. */
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "temporary.h"

typedef struct CvmTemps {
    size_t count;
    Segment *rows;
    CvmAddr *flat;
    CvmUndo *undo;
} Temps;

Segment *cvm_temp_segment(const Cvm *v, long seg)
{
    size_t i;
    if (seg >= 0) return NULL;
    i = (size_t)(-(seg+1)); /* LONG_MIN is valid input. */
    return i < v->temp_count ? v->temps->rows+i : NULL;
}

CVM_COLD
void cvm_temp_release(Cvm *v)
{
    Temps *t;
    size_t i;
    t = v->temps;
    if (!t) return;
    if (t->rows)
        for (i = 0; i < t->count; ++i) free(t->rows[i].data);
    free(t->rows);
    free(t->flat);
    free(t->undo);
    free(t);
    v->temps = NULL;
    v->temp_count = 0;
}

void cvm_temp_reset(Cvm *v)
{
    size_t i;
    Segment *s;
    v->temp_count = v->temps->count;
    for (i = 0; i < v->temp_count; ++i) {
        s = v->temps->rows+i;
        if (s->used) memset(s->data,0,s->used*sizeof *s->data);
        s->used = 0;
    }
}

CVM_COLD
CvmError cvm_temp_reserve(Cvm *v, const size_t *caps, size_t n)
{
    size_t i, total;
    Temps *t;
    if (!v || !caps || !n || v->temps) return CVM_OPERAND;
    if (n > (size_t)-1/sizeof(Segment)) return CVM_LIMIT;
    total = 0;
    for (i = 0; i < n; ++i) {
        if (caps[i] > (size_t)-1/sizeof(CvmValue)-total) return CVM_LIMIT;
        total += caps[i];
    }
    v->temps = t = calloc(1,sizeof *t);
    if (!t) return CVM_LIMIT;
    t->count = n;
    t->rows = calloc(n,sizeof *t->rows);
    t->flat = malloc(n*sizeof *t->flat);
    if (total) t->undo = calloc(total,sizeof *t->undo);
    if (!t->rows || !t->flat || (total && !t->undo)) goto fail;
    for (i = 0; i < n; ++i) {
        t->rows[i].cap = caps[i];
        if (!caps[i]) continue;
        t->rows[i].data = calloc(caps[i],sizeof(CvmValue));
        if (!t->rows[i].data) goto fail;
    }
    v->temp_count = n;
    return CVM_OK;
fail:
    cvm_temp_release(v);
    return CVM_LIMIT;
}

static CvmError resolve(const Cvm *v, CvmAddr *a)
{
    CvmAddr dst;
    size_t i;
    if (a->seg >= 0) return CVM_OK;
    i = (size_t)(-(a->seg+1));
    if (i >= v->temp_count) return CVM_ADDRESS;
    dst = v->temps->flat[i];
    if (a->off > ULONG_MAX-dst.off) return CVM_ADDRESS;
    a->off += dst.off;
    a->seg = dst.seg;
    return CVM_OK;
}

/* Mark the current chain with -1, unvisited with 0. Real destinations
 * have positive segment numbers. Path compression bounds work by O(n). */
CVM_COLD
static CvmError flatten(Cvm *v, const CvmAddr *dst, size_t n)
{
    size_t i, j, k;
    CvmAddr *flat, a;
    const Segment *s;
    flat = v->temps->flat;
    memset(flat,0,n*sizeof *flat);
    for (i = 0; i < n; ++i) {
        if (flat[i].seg) continue;
        j = i;
        while (!flat[j].seg) {
            flat[j].seg = -1;
            flat[j].off = dst[j].off;
            if (dst[j].seg >= 0) {
                if (!dst[j].seg || (size_t)dst[j].seg >= v->count) return CVM_ADDRESS;
                s = v->segments+dst[j].seg;
                if (s->builtin || s->arena_info) return CVM_BUILTIN;
                flat[j] = dst[j];
                break;
            }
            k = (size_t)(-(dst[j].seg+1));
            if (k >= n) return CVM_ADDRESS;
            j = k;
        }
        if (flat[j].seg < 0) return CVM_ADDRESS;
        /* Compute the sum before filling each suffix, then subtract
         * nonnegative edges. No unchecked partial sum can wrap. */
        a = flat[j];
        for (k = i; k != j; k = (size_t)(-(dst[k].seg+1))) {
            if (dst[k].off > ULONG_MAX-a.off) return CVM_ADDRESS;
            a.off += dst[k].off;
        }
        for (k = i; k != j; k = (size_t)(-(dst[k].seg+1))) {
            flat[k] = a;
            a.off -= dst[k].off;
        }
    }
    for (i = 0; i < n; ++i) {
        s = v->temps->rows+i;
        if (s->used > ULONG_MAX-flat[i].off) return CVM_ADDRESS;
        if (s->used && flat[i].off+s->used > v->segments[flat[i].seg].cap)
            return CVM_LIMIT;
    }
    return CVM_OK;
}

/* First validate every permanent pointer, even those outside the targets.
 * The commit pass can then rewrite in place without another failure mode. */
typedef struct {
    size_t begin, end;
} PointerSpan;

static CvmError pointers(Cvm *v, size_t begin, size_t end, PointerSpan *pending)
{
    CvmAddr a;
    Segment *s;
    size_t i, j, n;
    int found;
    for (i = begin; i < end; ++i) {
        found = 0;
        s = v->segments+i;
        n = s->used - (i ? 0 : v->program->count);
        for (j = 0; j < n; ++j) {
            if (s->data[j].kind != CVM_PTR || s->data[j].as.p.seg >= 0) continue;
            a = s->data[j].as.p;
            TRY(resolve(v,&a));
            found = 1;
            if (!pending) s->data[j].as.p = a;
        }
        if (pending && found) {
            if (i < pending->begin) pending->begin = i;
            pending->end = i+1;
        }
    }
    return CVM_OK;
}

/* Compare AFTER translating both operands. Two different raw pointers
 * can become equal. Log only fresh cells, never an equal duplicate. */
static CvmError move_cells(Cvm *v, size_t *used)
{
    CvmAddr a;
    CvmValue x, old;
    CvmUndo *u;
    Segment *s, *to;
    size_t i, j;
    for (i = v->temp_count; i-- > 0;) {
        s = v->temps->rows+i;
        a = v->temps->flat[i];
        to = v->segments+a.seg;
        for (j = 0; j < s->used; ++j, ++a.off) {
            x = s->data[j];
            if (!x.kind) continue;
            if (x.kind == CVM_PTR) TRY(resolve(v,&x.as.p));
            old = to->data[a.off];
            if (old.kind) {
                if (old.kind == CVM_PTR) TRY(resolve(v,&old.as.p));
                if (!cvm_equal(&old,&x)) return CVM_CONFLICT;
                continue;
            }
            u = v->temps->undo + (*used)++;
            u->addr = a;
            u->used = to->used;
            to->data[a.off] = x;
            if (to->used <= a.off) to->used = a.off+1;
        }
    }
    return CVM_OK;
}

CVM_COLD
CvmError cvm_temp_finish(Cvm *v, const CvmAddr *dst, size_t n)
{
    size_t used;
    CvmError err;
    PointerSpan pending;
    CvmUndo *u;
    Segment *s;
    if (!v || !dst || !n || n != v->temp_count || v->assigned_only)
        return CVM_OPERAND;
    TRY(flatten(v,dst,n));
    pending.begin = v->count;
    pending.end = 0;
    TRY(pointers(v,0,v->count,&pending));
    used = 0;
    err = move_cells(v,&used);
    if (err) {
        while (used) {
            u = v->temps->undo + --used;
            s = v->segments+u->addr.seg;
            memset(s->data+u->addr.off,0,sizeof *s->data);
            s->used = u->used;
        }
        return err;
    }
    /* Only old cells can still contain negative pointers. Preflight
     * identifies the smallest segment interval containing all of them.
     * move_cells installs only resolved pointers and cannot change old
     * bindings. No callbacks intervene. An empty interval costs no scan. */
    if (pending.begin < pending.end)
        (void)pointers(v,pending.begin,pending.end,NULL);
    v->temp_count = 0;
    return CVM_OK;
}
