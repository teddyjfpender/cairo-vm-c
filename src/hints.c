#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "hints.h"
#include "extra.h"
#include "circuit.h"

void cvm_hints_free(CvmHints *h)
{
    if (!h) return;
    free(h->hints);
    free(h->bounds);
    free(h);
}

/* A malformed operand disables only the shortcut. Leave diagnostics and
 * their order to cvm_hint when the corresponding PC is actually reached. */
static int simple_ref(CvmRef r)
{
    return (unsigned)r.fp <= 1 && (unsigned)r.offset+32768U <= 65535U;
}

static unsigned char prepare_direct(const CvmHint *h)
{
    int i, inputs;
    const CvmExpr *e;
    const Felt *b;
    switch (h->kind) {
    case CVM_LT: case CVM_LE: case CVM_LE_ADDR:
        break;
    case CVM_SPLIT: case CVM_DIVMOD: case CVM_WIDE:
        if (!simple_ref(h->out[1])) return 0;
        break;
    default: return 0;
    }
    if (!simple_ref(h->out[0])) return 0;
    inputs = h->kind == CVM_SPLIT ? 3 : 2;
    for (i = 0; i < inputs; ++i) {
        e = h->args+i;
        if (e->kind == CVM_IMM) {
            if (!felt_valid(&e->imm)) return 0;
        } else if (e->kind != CVM_DEREF || !simple_ref(e->a)) return 0;
    }
    /* Match all four limbs before omitting a runtime operand read. */
    e = h->args+1;
    if (e->kind == CVM_IMM) {
        b = &e->imm;
        if (!b->limb[0] && !b->limb[3]) {
            if (!b->limb[1] && b->limb[2] == 1) {
                if (h->kind == CVM_LT) return Q_LT128;
                if (h->kind == CVM_DIVMOD) return Q_DIV128;
            }
            if (b->limb[1] == 1 && !b->limb[2] && h->kind == CVM_DIVMOD)
                return Q_DIV64;
        }
    }
    /* Both LE tags agree on felts. A pointer takes the generic path
     * with the original kind and operand descriptors intact. */
    return h->kind == CVM_LE_ADDR ? CVM_LE : (unsigned char)h->kind;
}

CvmHints *cvm_hints(const CvmProgram *p, const CvmHint *rows, size_t n)
{
    CvmHints *h;
    size_t i, j, bytes;
    if (!p || (n && !rows) || n > (size_t)-1/sizeof *rows) return NULL;
    for (i = 0; i < n; ++i)
        if (rows[i].pc >= p->count || (i && rows[i].pc < rows[i-1].pc) ||
            rows[i].kind < CVM_ALLOC || rows[i].kind >= CVM_HINT_COUNT)
            return NULL;
    /* cvm_program bounds the product by limiting the number of words
     * to SIZE_MAX / sizeof(CvmValue). Add one tag per hint after the
     * bounds and opcode tables, which each include an end sentinel. */
    bytes = (p->count+1)*(sizeof *h->bounds+sizeof *h->ops);
    if (n > (size_t)-1-bytes) return NULL;
    h = calloc(1,sizeof *h);
    if (!h) return NULL;
    h->bounds = malloc(bytes+n);
    h->hints = n ? malloc(n*sizeof *rows) : NULL;
    if (!h->bounds || (n && !h->hints)) {
        cvm_hints_free(h);
        return NULL;
    }
    h->ops = (unsigned char *)(h->bounds + p->count+1);
    h->program = p;
    h->direct = h->ops + p->count+1;
    if (n) memcpy(h->hints,rows,n*sizeof *rows);
    for (i = 0; i < n; ++i) h->direct[i] = prepare_direct(h->hints+i);
    for (i = j = 0; i <= p->count; ++i) {
        while (j < n && rows[j].pc < i) ++j;
        h->bounds[i] = j;
    }
    /* Never hide a hint behind a shortcut, even on invalid words.
     * APPEND plans already prove the instruction width and dummy
     * operand, so immediates below are inside the immutable image. */
    for (i = 0; i < p->count; ++i) {
        const Plan *z = p->plan+i;
        if (h->bounds[i] != h->bounds[i+1]) h->ops[i] = OP_HINT;
        else if (z->kind != CVM_APPEND) h->ops[i] = z->kind;
        /* The plan counts identical instructions and immediate data.
         * Only use the snapshot if the whole run is free of hints.
         * An immediate with a hint conservatively disables this shortcut. */
        else if (!z->insn.res && z->argument >= 4 &&
                 (z->insn.source != 4 || z->insn.op1 == -1) &&
                 h->bounds[i] == h->bounds[i+z->argument*(1+(z->insn.source == 1))])
            h->ops[i] = OP_REPEAT;
        else if (!z->insn.res) h->ops[i] = z->insn.source == 1 ? OP_CONSTANT :
                z->insn.source == 2 ? OP_FP : OP_AP;
        else if (z->insn.res == 1 && z->insn.source == 1 &&
                 FITS_WORD(p->image[i+1].as.f)) h->ops[i] = OP_BUMP;
        else h->ops[i] = OP_ARITH;
    }
    h->ops[i] = CVM_PLAIN;
    return h;
}

static CvmError location(CvmAddr *r, int off)
{
    CvmWord sum;
    if (off < -32768 || off > 32767) return CVM_ADDRESS;
    sum = r->off + (CvmWord)off;
    if (off < 0 ? sum > r->off : sum < r->off) return CVM_ADDRESS;
    r->off = sum;
    return CVM_OK;
}

static CvmError address(const Cvm *v, CvmRef ref, CvmAddr *r)
{
    if (ref.fp != 0 && ref.fp != 1) return CVM_HINT;
    r->seg = 1;
    r->off = ref.fp ? v->r.fp : v->r.ap;
    return location(r,ref.offset);
}

static CvmError operand(const Cvm *v, const CvmExpr *e, CvmValue *out)
{
    CvmAddr a;
    CvmValue x, y;
    Felt offset = {{0,0,0,0}};
    if (e->kind < CVM_IMM || e->kind > CVM_MUL_REF) return CVM_HINT;
    if (e->kind == CVM_IMM) {
        if (!felt_valid(&e->imm)) return CVM_HINT;
        out->kind = CVM_FELT;
        out->as.f = e->imm;
        return CVM_OK;
    }
    TRY(address(v,e->a,&a));
    x = cvm_read(v,a);
    if (!x.kind) return CVM_MISSING;
    if (e->kind == CVM_DOUBLE) {
        if (x.kind != CVM_PTR) return CVM_HINT;
        a = x.as.p;
        TRY(location(&a,e->b.offset));
        x = cvm_read(v,a);
        if (!x.kind) return CVM_MISSING;
    }
    if (e->kind == CVM_DOUBLE || e->kind == CVM_DEREF) {
        *out = x;
        return CVM_OK;
    }
    if (e->kind == CVM_ADD_REF || e->kind == CVM_MUL_REF) {
        TRY(address(v,e->b,&a));
        y = cvm_read(v,a);
        if (y.kind != CVM_FELT) return CVM_HINT;
    } else {
        if (!felt_valid(&e->imm)) return CVM_HINT;
        y.kind = CVM_FELT;
        y.as.f = e->imm;
    }
    *out = x;
    if (e->kind == CVM_MUL_REF || e->kind == CVM_MUL_IMM) {
        if (x.kind != CVM_FELT) return CVM_HINT;
        felt_mul(&out->as.f,&x.as.f,&y.as.f);
    } else if (x.kind == CVM_PTR) {
        offset.limb[0] = x.as.p.off;
        felt_add(&offset,&offset,&y.as.f);
        if (!FITS_WORD(offset)) return CVM_ADDRESS;
        out->as.p.off = offset.limb[0];
    } else felt_add(&out->as.f,&x.as.f,&y.as.f);
    return CVM_OK;
}

static int cmp(const Felt *x, const Felt *y)
{
    int i;
    for (i = 3; i >= 0; --i)
        if (x->limb[i] != y->limb[i]) return x->limb[i] > y->limb[i] ? 1 : -1;
    return 0;
}

static CvmError arithmetic(const Cvm *v, CvmHintKind kind, Felt *in, CvmValue *out)
{
    CvmWord a[8], b[4], q[8], r[4];
    int i, n;
    Felt t, roots[5];
    switch (kind) {
    case CVM_LT:
        out[0].as.f.limb[0] = cmp(in,in+1) < 0;
        break;
    case CVM_SQRT:
        if (!cvm_isqrt(&out[0].as.f, in)) return CVM_HINT;
        break;
    case CVM_SQRT256:
        if (!cvm_isqrt256(roots, in)) return CVM_HINT;
        for (i = 0; i < 5; ++i) out[i].as.f = roots[i];
        break;
    case CVM_FIELD_SQRT:
        if (!cvm_field_sqrt_fast(&out[0].as.f, in, v->curve)) return CVM_MATH;
        break;
    case CVM_SPLIT: case CVM_DIVMOD:
        if (!cvm_divrem(out[0].as.f.limb,out[1].as.f.limb,
                        in[0].limb,4,in[1].limb)) return CVM_MATH;
        if (kind == CVM_SPLIT && cmp(&out[0].as.f,in+2) > 0) {
            out[0].as.f = in[2];
            felt_mul(&t,in+1,in+2);
            felt_sub(&out[1].as.f,in,&t);
        }
        break;
    case CVM_WIDE:
        for (i = 0; i < 2; ++i)
            if (in[i].limb[2] | in[i].limb[3]) return CVM_HINT;
        cvm_wide(&out[0].as.f,&out[1].as.f,in,in+1);
        break;
    case CVM_DIV256: case CVM_DIV512:
        n = kind == CVM_DIV256 ? 2 : 4;
        for (i = 0; i < n+2; ++i) {
            if (in[i].limb[2] | in[i].limb[3]) return CVM_HINT;
            memcpy(i<n ? a+2*i : b+2*(i-n),in[i].limb,2*sizeof *a);
        }
        if (!cvm_divrem(q,r,a,2*n,b)) return CVM_MATH;
        for (i = 0; i < n+2; ++i)
            memcpy(out[i].as.f.limb,i<n ? q+2*i : r+2*(i-n),2*sizeof *q);
        break;
    default: return CVM_HINT;
    }
    return CVM_OK;
}

/* Stage all destinations so a conflicting or out-of-range write cannot
 * modify a prefix of memory or advance a hint's execution scope. */
CvmError cvm_hint_commit(Cvm *v, const CvmAddr *at, const CvmValue *out, int n)
{
    int i, j;
    for (i = 0; i < n; ++i) {
        TRY(cvm_check(v,at[i],out+i));
        for (j = 0; j < i; ++j)
            if (SAME(at[i],at[j]) && !cvm_equal(out+i,out+j)) return CVM_CONFLICT;
    }
    for (i = 0; i < n; ++i) cvm_put(v,at[i],out[i]);
    return CVM_OK;
}

static CvmError find_arcs(Cvm *v, const CvmHint *h)
{
    CvmAddr at[4];
    CvmValue base, a, b, out[4];
    Felt values[4];
    int i, excluded;

    if (h->args[0].kind != CVM_DEREF && h->args[0].kind != CVM_ADD_IMM)
        return CVM_HINT;
    TRY(operand(v,h->args,&base));
    TRY(operand(v,h->args+1,&a));
    TRY(operand(v,h->args+2,&b));
    if (base.kind != CVM_PTR || a.kind != CVM_FELT || b.kind != CVM_FELT)
        return CVM_HINT;
    if (base.as.p.off > ULONG_MAX-3) return CVM_ADDRESS;
    excluded = cvm_small_arcs(values,&a.as.f,&b.as.f);
    if (!excluded) return CVM_HINT;
    for (i = 0; i < 4; ++i) {
        at[i] = base.as.p;
        at[i].off += i;
        out[i].kind = CVM_FELT;
        out[i].as.f = values[i];
    }
    TRY(cvm_hint_commit(v,at,out,4));
    v->excluded_arc = excluded;
    return CVM_OK;
}

/* Constant-size objects share a single lazily allocated segment.
 * Returning the pointer does not initialize any of the reserved cells. */
static CvmError allocate(Cvm *v, CvmHost *host, CvmAddr dst, const Felt *size)
{
    CvmValue x;
    int fresh;

    fresh = !size || !v->constant_next.seg;
    x.kind = CVM_PTR;
    if (fresh) {
        if (host->next_segment < 2 || host->next_segment >= v->count)
            return CVM_LIMIT;
        if (v->segments[host->next_segment].used ||
            v->segments[host->next_segment].builtin ||
            v->segments[host->next_segment].arena_info) return CVM_HINT;
        x.as.p.seg = (long)host->next_segment;
        x.as.p.off = 0;
    } else x.as.p = v->constant_next;
    if (size && (!FITS_WORD(*size) || size->limb[0] > ULONG_MAX-x.as.p.off))
        return CVM_ADDRESS;
    TRY(cvm_hint_commit(v,&dst,&x,1));
    if (fresh) ++host->next_segment;
    if (size) {
        v->constant_next = x.as.p;
        v->constant_next.off += size->limb[0];
    }
    return CVM_OK;
}

static CvmError dictionary(Cvm *v, const CvmHint *h, CvmHost *host,
                           int argc, int results)
{
    CvmValue args[3];
    CvmAddr dst[2];
    int i;

    if (!v->dict || argc > 3 || results > 2) return CVM_HINT;
    if (argc && h->args[0].kind != CVM_DEREF && h->args[0].kind != CVM_ADD_IMM)
        return CVM_HINT;
    for (i = 0; i < argc; ++i) {
        /* The upstream squash hint ignores ptr_diff. The CPU checks
         * the program's own constraints independently. */
        if (h->kind == CVM_DICT_SQUASH && i == 1) continue;
        TRY(operand(v,h->args+i,args+i));
    }
    for (i = 0; i < results; ++i) {
        TRY(address(v,h->out[i],dst+i));
    }
    return cvm_dict_execute(v,h->kind,host,args,dst);
}

CvmError cvm_hint_points(Cvm *v, const Felt *xy, size_t count)
{
    size_t i;

    if (!v || (count && !xy) || count > (size_t)-1/(2*sizeof *xy))
        return CVM_HINT;
    for (i = 0; i < count; ++i)
        if (!cvm_on_curve(xy+2*i)) return CVM_HINT;
    v->points = xy;
    v->point_count = count;
    v->point_index = 0;
    return CVM_OK;
}

static CvmError point_witness(Cvm *v, const CvmAddr at[2])
{
    const Felt *xy;
    CvmValue out[2];

    Felt generated[2];

    if (v->sample_point) {
        if (!v->sample_point(v->sample_context,generated)) return CVM_HINT;
        xy = generated;
    } else {
        if (v->point_index >= v->point_count) return CVM_HINT;
        xy = v->points + 2*v->point_index;
    }
    if (!cvm_on_curve(xy)) return CVM_HINT;
    out[0].kind = out[1].kind = CVM_FELT;
    out[0].as.f = xy[0];
    out[1].as.f = xy[1];
    TRY(cvm_hint_commit(v, at, out, 2));
    ++v->point_index;
    return CVM_OK;
}

static CvmError circuit(Cvm *v, const CvmHint *h)
{
    CvmValue arg[4];
    int i;

    for (i = 0; i < 4; ++i) {
        if ((i & 1) && h->args[i].kind != CVM_DEREF &&
            h->args[i].kind != CVM_ADD_IMM) return CVM_HINT;
        TRY(operand(v, h->args+i, arg+i));
        if (i & 1) {
            if (arg[i].kind != CVM_PTR) return CVM_HINT;
        } else if (arg[i].kind != CVM_FELT || !FITS_WORD(arg[i].as.f))
            return CVM_HINT;
    }
    return cvm_eval_circuit(v, arg[1].as.p, arg[0].as.f.limb[0],
                             arg[3].as.p, arg[2].as.f.limb[0]);
}

static CvmError inverse_hint(Cvm *v, const CvmHint *h, const Felt in[4])
{
    CvmAddr at[6];
    CvmValue out[6];
    Felt result[6];
    int i, n, mask;

    mask = cvm_invmod256(result, in);
    if (!mask) return CVM_MATH;
    n = 0;
    for (i = 0; i < 6; ++i) {
        if (!(mask & (1 << i))) continue;
        TRY(address(v, h->out[i], at+n));
        out[n].kind = CVM_FELT;
        out[n++].as.f = result[i];
    }
    return cvm_hint_commit(v, at, out, n);
}

CvmError cvm_hint(Cvm *v, const CvmHint *h, CvmHost *host)
{
    /* Number of ordinary input and output cells in CvmHintKind order.
     * The syscall and arc handlers own their external memory writes. */
    static const int arity[CVM_HINT_COUNT][2] = {
        {0,1}, {2,1}, {2,1}, {3,2}, {2,2}, {2,2}, {4,4}, {6,6},
        {1,0}, {0,0}, {1,1}, {2,5}, {2,1}, {1,1},
        {3,0}, {0,1}, {0,1}, {1,1},
        {1,0}, {2,0}, {2,0}, {1,1}, {3,2}, {1,0},
        {0,1}, {0,1}, {0,1}, {0,1},
        {4,6}, {4,0}, {0,2}
    };
    CvmAddr at[6];
    CvmValue x, out[6], ordered[2];
    Felt in[6];
    int i, n;
    if (h->kind < CVM_ALLOC || h->kind >= CVM_HINT_COUNT ||
        h->kind == CVM_UNKNOWN || !host || v->r.pc.seg ||
        v->r.pc.off != h->pc || v->assigned_only) return CVM_HINT;
    if (h->kind >= CVM_DICT_ALLOC && h->kind <= CVM_DICT_NEXT)
        return dictionary(v,h,host,arity[h->kind][0],arity[h->kind][1]);
    if (h->kind == CVM_ARCS) return find_arcs(v,h);
    if (h->kind == CVM_CIRCUIT) return circuit(v,h);
    for (i = 0; i < arity[h->kind][0]; ++i) {
        TRY(operand(v,h->args+i,&x));
        if (h->kind == CVM_SYSCALL) {
            if (x.kind != CVM_PTR || !host->syscall) return CVM_HINT;
            return host->syscall(host->context,v,x.as.p);
        }
        if (h->kind == CVM_LE || h->kind == CVM_LE_ADDR) {
            ordered[i] = x;
            continue;
        }
        if (x.kind != CVM_FELT) return CVM_HINT;
        in[i] = x.as.f;
    }
    if (h->kind == CVM_U256_INV) return inverse_hint(v,h,in);
    n = arity[h->kind][1];
    memset(out,0,sizeof out);
    for (i = 0; i < n; ++i) {
        out[i].kind = CVM_FELT;
        TRY(address(v,h->out[i],at+i));
    }
    if (h->kind == CVM_POINT) return point_witness(v,at);
    if (h->kind == CVM_ALLOC || h->kind == CVM_ALLOC_CONST)
        return allocate(v,host,at[0],h->kind == CVM_ALLOC ? NULL : in);
    if (h->kind == CVM_ARC_FIRST || h->kind == CVM_ARC_SECOND) {
        if (!v->excluded_arc) return CVM_HINT;
        out[0].as.f.limb[0] = v->excluded_arc != (h->kind == CVM_ARC_FIRST ? 1 : 2);
    } else if (h->kind == CVM_LE || h->kind == CVM_LE_ADDR) {
        if (!cvm_le_addr(&out[0].as.f, ordered, ordered+1)) return CVM_HINT;
    } else TRY(arithmetic(v,h->kind,in,out));
    return cvm_hint_commit(v,at,out,n);
}
