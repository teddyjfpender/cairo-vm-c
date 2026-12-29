#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "hints.h"
#include "extra.h"
#include "circuit.h"

/* ---- The table of hint.def ---------------------------------------------- */

#define ONLY_TESTS "only the test runners of Cairo have this hint, no network does"
#define ONLY_PROGRAMS "this hint is for Cairo programs outside a contract"
#define UNKNOWN "this library does not know the hint. If the compiler is newer than " \
    "the library, update the library. If it is older than Cairo 1.0.0-alpha.6, " \
    "compile the contract with a newer one"
#define OLD_DIVISION "before Cairo 2.1 this hint had other arguments and only " \
    "experimental libfuncs used it. Compile the contract with a newer compiler"
#define OLD_DICTIONARY "only compilers before Cairo 1.0.0-alpha.6 wrote this hint. " \
    "Compile the contract with a newer compiler"

#define OUT0 ""
#define OUT1(a) #a
#define OUT2(a, b) #a " " #b
#define OUT4(a, b, c, d) OUT2(a, b) " " OUT2(c, d)
#define OUT5(a, b, c, d, e) OUT4(a, b, c, d) " " #e
#define OUT6(a, b, c, d, e, f) OUT4(a, b, c, d) " " OUT2(e, f)
#define IN0 ""
#define IN1(a) a
#define IN2(a, b) a " " b
#define IN3(a, b, c) a " " b " " c
#define IN4(a, b, c, d) a " " b " " c " " d
#define IN6(a, b, c, d, e, f) a " " b " " c " " d " " e " " f
#define FELT(a) #a
#define CELL(a) #a
#define POINTER(a) #a
#define IGNORED(a) #a
#define CVM_ROW(number, kind, name, inputs, outputs) {#name, inputs, outputs, kind, NULL},
#define CVM_REFUSE(number, kind, name, reason) {#name, "", "", kind, reason},
#define CVM_RESERVE(number)
static const CvmHintInfo table[] = {
#include "hint.def"
};
#undef OUT0
#undef OUT1
#undef OUT2
#undef OUT4
#undef OUT5
#undef OUT6
#undef IN0
#undef IN1
#undef IN2
#undef IN3
#undef IN4
#undef IN6
#undef FELT
#undef CELL
#undef POINTER
#undef IGNORED

/* The same rows as numbers, indexed by kind. */
enum { FELT, CELL, POINTER, IGNORED };
typedef struct { unsigned char inputs, role[CVM_HINT_OPERANDS], outputs; } Shape;
#define OUT0 0
#define OUT1(a) 1
#define OUT2(a, b) 2
#define OUT4(a, b, c, d) 4
#define OUT5(a, b, c, d, e) 5
#define OUT6(a, b, c, d, e, f) 6
#define IN0 0, {0}
#define IN1(a) 1, {a}
#define IN2(a, b) 2, {a, b}
#define IN3(a, b, c) 3, {a, b, c}
#define IN4(a, b, c, d) 4, {a, b, c, d}
#define IN6(a, b, c, d, e, f) 6, {a, b, c, d, e, f}
#define FELT(a) FELT
#define CELL(a) CELL
#define POINTER(a) POINTER
#define IGNORED(a) IGNORED
#define CVM_ROW(number, kind, name, inputs, outputs) {inputs, outputs},
#define CVM_REFUSE(number, kind, name, reason)
#define CVM_RESERVE(number) {0, {0}, 0},
static const Shape shapes[] = {
#include "hint.def"
};
#undef FELT
#undef CELL
#undef POINTER
#undef IGNORED

/* A row out of place, or a number that is taken, does not compile. */
#define CVM_ROW(number, kind, name, inputs, outputs) AT_##kind,
#define CVM_REFUSE(number, kind, name, reason)
#define CVM_RESERVE(number) AT_##number,
enum {
#include "hint.def"
    AT_END
};
#define CVM_ROW(number, kind, name, inputs, outputs) \
    typedef char place_of_##kind[AT_##kind == (number) ? 1 : -1];
#define CVM_REFUSE(number, kind, name, reason) \
    typedef char place_of_##kind[(number) >= 1000 ? 1 : -1];
#define CVM_RESERVE(number) \
    typedef char place_of_none[AT_##number == (number) && CVM_NO_HINT == (number) ? 1 : -1];
#include "hint.def"
/* Tags for the inline handlers follow the kinds in an unsigned char. */
typedef char room_for_tags[Q_DIV128 <= 255 && (int)AT_END == (int)CVM_HINT_COUNT ? 1 : -1];

const CvmHintInfo *cvm_hint_info(size_t i)
{
    return i < sizeof table / sizeof *table ? table+i : NULL;
}

static const CvmHintInfo *find(CvmHintKind kind)
{
    size_t i;
    for (i = 0; i < sizeof table / sizeof *table; ++i)
        if (table[i].kind == kind) return table+i;
    return NULL;
}

const char *cvm_hint_name(CvmHintKind kind)
{
    const CvmHintInfo *row = find(kind);
    return row ? row->name : NULL;
}

static int bad_ref(CvmRef r)
{
    return (unsigned)r.fp > 1 || (unsigned)r.offset+32768U > 65535U;
}

static int bad_operand(const CvmExpr *e)
{
    switch (e->kind) {
    case CVM_IMM: return !felt_valid(&e->imm);
    case CVM_DEREF: return bad_ref(e->a);
    case CVM_DOUBLE: return bad_ref(e->a) || (unsigned)e->b.offset+32768U > 65535U;
    case CVM_ADD_IMM: case CVM_MUL_IMM: return bad_ref(e->a) || !felt_valid(&e->imm);
    case CVM_ADD_REF: case CVM_MUL_REF: return bad_ref(e->a) || bad_ref(e->b);
    }
    return 1;
}

CVM_COLD
const char *cvm_hint_refused(const CvmHint *h)
{
    const CvmHintInfo *row;
    const Shape *shape;
    int i;
    if (!h) return "there is no hint";
    if (h->kind == CVM_NO_HINT || (unsigned)h->kind >= CVM_HINT_COUNT) {
        row = find(h->kind);
        return row ? row->refused : UNKNOWN;
    }
    shape = shapes+h->kind;
    for (i = 0; i < shape->inputs; ++i) {
        if (bad_operand(h->args+i)) return "an input is not one that a compiler writes";
        if (shape->role[i] == POINTER && h->args[i].kind != CVM_DEREF &&
            h->args[i].kind != CVM_ADD_IMM)
            return "a pointer input is neither a cell nor a cell plus a constant";
    }
    for (i = 0; i < shape->outputs; ++i)
        if (bad_ref(h->out[i])) return "an output is not one that a compiler writes";
    return NULL;
}

/* The one place that says what a table of hints must be. */
CVM_COLD
const char *cvm_hints_refused(const CvmHint *hints, size_t n, size_t words, size_t *index)
{
    const char *reason;
    size_t i;
    for (i = 0; i < n; ++i) {
        *index = i;
        reason = cvm_hint_refused(hints+i);
        if (reason) return reason;
        if (hints[i].pc >= words) return "it lies outside the code";
        if (i && hints[i].pc < hints[i-1].pc) return "the hints are not in order of pc";
    }
    return NULL;
}

/* ---- One hint table per program ----------------------------------------- */

void cvm_hints_free(CvmHints *h)
{
    if (!h) return;
    free(h->hints);
    free(h->bounds);
    free(h);
}

/* Which hints the class loop runs inline. Any other operand than an immediate
 * or a cell of the stack disables only the shortcut. */
static int simple_ref(CvmRef r)
{
    return (unsigned)r.fp <= 1 && (unsigned)r.offset+32768U <= 65535U;
}

static unsigned char prepare_direct(const CvmHint *h)
{
    int i, inputs, pair;
    const CvmExpr *e;
    const Felt *b;
    pair = h->kind == CVM_SPLIT || h->kind == CVM_DIVMOD || h->kind == CVM_WIDE;
    if (!pair && h->kind != CVM_LT && h->kind != CVM_LE && h->kind != CVM_LE_ADDR)
        return 0;
    if (!simple_ref(h->out[0]) || (pair && !simple_ref(h->out[1]))) return 0;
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

/* Recognize a word immediate or the negative of a nonzero
 * word. The top limb of p-1 occurs only at p-1. For 2 <= k < 2^64,
 * p-k has two all-ones middle limbs and low word 1-k modulo 2^64.
 * A low word of one in that second range would mean k = 2^64. */
static int word_adjustment(const Felt *x)
{
    if (FITS_WORD(*x) || x->limb[3] == 0x0800000000000011UL) return 1;
    return x->limb[3] == 0x0800000000000010UL &&
           x->limb[2] == ULONG_MAX && x->limb[1] == ULONG_MAX &&
           x->limb[0] >= 2;
}

CVM_COLD
CvmHints *cvm_hints(const CvmProgram *p, const CvmHint *rows, size_t n)
{
    size_t i;
    if (!p || (n && !rows) || n > (size_t)-1/sizeof *rows ||
        cvm_hints_refused(rows,n,p->count,&i)) return NULL;
    return cvm_plan_hints(p,rows,n);
}

/* A range comparison may be written directly on a sum. Admit only
 * a single sum against an immediate, with the same checks as for a
 * simple predicate. A zero direct tag still forces ordinary operand
 * evaluation if the branch or its predicate cannot be fused. */
static int sum_predicate(const CvmHint *h)
{
    const CvmExpr *e, *limit;
    if ((h->kind != CVM_LT && h->kind != CVM_LE) || !simple_ref(h->out[0])) return 0;
    e = h->args + (h->args[0].kind == CVM_IMM);
    limit = h->args + (e == h->args);
    return limit->kind == CVM_IMM && felt_valid(&limit->imm) &&
           ((e->kind == CVM_ADD_REF && simple_ref(e->b)) ||
            (e->kind == CVM_ADD_IMM && felt_valid(&e->imm))) &&
           simple_ref(e->a);
}

CVM_COLD
static void plan_ops(CvmHints *h, const CvmProgram *p, int has_hints)
{
    size_t i, j;
    /* Never hide a hint behind a shortcut, even on invalid words.
     * APPEND plans already prove the instruction width and dummy
     * operand, so immediates below are inside the immutable image. */
    for (i = 0; i < p->count; ++i) {
        const Plan *z = p->plan+i;
        if (has_hints && h->bounds[i] != h->bounds[i+1]) {
            const CvmHint *first = h->hints+h->bounds[i];
            j = h->direct[h->bounds[i]];
            /* Resolve the comparison and branch against this immutable
             * hint copy. Even equal offsets from AP and FP can identify
             * different cells on the next invocation. */
            h->ops[i] = z->kind == CVM_BRANCH && h->bounds[i+1]-h->bounds[i] == 1 &&
                (j == CVM_LT || j == CVM_LE || j == Q_LT128 ||
                 (!j && sum_predicate(first))) &&
                z->insn.dst_fp == first->out[0].fp && z->insn.dst == first->out[0].offset ?
                OP_FUSED : OP_HINT;
        }
        /* dst = [ap] + op1, ap++ is also a one-cell append when AP is
         * fresh and both inputs are assigned. An equation has a different
         * syntactic destination from the [ap] of ordinary append plans. */
        else if (z->kind == CVM_EQUATION && z->insn.ap == 2 && z->insn.res == 1 &&
                 !z->insn.op0_fp && !z->insn.op0) h->ops[i] = OP_SOLVE;
        /* A call creates [fp-2] and [fp-1]. Its first instruction
         * can use this frame directly. Consult the target's interval
         * even for forward calls whose tag is not available yet. */
        else if (z->kind == CVM_CALL && z->argument < p->count &&
                 (!has_hints || h->bounds[z->argument] == h->bounds[z->argument+1])) {
            h->ops[i] = p->plan[z->argument].kind == CVM_RET ? OP_LEAF : CVM_CALL;
        }
        else if (z->kind != CVM_APPEND) h->ops[i] = z->kind;
        /* Identical copies, or [ap-1] added to or multiplied by
         * an immediate or [ap-2]. All later stack inputs of arithmetic
         * were read or written by its first steps. The full span,
         * including immediate words, must be hint-free. */
        else if (z->argument >= 4 &&
                 (z->insn.res ? !z->insn.op0_fp && z->insn.op0 == -1 &&
                     (z->insn.source == 1 || (z->insn.source == 4 && z->insn.op1 == -2)) :
                     z->insn.source != 4 || z->insn.op1 == -1) &&
                 (!has_hints || h->bounds[i] == h->bounds[i+z->argument*(1+(z->insn.source == 1))]))
            h->ops[i] = OP_REPEAT;
        else if (!z->insn.res) h->ops[i] = z->insn.source == 1 ? OP_CONSTANT :
                z->insn.source == 2 ? OP_FP : OP_AP;
        else if (z->insn.res == 1 && z->insn.source == 1 &&
                 word_adjustment(&p->image[i+1].as.f)) h->ops[i] = OP_BUMP;
        else h->ops[i] = OP_ARITH;
        /* The immediate occupies i-1. The jump keeps its own tag, for
         * an entry there, a stop, and the end of the budget. */
        if (h->ops[i] == CVM_BRANCH && i >= 2 && h->ops[i-2] == OP_BUMP &&
            !z->insn.dst_fp && z->insn.dst == -1 && !z->insn.ap)
            h->ops[i-2] = OP_TEST;
    }
    h->ops[i] = CVM_PLAIN;
}

void cvm_plain_ops(CvmProgram *p)
{
    CvmHints h;
    memset(&h,0,sizeof h);
    h.ops = p->plain_ops;
    plan_ops(&h,p,0);
}

/* Match every limb. The calculation loop applies this shift only to
 * a bounded input, and zero selects ordinary field multiplication. */
static unsigned char witness_shift(const Felt *x)
{
    if (x->limb[0] | x->limb[3]) return 0;
    if (x->limb[2]) return x->limb[2] == 1 && !x->limb[1] ? 128 : 0;
    if (x->limb[1] == 1) return 64;
    return x->limb[1] == 1UL << 59 ? 123 : 0;
}

/* CASM commonly checks a witness with a sequence of arithmetic
 * equalities and indirect range stores. Count instructions, skipping
 * immediate data. A hint may only appear on the entry instruction.
 * The span is an upper bound. Runtime still checks every equality,
 * operand kind and write, and may stop before any instruction. */
static size_t prepare_calculation(CvmHints *h, const CvmProgram *p, size_t start)
{
    size_t pc = start;
    unsigned n, tag = h->ops[start];
    for (n = 0; n < CVM_CALC_MAX && pc < p->count; ++n) {
        const Plan *z = p->plan+pc;
        if (n && h->ops[pc] >= OP_HINT) break;
        if (z->kind != CVM_INDIRECT &&
            !((z->kind == CVM_APPEND || z->kind == CVM_EQUATION) && z->insn.res)) break;
        if (z->insn.res == 2 && z->insn.source == 1)
            h->prepared[pc].code = witness_shift(&p->image[pc+1].as.f);
        pc += 1+(z->insn.source == 1);
    }
    if (n < 3) return start+1;
    h->ops[start] = (unsigned char)((tag == OP_HINT ? OP_WITNESS : OP_CALC) + n-3);
    return pc;
}

/* A marker replaces only the first refinement of a straight run.
 * The base Plan, all suffix entries and the hint intervals stay intact.
 * Three low bits encode a power-of-two bound on negative source offsets.
 * With frame_ready and FP <= used <= AP that single bound suffices for
 * both registers throughout the run. Source cells may still be holes.
 * Skipping overlapping entries only forgoes an optimization. */
CVM_COLD
static void prepare_runs(CvmHints *h, const CvmProgram *p)
{
    size_t pc, next, n;
    const CvmInsn *d;
    int op, back, depth, shift, interval;
    for (pc = 0; pc < p->count;) {
        /* Most words start nothing. The kinds of a Plan come before OP_AP. */
        if (h->ops[pc] < OP_AP && h->ops[pc] != CVM_EQUATION) {
            ++pc;
            continue;
        }
        if ((h->ops[pc] == OP_HINT && h->direct[h->bounds[pc]]) ||
            h->ops[pc] == CVM_EQUATION) {
            pc = prepare_calculation(h,p,pc);
            continue;
        }
        /* The base plan already proved the length of identical AP
         * copies. In one word per step, equal endpoint indices exclude
         * every intervening hint. Consume the full period at once. */
        if (h->ops[pc] == OP_AP && p->plan[pc].argument > CVM_RUN_MAX &&
            p->plan[pc].insn.op1 < 0 &&
            h->bounds[pc] == h->bounds[pc+p->plan[pc].argument]) {
            h->ops[pc] = OP_PERIOD;
            pc += p->plan[pc].argument;
            continue;
        }
        depth = 1;
        interval = h->ops[pc] == OP_AP || h->ops[pc] == OP_FP;
        next = pc;
        for (n = 0; n < CVM_RUN_MAX; ++n) {
            op = h->ops[next];       /* plain sentinel at p->count */
            if (op < OP_AP || op > OP_BUMP) break;
            d = &p->plan[next].insn;
            if (interval && (op != h->ops[pc] ||
                (int)d->op1 != (int)p->plan[pc].insn.op1+(op == OP_FP ? (int)n : 0)))
                interval = 0;
            back = op == OP_CONSTANT ? 1 : op == OP_BUMP ? -d->op0 : -d->op1;
            if (back < 1 || back > 128) break;
            if (depth < back) depth = back;
            {
                /* n preceding instructions occupied next-pc words.
                 * Constants read [fp-1] as their dummy operand. Embed
                 * each AP advance in the displacement (CGuards.push_index).
                 * Only a tagged run can read these records. Its successor
                 * starts at next, beyond the last record written here. */
                CvmPrepared *push = h->prepared+pc+n;
                size_t literals = next-pc-n+(d->source == 1);
                unsigned kind = op == OP_BUMP ? PUSH_ADJUST | d->op0_fp :
                                op == OP_CONSTANT ? PUSH_LITERAL | PUSH_FP :
                                op == OP_FP ? PUSH_FP : 0;
                push->code = (unsigned char)(kind + 8*literals);
                push->delta = (unsigned char)(128-back+((kind & PUSH_FP) ? 0 : n));
            }
            next += 1+(d->source == 1);
        }
        /* No suffix of a short run is longer. The step that ended it may start one. */
        if (n < 3) {
            pc = n ? next : pc+1;
            continue;
        }
        /* A short suffix within an existing arithmetic append group
         * would split one dispatch into two and lose the already
         * fetched following branch or call. Keep it in that group. */
        if (n < 6 &&
            ((pc && h->ops[pc-1] >= OP_AP && h->ops[pc-1] <= OP_ARITH &&
              p->plan[pc-1].insn.source != 1) ||
             (pc >= 2 && h->ops[pc-2] >= OP_AP && h->ops[pc-2] <= OP_ARITH &&
              p->plan[pc-2].insn.source == 1))) {
            pc = next;
            continue;
        }
        for (shift = 0; (1 << shift) < depth; ++shift) {}
        /* In a stack interval the source advances with the destination.
         * AP operands keep their displacement; FP displacements advance. */
        h->ops[pc] = interval ? (unsigned char)(OP_MOVE+n-3) :
                     (unsigned char)(OP_RUN + 8*(n-3) + shift);
        pc = next;
    }
}

/* Room for a table of n hints: one allocation holds all but the hints. Cut
 * off from filling it, so that a proof can fill typed arrays instead. */
static CvmHints *table_room(const CvmProgram *p, size_t n)
{
    CvmHints *h;
    size_t bytes;
    /* cvm_program bounds the product by limiting the number of words
     * to SIZE_MAX / sizeof(CvmValue). Each word takes seven bytes here,
     * two of them for prepared spans. Add one tag per hint after the
     * bounds and opcode tables, which each include an end sentinel. */
    bytes = (p->count+1)*(sizeof *h->bounds+sizeof *h->ops)+p->count*sizeof *h->prepared;
    if (n > CVM_HINTS_MOST || n > (size_t)-1-bytes) return NULL;
    h = calloc(1,sizeof *h);
    if (!h) return NULL;
    h->bounds = malloc(bytes+n);
    h->hints = n ? malloc(n*sizeof *h->hints) : NULL;
    if (!h->bounds || (n && !h->hints)) {
        cvm_hints_free(h);
        return NULL;
    }
    h->prepared = (CvmPrepared *)(h->bounds + p->count+1);
    h->ops = (unsigned char *)(h->prepared + p->count);
    h->direct = h->ops + p->count+1;
    h->program = p;
    return h;
}

static void fill_table(CvmHints *h, const CvmHint *rows, size_t n)
{
    const CvmProgram *p = h->program;
    size_t i, j;
    if (n) memcpy(h->hints,rows,n*sizeof *rows);
    for (i = 0; i < n; ++i) h->direct[i] = prepare_direct(h->hints+i);
    for (i = j = 0; i <= p->count; ++i) {
        while (j < n && rows[j].pc < i) ++j;
        h->bounds[i] = (unsigned)j;
    }
    plan_ops(h,p,n != 0);
    prepare_runs(h,p);
}

CVM_COLD
CvmHints *cvm_plan_hints(const CvmProgram *p, const CvmHint *rows, size_t n)
{
    CvmHints *h = table_room(p,n);
    if (h) fill_table(h,rows,n);
    return h;
}

/* ---- Operands, which cvm_hint_refused has checked ------------------------ */

static CvmError location(CvmAddr *r, int off)
{
    CvmWord sum;
    sum = r->off + (CvmWord)off;
    if (off < 0 ? sum > r->off : sum < r->off) return CVM_ADDRESS;
    r->off = sum;
    return CVM_OK;
}

static CvmError address(const Cvm *v, CvmRef ref, CvmAddr *r)
{
    r->seg = 1;
    r->off = ref.fp ? v->r.fp : v->r.ap;
    return location(r,ref.offset);
}

static CvmError operand(const Cvm *v, const CvmExpr *e, CvmValue *out)
{
    CvmAddr a;
    CvmValue x, y;
    Felt offset;
    if (e->kind == CVM_IMM) {
        out->kind = CVM_FELT;
        out->as.f = e->imm;
        return CVM_OK;
    }
    /* The first dereference of a hint reference is always in segment
     * one. Ordinary workers always have this segment and compact workers
     * have no hints. Check the extent before reading, including on an
     * empty stack. Only a second dereference can change segments. */
    TRY(address(v,e->a,&a));
    if (a.off >= v->segments[1].used) return CVM_MISSING;
    x = v->segments[1].data[a.off];
    if (!x.kind) return CVM_MISSING;
    if (e->kind == CVM_DEREF) {
        *out = x;
        return CVM_OK;
    }
    if (e->kind == CVM_DOUBLE) {
        if (x.kind != CVM_PTR) return CVM_HINT;
        a = x.as.p;
        TRY(location(&a,e->b.offset));
        *out = cvm_read(v,a);
        return out->kind ? CVM_OK : CVM_MISSING;
    }
    if (e->kind == CVM_ADD_REF || e->kind == CVM_MUL_REF) {
        TRY(address(v,e->b,&a));
        if (a.off >= v->segments[1].used) return CVM_MISSING;
        y = v->segments[1].data[a.off];
        if (y.kind != CVM_FELT) return y.kind ? CVM_HINT : CVM_MISSING;
    } else {
        y.kind = CVM_FELT;
        y.as.f = e->imm;
    }
    *out = x;
    if (e->kind == CVM_MUL_REF || e->kind == CVM_MUL_IMM) {
        if (x.kind != CVM_FELT) return CVM_HINT;
        felt_mul(&out->as.f,&x.as.f,&y.as.f);
    } else if (x.kind == CVM_PTR) {
        memset(&offset,0,sizeof offset);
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

/* Stage all destinations so a conflicting or out-of-range write cannot
 * modify a prefix of memory or advance a hint's execution scope. */
CvmError cvm_hint_commit(Cvm *v, const CvmAddr *at, const CvmValue *out, int n)
{
    int i, j;
    for (i = 0; i < n; ++i) {
        TRY_ROOM(v,cvm_check(v,at[i],out+i));
        for (j = 0; j < i; ++j)
            if (SAME(at[i],at[j]) && !cvm_equal(out+i,out+j)) return CVM_CONFLICT;
    }
    for (i = 0; i < n; ++i) cvm_put(v,at[i],out+i);
    /* A key and its message can come together. Neither saw the other above. */
    if (v->sign_at_write) for (i = 0; i < n; ++i) TRY(cvm_signed(v,at[i],out+i));
    return CVM_OK;
}

/* Commit the results that have a value to the outputs of the hint. */
static CvmError store(Cvm *v, const CvmHint *h, const CvmValue *out, int n)
{
    CvmAddr at[CVM_HINT_OPERANDS];
    CvmValue x[CVM_HINT_OPERANDS];
    int i, k;
    for (i = k = 0; i < n; ++i) {
        if (!out[i].kind) continue;
        TRY(address(v,h->out[i],at+k));
        x[k++] = out[i];
    }
    return cvm_hint_commit(v,at,x,k);
}

/* ---- The handlers -------------------------------------------------------- */

CvmError cvm_hint_arcs(Cvm *v, CvmAddr at0, const Felt *a, const Felt *b)
{
    CvmAddr at[4];
    CvmValue out[4];
    Felt values[4];
    int i, excluded;

    if (at0.off > ULONG_MAX-3) return CVM_ADDRESS;
    excluded = cvm_small_arcs(values,a,b);
    if (!excluded) return CVM_HINT;
    for (i = 0; i < 4; ++i) {
        at[i] = at0;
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
static CvmError allocate(Cvm *v, const CvmHint *h, CvmHost *host, const Felt *size)
{
    CvmValue x;
    int fresh;

    fresh = !size || !v->constant_next.seg;
    x.kind = CVM_PTR;
    if (fresh) {
        if (host->next_segment < 2 || host->next_segment >= v->count)
            return FULL(v,CVM_FULL_SEGMENTS);
        if (v->segments[host->next_segment].used ||
            v->segments[host->next_segment].builtin ||
            v->segments[host->next_segment].arena_info) return CVM_HINT;
        x.as.p.seg = (long)host->next_segment;
        x.as.p.off = 0;
    } else x.as.p = v->constant_next;
    if (size && (!FITS_WORD(*size) || size->limb[0] > ULONG_MAX-x.as.p.off))
        return CVM_ADDRESS;
    TRY(store(v,h,&x,1));
    if (fresh) ++host->next_segment;
    if (size) {
        v->constant_next = x.as.p;
        v->constant_next.off += size->limb[0];
    }
    return CVM_OK;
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

CVM_COLD
static CvmError point_witness(Cvm *v, const CvmHint *h)
{
    const Felt *xy;
    Felt drawn[2];
    CvmValue out[2];

    if (v->draw) {
        if (!v->draw(v->draw_context,drawn)) return CVM_HINT;
        xy = drawn;
    } else {
        if (v->point_index >= v->point_count) return CVM_HINT;
        xy = v->points + 2*v->point_index;
    }
    if (!cvm_on_curve(xy)) return CVM_HINT;
    out[0].kind = out[1].kind = CVM_FELT;
    out[0].as.f = xy[0];
    out[1].as.f = xy[1];
    TRY(store(v, h, out, 2));
    ++v->point_index;
    return CVM_OK;
}

/* A division of n limbs of 128 bits by two of them. */
static CvmError divide_wide(CvmValue *out, const Felt *in, int n)
{
    CvmWord a[8] = {0}, b[4] = {0}, q[8], r[4];
    int i;
    for (i = 0; i < n+2; ++i) {
        if (in[i].limb[2] | in[i].limb[3]) return CVM_HINT;
        memcpy(i<n ? a+2*i : b+2*(i-n),in[i].limb,2*sizeof *a);
    }
    if (!cvm_divrem(q,r,a,2*n,b)) return CVM_MATH;
    for (i = 0; i < n+2; ++i)
        memcpy(out[i].as.f.limb,i<n ? q+2*i : r+2*(i-n),2*sizeof *q);
    return CVM_OK;
}

/* A mask says which three or four of the six outputs exist. No compiler writes
 * the inputs that give none, and the reference has answers for them. */
static CvmError invert(CvmValue *out, const Felt *in)
{
    Felt result[6];
    int i, mask;
    mask = cvm_invmod256(result,in);
    if (!mask) return CVM_HINT;
    for (i = 0; i < 6; ++i) {
        if (mask & (1 << i)) out[i].as.f = result[i];
        else out[i].kind = CVM_EMPTY;
    }
    return CVM_OK;
}

/* The Rust VM fails if the span does not end or holds anything but felts. */
CVM_COLD
static CvmError check_print(const Cvm *v, CvmAddr at, CvmAddr end)
{
    CvmValue x;
    if (at.seg != end.seg || at.off > end.off) return CVM_HINT;
    for (; at.off < end.off; ++at.off) {
        x = cvm_read(v,at);
        if (x.kind != CVM_FELT) return x.kind ? CVM_HINT : CVM_MISSING;
    }
    return CVM_OK;
}

/* No default here: a row of hint.def without a handler does not compile. */
static CvmError run(Cvm *v, const CvmHint *h, CvmHost *host)
{
    static const CvmValue zero = {CVM_FELT, {{{0,0,0,0}}}};
    const Shape *shape;
    CvmValue x[CVM_HINT_OPERANDS], out[CVM_HINT_OPERANDS];
    CvmAddr p, dst[2];
    Felt in[CVM_HINT_OPERANDS], roots[5], t;
    int i;
    if (!host || v->r.pc.seg || v->r.pc.off != h->pc || v->assigned_only)
        return CVM_HINT;
    shape = shapes+h->kind;
    for (i = 0; i < shape->inputs; ++i) {
        if (shape->role[i] == IGNORED) continue;
        TRY(operand(v,h->args+i,x+i));
        if (shape->role[i] == FELT) {
            if (x[i].kind != CVM_FELT) return CVM_HINT;
            in[i] = x[i].as.f;
        } else if (shape->role[i] == POINTER && x[i].kind != CVM_PTR)
            return CVM_HINT;
    }
    for (i = 0; i < shape->outputs; ++i) out[i] = zero;
    switch (h->kind) {
    case CVM_ALLOC: return allocate(v,h,host,NULL);
    case CVM_ALLOC_CONST: return allocate(v,h,host,in);
    case CVM_LT:
        out[0].as.f.limb[0] = cmp(in,in+1) < 0;
        break;
    case CVM_LE: case CVM_LE_ADDR:
        if (!cvm_le_addr(&out[0].as.f,x,x+1)) return CVM_HINT;
        break;
    case CVM_SPLIT: case CVM_DIVMOD:
        /* The reference splits by zero, too, but no compiler writes that. */
        if (!cvm_divrem(out[0].as.f.limb,out[1].as.f.limb,in[0].limb,4,in[1].limb))
            return h->kind == CVM_SPLIT ? CVM_HINT : CVM_MATH;
        if (h->kind == CVM_SPLIT && cmp(&out[0].as.f,in+2) > 0) {
            out[0].as.f = in[2];
            felt_mul(&t,in+1,in+2);
            felt_sub(&out[1].as.f,in,&t);
        }
        break;
    case CVM_WIDE:
        if (in[0].limb[2] | in[0].limb[3] | in[1].limb[2] | in[1].limb[3])
            return CVM_HINT;
        cvm_wide(&out[0].as.f,&out[1].as.f,in,in+1);
        break;
    case CVM_DIV256:
        TRY(divide_wide(out,in,2));
        break;
    case CVM_DIV512:
        TRY(divide_wide(out,in,4));
        break;
    case CVM_U256_INV:
        TRY(invert(out,in));
        break;
    case CVM_SQRT:
        if (!cvm_isqrt(&out[0].as.f,in)) return CVM_HINT;
        break;
    case CVM_SQRT256:
        if (!cvm_isqrt256(roots,in)) return CVM_HINT;
        for (i = 0; i < 5; ++i) out[i].as.f = roots[i];
        break;
    case CVM_FIELD_SQRT:
        if (!cvm_cached_field_sqrt(v->cache,&out[0].as.f,in,v->curve)) return CVM_MATH;
        break;
    case CVM_POINT: return point_witness(v,h);
    case CVM_SYSCALL:
        return host->syscall ? host->syscall(host->context,v,x[0].as.p) : CVM_HINT;
    case CVM_ARCS: return cvm_hint_arcs(v,x[0].as.p,in+1,in+2);
    case CVM_ARC_FIRST: case CVM_ARC_SECOND:
        if (!v->excluded_arc) return CVM_HINT;
        out[0].as.f.limb[0] = v->excluded_arc != (h->kind == CVM_ARC_FIRST ? 1 : 2);
        break;
    case CVM_CIRCUIT:
        if (!FITS_WORD(in[0]) || !FITS_WORD(in[2])) return CVM_HINT;
        /* It takes back all that it wrote if it fails. */
        TRY_ROOM(v,cvm_eval_circuit(v,x[1].as.p,in[0].limb[0],x[3].as.p,in[2].limb[0]));
        return CVM_OK;
    case CVM_DICT_ALLOC: return cvm_dict_new(v,host,x[0].as.p);
    case CVM_DICT_INIT:
        p = x[0].as.p;
        if (++p.off == 0) return CVM_ADDRESS;
        return cvm_dict_read(v,x[0].as.p,in+1,p);
    case CVM_DICT_READ:
        TRY(address(v,h->out[0],&p));
        return cvm_dict_read(v,x[0].as.p,in+1,p);
    case CVM_DICT_WRITE: return cvm_dict_write(v,x[0].as.p,in+1,x+2);
    case CVM_DICT_UPDATE: return cvm_dict_update(v,x[0].as.p,x+1);
    case CVM_DICT_INDEX:
        TRY(address(v,h->out[0],&p));
        return cvm_dict_index(v,x[0].as.p,p);
    case CVM_DICT_SQUASH:
        TRY(address(v,h->out[0],dst));
        TRY(address(v,h->out[1],dst+1));
        return cvm_dict_squash(v,x[0].as.p,in+2,dst);
    case CVM_DICT_ACCESS: return cvm_squash_access(v,x[0].as.p);
    case CVM_DICT_SKIP: case CVM_DICT_CONTINUE:
        TRY(address(v,h->out[0],&p));
        return cvm_squash_more(v,p,h->kind == CVM_DICT_CONTINUE);
    case CVM_DICT_DELTA:
        TRY(address(v,h->out[0],&p));
        return cvm_squash_delta(v,p);
    case CVM_DICT_NEXT:
        TRY(address(v,h->out[0],&p));
        return cvm_squash_next(v,p);
    case CVM_PRINT: return check_print(v,x[0].as.p,x[1].as.p);
    case CVM_OLD_NO_INDICES: case CVM_OLD_ALL_ACCESSES: case CVM_OLD_ALL_KEYS:
    case CVM_OLD_THIRD_ARC: case CVM_OLD_LT_INPUT:
        return CVM_OK;
#define CVM_ROW(number, kind, name, inputs, outputs)
#define CVM_REFUSE(number, kind, name, reason) case kind:
#define CVM_RESERVE(number)
#include "hint.def"
        return CVM_HINT;
    case CVM_NO_HINT:           /* private to cvm_legacy_compile */
        return cvm_legacy_hint(v,h,host);
    }
    return store(v,h,out,shape->outputs);
}

/* A system or dictionary pointer is usually in a stack cell,
 * sometimes with a small positive offset. A word plus a word
 * cannot reach p. Leave negative or overflowing adjustments and
 * any error to the full handler, which diagnoses them in order. */
static int class_pointer(const Cvm *v, const CvmExpr *arg, CvmAddr *a)
{
    const Segment *s = v->segments+1;
    if ((arg->kind != CVM_DEREF &&
         (arg->kind != CVM_ADD_IMM || !FITS_WORD(arg->imm))) ||
        address(v,arg->a,a) || a->off >= s->used || s->data[a->off].kind != CVM_PTR)
        return 0;
    *a = s->data[a->off].as.p;
    if (arg->kind == CVM_ADD_IMM) {
        if (arg->imm.limb[0] > ULONG_MAX-a->off) return 0;
        a->off += arg->imm.limb[0];
    }
    return 1;
}

/* Avoid building a general operand and output frame for these hints.
 * The class loop has checked host, PC and mutability. A miss has no
 * effects. A call to the host or dict.c is final, including on error. */
CvmError cvm_class_hint(Cvm *v, const CvmHint *h, CvmHost *host)
{
    const Segment *s;
    const CvmValue *x;
    const Felt *key;
    CvmAddr a, b;
    CvmError err;
    if (h->kind == CVM_SYSCALL) {
        if (!class_pointer(v,h->args,&a)) return cvm_hint_run(v,h,host);
        err = host->syscall ? host->syscall(host->context,v,a) : CVM_HINT;
    } else if (h->kind == CVM_DICT_INIT || h->kind == CVM_DICT_UPDATE) {
        if (!class_pointer(v,h->args,&a)) return cvm_hint_run(v,h,host);
        x = NULL;
        if (h->args[1].kind == CVM_DEREF) {
            s = v->segments+1;
            if (address(v,h->args[1].a,&b) || b.off >= s->used || !s->data[b.off].kind)
                return cvm_hint_run(v,h,host);
            x = s->data+b.off;
        }
        if (h->kind == CVM_DICT_INIT) {
            /* A constant key is already validated by the plan. */
            if (h->args[1].kind == CVM_IMM) key = &h->args[1].imm;
            else if (x && x->kind == CVM_FELT) key = &x->as.f;
            else return cvm_hint_run(v,h,host);
            if (a.off == ULONG_MAX) return cvm_hint_run(v,h,host);
            b = a;
            ++b.off;
            err = cvm_dict_read(v,a,key,b);
        } else {
            if (!x) return cvm_hint_run(v,h,host);
            err = cvm_dict_update(v,a,x);
        }
    } else if (h->kind == CVM_DICT_DELTA || h->kind == CVM_DICT_CONTINUE) {
        err = address(v,h->out[0],&a);
        if (!err) err = h->kind == CVM_DICT_DELTA ? cvm_squash_delta(v,a) :
                                                    cvm_squash_more(v,a,1);
    } else return cvm_hint_run(v,h,host);
    if (err) v->hint_failed = 1;
    return err;
}

/* Note here that a hint failed, not in the loops: they would pay for it. */
CvmError cvm_hint_run(Cvm *v, const CvmHint *h, CvmHost *host)
{
    CvmError err;
    err = run(v,h,host);
    if (err) v->hint_failed = 1;
    return err;
}

CvmError cvm_hint(Cvm *v, const CvmHint *h, CvmHost *host)
{
    return cvm_hint_refused(h) ? CVM_HINT : cvm_hint_run(v,h,host);
}
