#if defined(__linux__) && defined(CVM_USE_MMAP)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif
#include <sys/mman.h>
#endif
#include <stdlib.h>
#include <string.h>
#include "internal.h"

static const CvmValue empty = {0, {{{0,0,0,0}}}};

const char *cvm_error(CvmError code)
{
    static const char *const names[] = {
        "ok", "invalid_instruction", "invalid_operand", "invalid_address",
        "missing_cell", "conflicting_write", "assertion_failed", "arithmetic",
        "unsupported_extension", "resource_limit", "invalid_builtin",
        "invalid_hint", "wrong_program"
    };
    return (unsigned)code < sizeof names / sizeof *names ? names[code] : "unknown";
}

void cvm_program_free(CvmProgram *p)
{
    if (!p) return;
    free(p->plan);
    free(p->image);
    free(p);
}

CvmProgram *cvm_program(const Felt *code, size_t n)
{
    CvmProgram *p;
    size_t i;
    if (!code || n == 0 || n > (size_t)-1 / sizeof(CvmValue)) return NULL;
    p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->image = calloc(n, sizeof *p->image);
    p->plan = calloc(n, sizeof *p->plan);
    if (!p->image || !p->plan) {
        cvm_program_free(p);
        return NULL;
    }
    p->count = n;
    for (i = 0; i < n; ++i) {
        if (!felt_valid(&code[i])) {
            cvm_program_free(p);
            return NULL;
        }
        p->image[i].kind = CVM_FELT;
        p->image[i].as.f = code[i];
        /* A word can be data or an instruction. Delay faults until fetch. */
        p->plan[i].valid = !(code[i].limb[2] | code[i].limb[3]) &&
            cvm_decode(&p->plan[i].insn, code[i].limb[0], code[i].limb[1]);
    }
    cvm_prepare(p);
    return p;
}

/* Keep the owning pointer outside Segment, whose rows borrow slices.
 * C89 permits converting between a struct and its first member. */
typedef struct {
    Cvm vm;
    InstanceResult slots[CVM_RESULTS];
    PairMemo pairs;
    CvmValue *cells;
    size_t total;
    int mapped;
    long full;
} Storage;

void cvm_free(Cvm *v)
{
    Storage *space = (Storage *)v;
    if (!v) return;
    cvm_temp_release(v);
    cvm_dict_release(v);
    free(v->undo);
#ifdef MAP_ANONYMOUS
    if (space->mapped) {
        (void)munmap(space->cells,space->total*sizeof *space->cells);
        space->cells = NULL;
    }
#endif
    free(space->cells);
    free(v->segments);
    free(v);
}

/* One zeroed reservation serves all mutable cells. Each segment owns its cap
 * and segment zero only the suffix after the program. Stagger large,
 * power-of-two segments so their leading words do not all conflict in the
 * same cache sets. Returns 0 if the sum is not addressable. */
static int reservation(const CvmProgram *p, const size_t *caps, size_t n, size_t *total)
{
    size_t i, cap, limit;
    limit = (size_t)-1 / sizeof(CvmValue);
    *total = 0;
    for (i = 0; i < n; ++i) {
        cap = caps[i] - (i ? 0 : p->count);
        if (cap > limit - *total) return 0;
        *total += cap;
        if (cap >= 256) {
            if (limit - *total < 2) return 0;
            *total += 2;
        }
    }
    return 1;
}

static void slice(Cvm *v, const size_t *caps)
{
    size_t i, cap, at;
    Segment *s;
    at = 0;
    for (i = 0; i < v->count; ++i) {
        s = v->segments+i;
        s->used = i ? 0 : v->program->count;
        s->cap = caps[i];
        cap = caps[i] - s->used;
        s->data = cap ? ((Storage *)v)->cells + at : NULL;
        at += cap + (cap >= 256 ? 2 : 0);
    }
}

/* A contract frame can reserve tens of MiB but write only a few KiB.
 * A recycled heap allocation makes calloc clear the entire reservation
 * eagerly. Private anonymous pages supply the same zeroes on demand.
 * reservation() checked the product. Keep the heap path for small stores,
 * other platforms and machines that cannot create another mapping. */
static CvmValue *cells(Storage *space)
{
#ifdef MAP_ANONYMOUS
    size_t bytes = space->total*sizeof *space->cells;
    if (bytes >= (8UL << 20)) {
        void *p = mmap(NULL,bytes,PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS,-1,0);
        if (p != MAP_FAILED) {
            space->mapped = 1;
            return p;
        }
    }
#endif
    return calloc(space->total,sizeof *space->cells);
}

Cvm *cvm_new(const CvmProgram *p, const size_t *caps, size_t n, unsigned ext)
{
    Storage *space;
    size_t total;
    Cvm *v;
    if (!p || !caps || n < 2 || n > (size_t)-1 / sizeof(Segment) ||
        ext > 7 || caps[0] < p->count || !reservation(p,caps,n,&total)) return NULL;
    space = calloc(1, sizeof *space);
    if (!space) return NULL;
    v = &space->vm;
    v->results = space->slots;
    v->pairs = &space->pairs;
    v->full = &space->full;
    v->segments = calloc(n, sizeof *v->segments);
    space->total = total;
    if (total && v->segments) space->cells = cells(space);
    if (!v->segments || (total && !space->cells)) { cvm_free(v); return NULL; }
    v->program = p;
    v->count = n;
    v->extensions = ext;
    slice(v,caps);
    return v;
}

CvmError cvm_shape(Cvm *v, const CvmProgram *p, const size_t *caps)
{
    size_t total;
    if (caps[0] < p->count) return CVM_LIMIT;
    if (!reservation(p,caps,v->count,&total) ||
        total > ((Storage *)v)->total) return CVM_LIMIT;
    v->program = p;
    slice(v,caps);
    return CVM_OK;
}

CvmRegs cvm_regs(const Cvm *v) { return v->r; }
void cvm_start(Cvm *v, CvmRegs r) { v->r = r; }
void cvm_require_v4(Cvm *v, int enabled) { v->strict_v4 = enabled != 0; }
void cvm_assigned_only(Cvm *v, int enabled) { v->assigned_only = enabled != 0; }

size_t cvm_size(const Cvm *v, long seg)
{
    const Segment *s;
    if ((size_t)seg < v->count) return v->segments[seg].used;
    s = cvm_temp_segment(v,seg);
    return s ? s->used : 0;
}

/* Caller has already checked the segment index. Avoid copying a 40-byte
 * cell to answer assignment and conflict queries. Segment zero owns only
 * the suffix following the immutable image. */
static const CvmValue *existing(const Cvm *v, const Segment *s, CvmAddr a)
{
    if (a.off >= s->used) return &empty;
    if (!a.seg) {
        if (a.off < v->program->count) return v->program->image + a.off;
        a.off -= v->program->count;
    }
    return s->data + a.off;
}

CvmValue cvm_read(const Cvm *v, CvmAddr a)
{
    const Segment *s;
    if ((size_t)a.seg < v->count) return *existing(v,v->segments+a.seg,a);
    s = cvm_temp_segment(v,a.seg);
    return s ? *existing(v,s,a) : empty;
}

static int same_felt(const CvmValue *x, const CvmValue *y)
{
    return !((x->as.f.limb[0] ^ y->as.f.limb[0]) |
             (x->as.f.limb[1] ^ y->as.f.limb[1]) |
             (x->as.f.limb[2] ^ y->as.f.limb[2]) |
             (x->as.f.limb[3] ^ y->as.f.limb[3]));
}

int cvm_equal(const CvmValue *x, const CvmValue *y)
{
    if (x->kind != y->kind) return 0;
    if (x->kind == CVM_PTR) return SAME(x->as.p, y->as.p);
    if (x->kind == CVM_EMPTY) return 1;
    return same_felt(x,y);
}

/* The check-only and writing callers have a constant fresh parameter.
 * Specializing here keeps the reservation and address live to commit. */
#ifdef __GNUC__
__attribute__((always_inline)) __inline__
#endif
static CvmError check(const Cvm *v, CvmAddr a, const CvmValue *x, Segment **fresh)
{
    const CvmValue *prev;
    Segment *s;
    s = (size_t)a.seg < v->count ? v->segments+a.seg : cvm_temp_segment(v,a.seg);
    if (!s) return CVM_ADDRESS;
    prev = existing(v,s,a);
    if (v->assigned_only && !prev->kind) return CVM_MISSING;
    if (a.off >= s->cap) return FULL(v,a.seg);
    /* A nonnegative integer below 2^251 is already canonical. */
    if (x->kind != CVM_PTR && (x->kind != CVM_FELT ||
        ((x->as.f.limb[3] >> 59) && !felt_valid(&x->as.f))))
        return CVM_OPERAND;
    if (s->builtin) {
        TRY(cvm_validate_value(s->builtin,x));
        if (v->sign_at_write && !prev->kind) TRY(cvm_signed(v,a,x));
    }
    /* Check a repeated felt directly, avoiding an out-of-line equality
     * call on the public write path. Keep pointer handling separate. */
    if (prev->kind == CVM_FELT)
        return x->kind == CVM_FELT && same_felt(prev,x) ? CVM_OK : CVM_CONFLICT;
    if (prev->kind)
        return cvm_equal(prev,x) ? CVM_OK : CVM_CONFLICT;
    if (fresh) *fresh = s;
    return CVM_OK;
}

/* When check says CVM_LIMIT nothing is written yet, so the whole of it can be done
 * again if the segment grows. These are the last calls of the functions
 * below, which so save no register for them: only a write behind the end pays.
 * No program that a compiler wrote comes here, except where a limit is too low. */
static int room(const Cvm *v, CvmAddr a)
{
    return v->grow && v->grow(v->grow_context,a.seg,a.off);
}

CVM_COLD
static CvmError check_again(const Cvm *v, CvmAddr a, const CvmValue *x)
{
    return room(v,a) ? cvm_check(v,a,x) : CVM_LIMIT;
}

/* changes is NULL for a write that needs no undo record. */
CVM_COLD
static CvmError write_again(Cvm *v, CvmAddr a, const CvmValue *x,
                            size_t *changes, size_t limit)
{
    if (!room(v,a)) return CVM_LIMIT;
    return changes ? cvm_write_gate(v,a,x,changes,limit) : cvm_write_ref(v,a,x);
}

CvmError cvm_check(const Cvm *v, CvmAddr a, const CvmValue *x)
{
    CvmError err = check(v,a,x,NULL);
    return err == CVM_LIMIT ? check_again(v,a,x) : err;
}

/* Called only after checking all proposed writes, including aliases. */
static void put(Cvm *v, CvmAddr a, const CvmValue *x)
{
    Segment *s = a.seg < 0 ? cvm_temp_segment(v,a.seg) : v->segments+a.seg;
    if (a.off >= s->used) s->used = a.off + 1;
    if (!a.seg) {
        if (a.off < v->program->count) return;
        a.off -= v->program->count;
    }
    s->data[a.off] = *x;
}

void cvm_put(Cvm *v, CvmAddr a, CvmValue x)
{
    put(v,a,&x);
}

/* A checked fresh address is already resolved, even in a temporary
 * segment or the program suffix. A cell inside the image cannot be fresh. */
static void commit_fresh(Cvm *v, Segment *s, CvmAddr a, const CvmValue *x)
{
    if (a.off >= s->used) s->used = a.off+1;
    if (!a.seg) a.off -= v->program->count;
    s->data[a.off] = *x;
}

CvmError cvm_write_ref(Cvm *v, CvmAddr a, const CvmValue *x)
{
    Segment *fresh = NULL;
    CvmError err = check(v,a,x,&fresh);
    if (err) return err == CVM_LIMIT ? write_again(v,a,x,NULL,0) : err;
    if (fresh) commit_fresh(v,fresh,a,x);
    return CVM_OK;
}

/* Only a newly assigned circuit cell needs an undo record. Save its
 * logical address and old segment extent before publishing the value. */
CvmError cvm_write_gate(Cvm *v, CvmAddr a, const CvmValue *x,
                        size_t *changes, size_t limit)
{
    Segment *fresh = NULL;
    CvmUndo *undo;
    CvmError err = check(v,a,x,&fresh);
    if (err) return err == CVM_LIMIT ? write_again(v,a,x,changes,limit) : err;
    if (!fresh) return CVM_OK;
    if (*changes >= limit) return FULL(v,CVM_FULL_GATES);
    undo = v->undo + (*changes)++;
    undo->addr = a;
    undo->used = fresh->used;
    commit_fresh(v,fresh,a,x);
    return CVM_OK;
}

CvmError cvm_write(Cvm *v, CvmAddr a, CvmValue x)
{
    Segment *s;
    /* At or beyond used, existing() is always empty. For a plain
     * positive segment there is no program prefix or validation rule.
     * Keep every error and every possible alias on the checked path. */
    if (a.seg > 0 && (size_t)a.seg < v->count && !v->assigned_only) {
        s = v->segments+a.seg;
        if (!s->builtin && a.off >= s->used && a.off < s->cap &&
            (x.kind == CVM_PTR || (x.kind == CVM_FELT && !(x.as.f.limb[3] >> 59)))) {
            s->data[a.off] = x;
            s->used = a.off+1;
            return CVM_OK;
        }
    }
    return cvm_write_ref(v,a,&x);
}

static void reset(Cvm *v, size_t first_plain, size_t plain_cells)
{
    size_t i, initial;
    Segment *s;
    memset(&v->r,0,sizeof v->r);
    v->excluded_arc = 0;
    v->constant_next.seg = 0;
    v->constant_next.off = 0;
    if (v->temps) cvm_temp_reset(v);
    cvm_dict_clear(v);
    v->point_index = 0;
    v->blakes = 0;
    v->sign_at_write = v->hint_failed = 0;
    v->pairs_signed = NULL;
    v->signed_count = 0;
    v->pairs->valid = 0;
    v->pairs->prefix.valid = 0;
    for (i = 0; i < CVM_RESULTS; ++i) v->results[i].kind = CVM_NONE;
    for (i = 0; i < v->count; ++i) {
        s = v->segments+i;
        /* Only an embedding machine changes its layout between calls.
         * Plain segments may have been narrowed, even to zero. Builtin
         * capacities never change mid-call. Clear arena headers too. */
        if (plain_cells && i >= 2) {
            if (i >= first_plain && s->cap != plain_cells) s->cap = plain_cells;
            s->builtin = CVM_NONE;
            s->arena_info = 0;
        }
        /* Keep untouched reservations read-only. Unused ECDSA segments
         * may still have registered signatures that must be dropped. */
        if (!s->used && !s->signatures && !s->signature_count) continue;
        initial = i == 0 ? v->program->count : s->builtin == CVM_ARENA ? 3 : 0;
        if (s->used > initial)
            memset(s->data + (i ? initial : 0),0,(s->used-initial)*sizeof *s->data);
        s->used = initial;
        s->signatures = NULL;
        s->signature_count = 0;
    }
}

void cvm_reset(Cvm *v)
{
    reset(v,0,0);
}

void cvm_clear(Cvm *v, size_t first_plain, size_t plain_cells)
{
    reset(v,first_plain,plain_cells);
}

CvmError cvm_attach(Cvm *v, const CvmModule *m)
{
    size_t i;
    if (m) {
        if (!m->dispatch || !m->image || m->count != v->program->count)
            return CVM_IDENTITY;
        for (i = 0; i < m->count; ++i)
            if (memcmp(m->image+i,&v->program->image[i].as.f,sizeof(Felt)))
                return CVM_IDENTITY;
    }
    v->module = m;
    return CVM_OK;
}
