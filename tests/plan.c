/* Test-only view of the internal decoder. The production ABI stays opaque.
 * Never execute a row or recompute its operation byte here. */
#include "internal.h"

typedef struct {
    CvmWord hints, valid, kind, plain, live, argument;
} AuditRow;

/* Repack the decoded fields, including signed offset bias and the
 * extension bit in limb one. Assert that the raw word did not change. */
static int same_instruction(const CvmInsn *d, const Felt *word)
{
    CvmWord flags, packed;
    if (d->dst_fp > 1 || d->op0_fp > 1 || d->source > 7 ||
        d->res > 3 || d->pc > 7 || d->ap > 3 || d->opcode > 7 || d->ext > 3)
        return 0;
    flags = d->dst_fp | d->op0_fp << 1 | d->source << 2 | d->res << 5 |
        d->pc << 7 | d->ap << 10 | d->opcode << 12 | (d->ext & 1) << 15;
    packed = (CvmWord)(d->dst + 32768) | (CvmWord)(d->op0 + 32768) << 16 |
        (CvmWord)(d->op1 + 32768) << 32 | flags << 48;
    return word->limb[0] == packed && word->limb[1] == (CvmWord)(d->ext >> 1) &&
        !word->limb[2] && !word->limb[3];
}

int inspect_plan(const CvmProgram *p, const CvmHints *h, const CvmHints *empty,
                 AuditRow *out, size_t n)
{
    const Plan *z;
    size_t i;
    if (!p || !h || !empty || !out || n != p->count || h->program != p ||
        empty->program != p || h->bounds[0] || empty->bounds[n] ||
        h->ops[n] != CVM_PLAIN || empty->ops[n] != CVM_PLAIN) return 0;
    for (i = 0; i < n; ++i) {
        z = p->plan+i;
        if (z->valid && !same_instruction(&z->insn,&p->image[i].as.f)) return 0;
        out[i].hints = h->bounds[i+1] - h->bounds[i];
        out[i].valid = z->valid;
        out[i].kind = z->kind;
        out[i].plain = empty->ops[i];
        out[i].live = h->ops[i];
        out[i].argument = z->argument;
    }
    return 1;
}

/* Consecutive hints at a single PC have separate tags. The index and
 * decoded kind must still refer to the original immutable hint. */
typedef struct {
    CvmWord pc, kind, tag;
} AuditHint;

int inspect_tags(const CvmHints *h, AuditHint *out, size_t n)
{
    size_t i;
    if (!h || !out || !h->program || h->bounds[h->program->count] != n)
        return 0;
    for (i = 0; i < n; ++i) {
        out[i].pc = h->hints[i].pc;
        out[i].kind = h->hints[i].kind;
        out[i].tag = h->direct[i];
    }
    return 1;
}
