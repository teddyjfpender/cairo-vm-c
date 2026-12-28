/* The BLAKE2s instruction. blake.c holds the hash itself. */
#include <string.h>
#include "internal.h"
#include "blake.h"

#if defined(CVM_USE_SIMD) && defined(__AVX2__)
#include <immintrin.h>
#define PACKED_WORDS
typedef CvmWord Limbs __attribute__((vector_size(32)));
#endif

static CvmError word(const CvmValue *x, unsigned *out)
{
    if (!x->kind) return CVM_MISSING;
    if (x->kind != CVM_FELT || !FITS_WORD(x->as.f) ||
        x->as.f.limb[0] > UINT_MAX) return CVM_OPERAND;
    *out = (unsigned)x->as.f.limb[0];
    return CVM_OK;
}

#ifdef PACKED_WORDS
__attribute__((noinline))
#endif
static CvmError load(const Cvm *vm, CvmAddr a, unsigned *out, unsigned n)
{
    unsigned i;
    CvmValue x;
    /* readWords observes the first bad lane before later addresses. */
    for (i = 0; i < n; ++i) {
        x = cvm_read(vm,a);
        TRY(word(&x,out+i));
        if (i+1 < n) {
            if (a.off == ULONG_MAX) return CVM_ADDRESS;
            ++a.off;
        }
    }
    return CVM_OK;
}

/* Validate and pack a contiguous span once. If a non-felt follows an
 * oversized word, the earlier word still decides the error. For unusual
 * segments or short spans, load interleaves address and value checks.
 * Leave that slow path out of line to unroll both fixed-size packs. */
#ifdef PACKED_WORDS
__attribute__((always_inline)) __inline__
#endif
static CvmError gather(const Cvm *v, const CvmValue *p, unsigned *out, unsigned n)
{
    const CvmValue *cell;
    const Segment *s;
    size_t i;
#ifdef PACKED_WORDS
    Limbs any, x0, x1, x2, x3;
#else
    CvmWord bad;
#endif

    if (p->kind != CVM_PTR) return CVM_OPERAND;
    if (!p->as.p.seg || (size_t)p->as.p.seg >= v->count) return load(v,p->as.p,out,n);
    s = v->segments + p->as.p.seg;
    if (p->as.p.off > s->used || s->used - p->as.p.off < n) return load(v,p->as.p,out,n);
    cell = s->data + p->as.p.off;
#ifdef PACKED_WORDS
    /* n is 8 or 16. Inspect the tags before the union. OR all four
     * limbs at once and extract just the low word from each felt.
     * A tag mismatch uses load to resolve the first error in order. */
    memset(&any,0,sizeof any);
    for (i = 0; i < n; i += 4) {
        if (cell[i].kind != CVM_FELT || cell[i+1].kind != CVM_FELT ||
            cell[i+2].kind != CVM_FELT || cell[i+3].kind != CVM_FELT)
            return load(v,p->as.p,out,n);
        memcpy(&x0,&cell[i].as.f,sizeof x0);
        memcpy(&x1,&cell[i+1].as.f,sizeof x1);
        memcpy(&x2,&cell[i+2].as.f,sizeof x2);
        memcpy(&x3,&cell[i+3].as.f,sizeof x3);
        any |= x0 | x1 | x2 | x3;
        out[i] = (unsigned)x0[0];
        out[i+1] = (unsigned)x1[0];
        out[i+2] = (unsigned)x2[0];
        out[i+3] = (unsigned)x3[0];
    }
    return _mm256_testz_si256((__m256i)any,_mm256_set_epi64x(-1,-1,-1,~(long)UINT_MAX))
        ? CVM_OK : CVM_OPERAND;
#else
    bad = 0;
    for (i = 0; i < n; ++i) {
        if (cell[i].kind != CVM_FELT)
            return (bad || cell[i].kind) ? CVM_OPERAND : CVM_MISSING;
        bad |= cell[i].as.f.limb[1] |
            cell[i].as.f.limb[2] | cell[i].as.f.limb[3] | (cell[i].as.f.limb[0] >> 32);
        out[i] = (unsigned)cell[i].as.f.limb[0];
    }
    return bad ? CVM_OPERAND : CVM_OK;
#endif
}

/* The words of a digest are all canonical felts. On an ordinary
 * in-bounds segment, cvm_check then reduces to a presence check for
 * assigned replay and an equality check for each occupied slot.
 * Preserve their order, including a conflict before a missing cell. */
static CvmError check_words(const Segment *s, CvmWord off, const unsigned h[8],
                            int assigned)
{
    const CvmValue *x;
    unsigned i;

    for (i = 0; i < 8; ++i, ++off) {
        if (off >= s->used) return assigned ? CVM_MISSING : CVM_OK;
        x = s->data+off;
        if (!x->kind) {
            if (assigned) return CVM_MISSING;
        } else if (x->kind != CVM_FELT || !FITS_WORD(x->as.f) ||
                   x->as.f.limb[0] != h[i]) return CVM_CONFLICT;
    }
    return CVM_OK;
}

static CvmError proposed(const Cvm *vm, CvmAddr a, const unsigned h[8])
{
    CvmValue x;
    const Felt zero = {{0,0,0,0}};
    int i;

    x.kind = CVM_FELT;
    x.as.f = zero;
    for (i = 0; i < 8; ++i, ++a.off) {
        x.as.f.limb[0] = h[i];
        TRY(cvm_check(vm,a,&x));
    }
    return CVM_OK;
}

static void write_words(CvmValue *cell, const unsigned h[8])
{
    int i;
#ifdef PACKED_WORDS
    Limbs v = {0};

    for (i = 0; i < 8; ++i) {
        v[0] = h[i];
        cell[i].kind = CVM_FELT;
        memcpy(&cell[i].as.f,&v,sizeof v);
    }
#else
    for (i = 0; i < 8; ++i) {
        cell[i].kind = CVM_FELT;
        cell[i].as.f.limb[0] = h[i];
        cell[i].as.f.limb[1] = cell[i].as.f.limb[2] = cell[i].as.f.limb[3] = 0;
    }
#endif
}

/* Read the three stack operands by reference. Decoding ensures that a
 * BLAKE instruction uses only AP/FP addresses, advances PC by one, and
 * either preserves AP or increments it. cvm_operands_at has already
 * resolved every offset (including overflow) before any operand read.
 * A missing operand preempts even an invalid counter or pointer. */
CvmError cvm_blake_step(Cvm *v, const CvmInsn *d, const CvmAddr a[3])
{
    const Segment *stack;
    const CvmValue *x, *y, *z, *p;
    Segment *s;
    CvmValue value;
    CvmAddr dst;
    const Felt zero = {{0,0,0,0}};
    unsigned h[8], m[16], counter;
    int i;

    stack = v->segments+1;
    if (a[0].off >= stack->used || a[1].off >= stack->used ||
        a[2].off >= stack->used) return CVM_MISSING;
    x = stack->data+a[0].off;
    y = stack->data+a[1].off;
    z = stack->data+a[2].off;
    if (!x->kind || !y->kind) return CVM_MISSING;
    TRY(word(z,&counter));
    TRY(gather(v,x,h,8));
    TRY(gather(v,y,m,16));
    if (v->r.ap >= stack->used) return CVM_MISSING;
    p = stack->data+v->r.ap;
    if (!p->kind) return CVM_MISSING;
    if (p->kind != CVM_PTR) return CVM_OPERAND;
    dst = p->as.p;
    if (dst.off > ULONG_MAX - 7) return CVM_ADDRESS;

    cvm_blake_compress(h,h,m,counter,d->ext == 2);
    s = dst.seg > 0 && (size_t)dst.seg < v->count ? v->segments + dst.seg : NULL;
    if (s && !s->builtin && dst.off < s->cap && s->cap-dst.off >= 8) {
        if (dst.off < s->used || v->assigned_only)
            TRY(check_words(s,dst.off,h,v->assigned_only));
    } else {
        s = NULL;
        TRY(proposed(v,dst,h));
    }
    /* Check all writes before finish, and finish before committing any
     * write. The AP read above also proves that AP + 1 fits. */
    if (v->r.pc.off == ULONG_MAX) return CVM_ADDRESS;
    /* Assigned replay checked presence and equality of all eight words
     * above. Keep memory physically read-only too, so the SNOS encoder
     * can visit the frozen assignment concurrently with replay. */
    if (s && !v->assigned_only) {
        write_words(s->data+dst.off,h);
        if (s->used < dst.off + 8) s->used = dst.off + 8;
    } else if (!v->assigned_only) {
        value.kind = CVM_FELT;
        value.as.f = zero;
        for (i = 0; i < 8; ++i, ++dst.off) {
            value.as.f.limb[0] = h[i];
            cvm_put(v,dst,value);
        }
    }
    ++v->blakes;
    ++v->r.pc.off;
    v->r.ap += d->ap == 2;
    return CVM_OK;
}

#if defined(CVM_BLAKE_WIDTH) && CVM_BLAKE_WIDTH >= 8
/* Complete the last of n validated chain entries, using the previous
 * digest when available. The first entry holds its own initial state. */
static void chain_step(CvmBlakeBlocks *blocks, int n)
{
    int i = n-1;

    cvm_blake_compress(blocks->h[i],blocks->h[i ? i-1 : 0],
                       blocks->m[i],blocks->count[i],blocks->final[i] != 0);
}

/* A prefix of independent compressions or a chain of dependent ones.
 * Writes append to a single ordinary segment, in disjoint intervals.
 * All reads must be live at entry except an exact eight-word read of
 * the preceding digest, which the sequential path forwards directly.
 * A hole, an invalid lane or any other dependency ends the prefix.
 * The caller retries that next step with exactly the committed state.
 * Only used inside the immutable image and without tracing. */
size_t cvm_blake_run(Cvm *v, size_t budget, const CvmAddr *stop,
                     const CvmHints *hints)
{
    CvmBlakeBlocks blocks;
    const Segment *stack;
    const CvmValue *p, *state, *prior;
    const Plan *plan;
    const CvmInsn *d;
    CvmRegs r;
    Segment *out;
    size_t pc, off, x, y, z;
    int i, n, chain;

    if (v->module || v->assigned_only || v->r.fp > ULONG_MAX/2) return 0;
    r = v->r;
    pc = r.pc.off;
    if (budget > v->program->count-pc) budget = v->program->count-pc;
    if (stop && !stop->seg && stop->off >= pc && stop->off-pc < budget) budget = stop->off-pc;
    if (budget < CVM_BLAKE_MIN) return 0;
    if (budget > CVM_BLAKE_WIDTH) budget = CVM_BLAKE_WIDTH;
    stack = v->segments+1;
    plan = v->program->plan+pc;
    out = NULL;
    prior = NULL;
    chain = 0;
    off = 0;
    for (n = 0; (size_t)n < budget; ++n) {
        /* Entry hints have already run. Stop before every later hint. */
        if (hints && n && hints->ops[pc+n] == OP_HINT) break;
        d = &plan[n].insn;
        if (!plan[n].valid || (d->ext != 1 && d->ext != 2) ||
            !(v->extensions & d->ext) || r.ap >= stack->used ||
            (v->strict_v4 && !cvm_supported(d))) break;
        p = stack->data+r.ap;
        if (p->kind != CVM_PTR || p->as.p.seg <= 0 || (size_t)p->as.p.seg >= v->count)
            break;
        if (!n) {
            out = v->segments+p->as.p.seg;
            off = p->as.p.off;
            if (out->builtin || off < out->used) break;
        } else if (v->segments+p->as.p.seg != out || p->as.p.off != off) break;
        if (off >= out->cap || out->cap-off < 8) break;
        /* Decode admits only AP/FP addressing. FP is bounded at entry
         * and AP indexes the stack. The signed 16-bit offsets cannot
         * overflow upward. Underflow exceeds every stack reservation. */
        x = (d->op0_fp ? r.fp : r.ap) + (size_t)d->op0;
        y = (d->source == 2 ? r.fp : r.ap) + (size_t)d->op1;
        z = (d->dst_fp ? r.fp : r.ap) + (size_t)d->dst;
        if (x >= stack->used || y >= stack->used || z >= stack->used) break;
        if (word(stack->data+z,blocks.count+n)) break;
        state = stack->data+x;
        if (n && state->kind == CVM_PTR && state->as.p.seg == p->as.p.seg &&
            state->as.p.off == off-8) {
            /* A chain can start only at lane one, never midway through
             * an independent batch. No write has become visible yet. */
            if (!chain && n != 1) break;
            chain = 1;
        } else {
            if (chain) break;
            if (state == prior)
                memcpy(blocks.h[n],blocks.h[n-1],sizeof blocks.h[n]);
            else if (gather(v,state,blocks.h[n],8)) break;
        }
        if (gather(v,stack->data+y,blocks.m[n],16)) break;
        /* Interleave chain compression with operand gathering. Once
         * lane n has validated, the previous lane is ready to hash.
         * Only scratch state changes until the entire prefix commits. */
        if (chain) chain_step(&blocks,n);
        prior = state;
        blocks.final[n] = d->ext == 2 ? ~0U : 0;
        off += 8;
        r.ap += d->ap == 2;
        ++r.pc.off;
    }
    if (!n) return 0;
    /* This also handles a failed message read in lane one, where
     * its state refers to the prior digest but only lane zero validated. */
    if (chain) chain_step(&blocks,n);
    else cvm_blake_blocks(&blocks,n);
    for (i = 0; i < n; ++i)
        write_words(out->data + (off-8*(n-i)),blocks.h[i]);
    out->used = off;
    v->r = r;
    v->blakes += n;
    return (size_t)n;
}
#endif
