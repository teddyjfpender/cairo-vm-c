/* The VM keeps all segments in one block, where AddressSanitizer cannot see
 * a step from one segment into the next. Only for fuzzing, give each segment
 * a block of its own. The Makefile renames the four functions of store.c. */
#include "input.h"
#include "internal.h"
#include "touch.h"

Cvm *packed_new(const CvmProgram *p, const size_t *caps, size_t n, unsigned ext);
CvmError packed_shape(Cvm *v, const CvmProgram *p, const size_t *caps);
void packed_clear(Cvm *v, size_t first_plain, size_t plain_cells);
void packed_free(Cvm *v);

/* The blocks of each living VM. A call may narrow Segment.cap later. */
typedef struct Blocks Blocks;
typedef struct { CvmValue *data; size_t cap, before; } Block;
struct Blocks { Blocks *next; const Cvm *vm; Block at[1]; };
static Blocks *all;
extern size_t guard_used[8];
size_t guard_used[8];           /* cells of the first segments of the last VM, for legacy.c */

static Blocks **find(const Cvm *v)
{
    Blocks **b;
    for (b = &all; *b && (*b)->vm != v; b = &(*b)->next) {}
    PROMISE(*b,"the VM is alive");
    return b;
}

/* One block for each segment. A block that is empty and has the right size
 * already stays, as making new ones takes most of the time of an input. */
static int renew(Cvm *v, const size_t *caps)
{
    Block *b;
    size_t i, cap, before;
    int ok;
    ok = 1;
    before = 0;
    for (i = 0; i < v->count; ++i) {
        b = (*find(v))->at+i;
        cap = caps[i]-v->segments[i].used;
        if (cap != b->cap) {
            free(b->data);
            b->data = cap ? calloc(cap,sizeof(CvmValue)) : NULL;
            if (cap && !b->data) ok = cap = 0;
            b->cap = cap;
        }
        b->before = before;
        before += b->cap;
        v->segments[i].data = b->data;
    }
    return ok;
}

size_t cvm_cells_before(const Cvm *v, const Segment *s)
{
    return (*find(v))->at[s-v->segments].before;
}

void cvm_free(Cvm *v)
{
    Blocks **at, *b;
    size_t i;
    if (!v) return;
    at = find(v);
    b = *at;
    *at = b->next;
    for (i = 0; i < v->count; ++i) free(b->at[i].data);
    free(b);
    packed_free(v);
}

Cvm *cvm_new(const CvmProgram *p, const size_t *caps, size_t n, unsigned ext)
{
    Blocks *b;
    Cvm *v;
    v = packed_new(p,caps,n,ext);
    if (!v) return NULL;
    b = calloc(1,sizeof *b+n*sizeof *b->at);
    if (!b) { packed_free(v); return NULL; }
    b->vm = v;
    b->next = all;
    all = b;
    if (!renew(v,caps)) { cvm_free(v); return NULL; }
    return v;
}

CvmError cvm_shape(Cvm *v, const CvmProgram *p, const size_t *caps)
{
    TRY(packed_shape(v,p,caps));
    return renew(v,caps) ? CVM_OK : CVM_LIMIT;
}

/* The next call may keep the blocks, or new ones would hide what this one left
 * behind. So look for it now: cells, sizes, and what a segment was for. */
void cvm_clear(Cvm *v, size_t first_plain, size_t plain_cells)
{
    const Segment *s;
    const Block *b;
    size_t i, j, code;
    for (i = 0; i < 8; ++i) guard_used[i] = i < v->count ? v->segments[i].used : 0;
    packed_clear(v,first_plain,plain_cells);
    b = (*find(v))->at;
    for (i = 0; i < v->count; ++i) {
        s = v->segments+i;
        code = i ? 0 : v->program->count;
        for (j = 0; j < b[i].cap; ++j)
            PROMISE(!b[i].data[j].kind,"a used machine is empty again");
        PROMISE(s->used == code,"a used segment is empty again");
        PROMISE(s->cap == code+b[i].cap,"a narrowed segment is wide again");
        PROMISE(!s->builtin && !s->arena_info && !s->signatures && !s->signature_count,
                "a segment is plain again");
    }
    PROMISE(!v->blakes && !v->point_index && !v->excluded_arc && !v->constant_next.seg &&
            !v->pairs->valid && !v->pairs->prefix.valid && !v->sign_at_write &&
            !v->pairs_signed && !v->signed_count && !v->hint_failed,"nothing is remembered");
}
