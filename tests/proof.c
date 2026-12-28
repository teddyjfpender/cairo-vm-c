#include "proof.h"
#include "internal.h"
#include "poseidon.h"
#include <assert.h>
#include <string.h>

/* n hashes and one instance of the bitwise builtin. Only x ^ y is read.
 *
 * %builtins output pedersen bitwise
 * func hashes(at: felt*, n: felt) {
 *     if (n == 0) { return (); }
 *     assert at[0] = n;
 *     assert at[1] = 7;
 *     return hashes(at=at + 3, n=n - 1);
 * }
 * func main{output_ptr: felt*, pedersen_ptr: felt*, bitwise_ptr: felt*}() {
 *     hashes(at=pedersen_ptr, n=N);
 *     assert bitwise_ptr[0] = 12;
 *     assert bitwise_ptr[1] = 10;
 *     assert output_ptr[0] = bitwise_ptr[3];
 *     let output_ptr = output_ptr + 1;
 *     let pedersen_ptr = pedersen_ptr + 3 * N;
 *     let bitwise_ptr = bitwise_ptr + 5;
 *     return ();
 * } */
enum { WORDS = 40, END = 4, N = 22, CELLS = 36, STACK = 400, ROWS = 300 };
#define SMALL(x) {{x,0,0,0}}
#define MINUS(x) {{(CvmWord)1-(x),~0UL,~0UL,0x0800000000000010UL}}
static const Felt hashes[WORDS] = {
    SMALL(0x040780017fff7fffUL), SMALL(3), SMALL(0x1104800180018000UL), SMALL(18),
    SMALL(0x010780017fff7fffUL), SMALL(0), SMALL(0x020780017fff7ffdUL), SMALL(3),
    SMALL(0x208b7fff7fff7ffeUL), SMALL(0x400380007ffc7ffdUL), SMALL(0x480680017fff8000UL), SMALL(7),
    SMALL(0x400280017ffc7fffUL), SMALL(0x482680017ffc8000UL), SMALL(3), SMALL(0x482680017ffd8000UL),
    {{0,0,0,0x0800000000000011UL}}, SMALL(0x1104800180018000UL), MINUS(11), SMALL(0x208b7fff7fff7ffeUL),
    SMALL(0x480a7ffc7fff8000UL), SMALL(0x480680017fff8000UL), SMALL(0), SMALL(0x1104800180018000UL),
    MINUS(17), SMALL(0x480680017fff8000UL), SMALL(12), SMALL(0x400280007ffd7fffUL),
    SMALL(0x480680017fff8000UL), SMALL(10), SMALL(0x400280017ffd7fffUL), SMALL(0x480280037ffd8000UL),
    SMALL(0x400280007ffb7fffUL), SMALL(0x482680017ffb8000UL), SMALL(1), SMALL(0x482680017ffc8000UL),
    SMALL(0), SMALL(0x482680017ffd8000UL), SMALL(5), SMALL(0x208b7fff7fff7ffeUL)
};
static const CvmBuiltin names[] = {CVM_OUTPUT,CVM_PEDERSEN,CVM_BITWISE};

typedef struct {
    CvmConfig cfg;
    CvmProgram *p;
    Cvm *v;
} Run;

static int is(const Cvm *v, long seg, size_t off, const Felt *want)
{
    CvmAddr a;
    CvmValue x;
    a.seg = seg;
    a.off = off;
    x = cvm_read(v,a);
    return x.kind == CVM_FELT && !memcmp(&x.as.f,want,sizeof *want);
}

static int word_is(const Cvm *v, long seg, size_t off, CvmWord want)
{
    Felt f = {{0,0,0,0}};
    f.limb[0] = want;
    return is(v,seg,off,&f);
}

/* Room for exactly the instances of builtins that the program needs. */
static Run make(size_t n, const char *layout, size_t pedersen, size_t claimed)
{
    Run r;
    CvmRunner q;
    Felt code[WORDS];
    size_t caps[CVM_PROOF_SEGMENTS], i;
    memcpy(code,hashes,sizeof code);
    code[N].limb[0] = n;
    code[CELLS].limb[0] = claimed;
    memset(&r.cfg,0,sizeof r.cfg);
    r.cfg.layout = layout;
    r.cfg.declared = names;
    r.cfg.count = 3;
    r.cfg.proof = r.cfg.modular = 1;
    r.cfg.finish = END;
    assert(!cvm_prepare_runner(&q,&r.cfg) && q.segments <= CVM_PROOF_SEGMENTS);
    for (i = 0; i < q.segments; ++i) caps[i] = 4;
    caps[0] = WORDS;
    caps[1] = STACK;
    caps[2] = 1;
    caps[3] = pedersen;
    caps[5] = 5;
    r.p = cvm_program(code,WORDS);
    assert(r.p);
    r.v = cvm_new(r.p,caps,q.segments,0);
    assert(r.v);
    return r;
}

static void drop(Run r)
{
    cvm_free(r.v);
    cvm_program_free(r.p);
}

static int nothing(const CvmUnpadded *q)
{
    CvmUnpadded none;
    memset(&none,0,sizeof none);
    return !memcmp(q,&none,sizeof none);
}

/* What a caller could do with the result of a failed run. */
static void failed(const Run *r, const CvmUnpadded *q)
{
    CvmRange ranges[CVM_PROOF_SEGMENTS];
    CvmAddr cell;
    size_t count;
    assert(nothing(q));
    assert(cvm_proof_public(q,NULL,0,&count) == CVM_OPERAND);
    assert(cvm_proof_public(q,&cell,1,&count) == CVM_OPERAND);
    assert(cvm_ranges(r->v,q->sizes,ranges,r->v->count) == CVM_ADDRESS);
}

/* Every row again, with one plain step at a time in another machine. */
static void follow(const Run *r, const CvmRegs *rows, size_t steps, size_t n)
{
    Run other;
    CvmRunner q;
    CvmRegs now;
    CvmValue x, y;
    CvmAddr a;
    size_t i;
    other = make(n,r->cfg.layout,3*n+1,3*n);
    assert(!cvm_prepare_runner(&q,&other.cfg) && !cvm_initialize(other.v,&q));
    for (i = 0; i < steps; ++i) {
        now = cvm_regs(other.v);
        assert(SAME(now.pc,rows[i].pc) && now.ap == rows[i].ap && now.fp == rows[i].fp);
        assert(!cvm_step(other.v));
        assert(SAME(now.pc,q.target) == (i+1 == steps));
    }
    now = cvm_regs(r->v);
    assert(SAME(now.pc,q.target) && now.ap == rows[steps-1].ap && now.fp == 2);
    for (a.seg = 0; (size_t)a.seg < r->v->count; ++a.seg) {
        assert(cvm_size(r->v,a.seg) >= cvm_size(other.v,a.seg));
        assert((a.seg == 3 || a.seg == 5) || cvm_size(r->v,a.seg) == cvm_size(other.v,a.seg));
        for (a.off = 0; a.off < cvm_size(other.v,a.seg); ++a.off) {
            x = cvm_read(r->v,a);
            y = cvm_read(other.v,a);
            assert(!y.kind || cvm_equal(&x,&y));
        }
    }
    drop(other);
}

static void unpadded(size_t n, size_t instances, const char *layout)
{
    Run r;
    CvmUnpadded q;
    CvmRegs rows[ROWS+1];
    CvmAddr cells[80];
    Felt in[2], out;
    size_t steps, i, count, want;
    int fast, again;
    r = make(n,layout,3*n+(n ? 0 : 1),3*n);
    steps = 18+8*n;
    assert(steps <= ROWS);
    for (again = 0; again < 2; ++again) for (fast = 0; fast < 2; ++fast) {
        memset(&q,0xa5,sizeof q);
        assert(cvm_proof_unpadded(r.v,&r.cfg,steps-1,rows,&q,fast) == CVM_LIMIT);
        failed(&r,&q);
        memset(rows,0xa5,sizeof rows);
        assert(!cvm_proof_unpadded(r.v,&r.cfg,steps+again,rows,&q,fast));
        assert(q.steps == steps && q.segments == r.v->count);
        assert(rows[steps].ap == 0xa5a5a5a5a5a5a5a5UL);
        assert(rows[0].pc.off == 0 && rows[steps-1].pc.off == END && rows[steps-2].pc.off == WORDS-1);
        follow(&r,rows,steps,n);

        assert(cvm_size(r.v,3) == 3*n && cvm_size(r.v,5) == 5);
        for (i = 0; i < n; ++i) {
            memset(in,0,sizeof in);
            in[0].limb[0] = n-i;
            in[1].limb[0] = 7;
            assert(cvm_pedersen(&out,in) && is(r.v,3,3*i,in) && is(r.v,3,3*i+1,in+1));
            assert(is(r.v,3,3*i+2,&out));
        }
        assert(word_is(r.v,5,2,12 & 10) && word_is(r.v,5,3,12 ^ 10) && word_is(r.v,5,4,12 | 10));

        assert(q.sizes[0] == WORDS && q.sizes[1] == rows[steps-1].ap && q.sizes[2] == 1);
        assert(q.sizes[3] == 3*instances && q.sizes[5] == 5*16);
        for (i = 0; i < q.segments; ++i)
            if (i > 5 || i == 4) assert(q.sizes[i] == (i+1 == q.segments ? 4u : 0u));
        for (; i < CVM_PROOF_SEGMENTS; ++i) assert(!q.sizes[i]);

        want = WORDS+5+3+1;
        assert(!cvm_proof_public(&q,NULL,0,&count) && count == want);
        cells[0].off = cells[want].off = 99;
        assert(cvm_proof_public(&q,cells,want-1,&count) == CVM_LIMIT);
        assert(count == want && cells[0].off == 99);
        assert(!cvm_proof_public(&q,cells,want,&count) && count == want && cells[want].off == 99);
        for (i = 0; i < want; ++i) {
            if (i < WORDS) assert(cells[i].seg == 0 && cells[i].off == i);
            else if (i < WORDS+5) assert(cells[i].seg == 1 && cells[i].off == i-WORDS);
            else if (i < WORDS+8)
                assert(cells[i].seg == 1 && cells[i].off == rows[steps-1].ap-3+(i-WORDS-5));
            else assert(cells[i].seg == 2 && cells[i].off == 0);
        }
        assert(cvm_proof_public(&q,NULL,1,&count) == CVM_OPERAND);
        assert(cvm_proof_public(&q,cells,want,NULL) == CVM_OPERAND);
        assert(cvm_proof_public(NULL,cells,want,&count) == CVM_OPERAND);
    }
    drop(r);
}

static void refused(void)
{
    Run r;
    CvmConfig cfg;
    CvmUnpadded q;
    CvmRegs rows[ROWS];
    int fast, i;
    CvmError e;
    static const CvmBuiltin lacks[] = {CVM_OUTPUT,CVM_ECDSA}, keccak[] = {CVM_KECCAK};
    r = make(2,"all_cairo_stwo",6,6);
    for (fast = 0; fast < 2; ++fast) {
        for (i = 0; i < 14; ++i) {
            cfg = r.cfg;
            e = CVM_BUILTIN;
            if (i == 0) cfg.layout = "plain";
            if (i == 1) cfg.layout = "small";
            if (i == 2) cfg.layout = "all_cairo";
            if (i == 3) cfg.layout = "recursive";
            if (i == 4) cfg.modular = 0;
            if (i == 5) { cfg.declared = lacks; cfg.count = 2; }
            if (i == 6) { cfg.declared = keccak; cfg.count = 1; }
            if (i == 7) { cfg.proof = 0; e = CVM_OPERAND; }
            if (i == 8) { cfg.allow_missing = 1; e = CVM_OPERAND; }
            if (i == 9) { cfg.layout = NULL; e = CVM_OPERAND; }
            if (i == 10) { cfg.layout = "stwo_no_ecop"; e = CVM_ADDRESS; }
            if (i == 11) { cfg.entry = WORDS; e = CVM_ADDRESS; }
            if (i == 12) { cfg.finish = WORDS-1; e = CVM_ADDRESS; }
            if (i == 13) { cfg.finish = 6; e = CVM_INSTRUCTION; }
            memset(&q,0xa5,sizeof q);
            assert(cvm_proof_unpadded(r.v,&cfg,ROWS,rows,&q,fast) == e);
            failed(&r,&q);
        }
        memset(&q,0xa5,sizeof q);
        assert(cvm_proof_unpadded(r.v,&r.cfg,0,rows,&q,fast) == CVM_LIMIT && nothing(&q));
        memset(&q,0xa5,sizeof q);
        assert(cvm_proof_unpadded(r.v,&r.cfg,ROWS,NULL,&q,fast) == CVM_OPERAND && nothing(&q));
        memset(&q,0xa5,sizeof q);
        assert(cvm_proof_unpadded(r.v,NULL,ROWS,rows,&q,fast) == CVM_OPERAND && nothing(&q));
        memset(&q,0xa5,sizeof q);
        assert(cvm_proof_unpadded(NULL,&r.cfg,ROWS,rows,&q,fast) == CVM_OPERAND && nothing(&q));
        assert(cvm_proof_unpadded(r.v,&r.cfg,ROWS,rows,NULL,fast) == CVM_OPERAND);
        cvm_assigned_only(r.v,1);
        assert(cvm_proof_unpadded(r.v,&r.cfg,ROWS,rows,&q,fast) == CVM_OPERAND && nothing(&q));
        cvm_assigned_only(r.v,0);
        assert(!cvm_proof_unpadded(r.v,&r.cfg,ROWS,rows,&q,fast) && q.steps == 34);
    }
    drop(r);
    /* No room for the result of the last hash. The program itself fits. */
    r = make(2,"all_cairo_stwo",5,6);
    for (fast = 0; fast < 2; ++fast) {
        assert(cvm_proof_unpadded(r.v,&r.cfg,ROWS,rows,&q,fast) == CVM_LIMIT);
        failed(&r,&q);
        /* The next segment follows in the same storage. */
        assert(cvm_size(r.v,3) == 5 && !r.v->segments[4].data->kind);
    }
    drop(r);
    /* The program says that it used one instance less, or one more. */
    for (i = 3; i <= 9; i += 6) {
        r = make(2,"all_cairo_stwo",12,(size_t)i);
        assert(cvm_proof_unpadded(r.v,&r.cfg,ROWS,rows,&q,1) == CVM_BUILTIN);
        failed(&r,&q);
        drop(r);
    }
}

/* One instruction with an operand behind it, then jmp rel jump. */
static CvmError one(CvmWord lo, CvmWord hi, CvmWord operand, CvmWord jump, unsigned ext,
                    int fast, CvmUnpadded *q, Felt *result)
{
    static const size_t caps[] = {4,8,1,3,1,5,7,6,1,7,7,4};
    CvmConfig cfg = {"all_cairo_stwo",NULL,0,1,1,0,0,2};
    CvmRegs rows[8];
    CvmAddr a = {1,2};
    Felt code[4];
    CvmProgram *p;
    Cvm *v;
    CvmError e, before;
    int strict;
    e = before = CVM_OK;
    memset(code,0,sizeof code);
    code[0].limb[0] = lo;
    code[0].limb[1] = hi;
    code[1].limb[0] = operand;
    code[2].limb[0] = 0x010780017fff7fffUL;
    code[3].limb[0] = jump;
    p = cvm_program(code,4);
    assert(p);
    v = cvm_new(p,caps,12,ext);
    assert(v);
    for (strict = 0; strict < 2; ++strict) {
        cvm_require_v4(v,strict);
        e = cvm_proof_unpadded(v,&cfg,8,rows,q,fast);
        assert(v->strict_v4 == strict && (!strict || e == before));
        before = e;
    }
    if (!e) {
        assert(q->steps == 2 && rows[1].ap == 3 && q->return_base == 3 && q->return_end == 3);
        *result = cvm_read(v,a).as.f;
    } else assert(nothing(q));
    cvm_free(v);
    cvm_program_free(p);
    return e;
}

static void instructions(void)
{
    CvmUnpadded q;
    Felt x = SMALL(0);
    int fast;
    for (fast = 0; fast < 2; ++fast) {
        /* [ap] = [fp-1] + 5; ap++, on felts and on QM31. [fp-1] is 0. */
        assert(!one(0x482680017fff8000UL,0,5,0,0,fast,&q,&x) && x.limb[0] == 5);
        assert(!one(0xc82680017fff8000UL,1,5,0,CVM_QM31,fast,&q,&x) && x.limb[0] == 5);
        assert(one(0xc82680017fff8000UL,1,5,0,CVM_BLAKE|CVM_BLAKE_FINAL,fast,&q,&x) == CVM_EXTENSION);
        assert(one(0x482680017fff8000UL,0,5,1,0,fast,&q,&x) == CVM_INSTRUCTION);
        /* Not below 2^31-1. */
        assert(one(0xc82680017fff8000UL,1,0x7fffffffUL,0,CVM_QM31,fast,&q,&x) == CVM_OPERAND);
        /* ap++ and nothing else. Cairo has no such instruction, though its
         * bits have a meaning. */
        assert(one(0x080780017fff7fffUL,0,5,0,7,fast,&q,&x) == CVM_INSTRUCTION);
    }
}

/* cvm_complete alone: which cells it writes and what it refuses. */
static void complete(void)
{
    static const Felt code[] = {SMALL(1)};
    static const size_t caps[] = {1,1,12,6};
    static const Felt zero[3] = {SMALL(0),SMALL(0),SMALL(0)};
    CvmProgram *p;
    Cvm *v;
    CvmAddr a, stop;
    CvmValue x = {CVM_FELT,{{{0,0,0,0}}}};
    Felt out[3];
    int given;
    size_t i;
    p = cvm_program(code,1);
    assert(p);
    v = cvm_new(p,caps,4,0);
    assert(v && cvm_poseidon(out,zero));
    assert(!cvm_bind(v,2,CVM_POSEIDON) && !cvm_bind(v,3,CVM_RANGE128));
    a.seg = 2;
    /* No output is given, then each one alone, then a false one. */
    for (given = 2; given < 6; ++given) {
        cvm_reset(v);
        for (i = 0; i < 12; ++i) {
            a.off = i;
            x.as.f = i%6 < 3 ? zero[0] : out[i%6-3];
            if (i%6 < 3 || (int)(i%6) == given) assert(!cvm_write(v,a,x));
        }
        assert(cvm_size(v,2) == (given == 2 ? 9u : (size_t)given+7));
        assert(!cvm_validate(v,2,&stop) && stop.off == 12);
        assert(cvm_size(v,2) == (given == 2 ? 9u : (size_t)given+7));
        assert(!cvm_complete(v,2,&stop) && stop.seg == 2 && stop.off == 12);
        assert(cvm_size(v,2) == 12);
        for (i = 0; i < 12; ++i) assert(is(v,2,i,i%6 < 3 ? zero : out+(i%6-3)));
        assert(!cvm_complete(v,2,&stop) && stop.off == 12);
    }
    cvm_reset(v);
    x.as.f = zero[0];
    for (a.off = 0; a.off < 3; ++a.off) assert(!cvm_write(v,a,x));
    a.off = 4;
    assert(!cvm_write(v,a,x));
    assert(cvm_complete(v,2,&stop) == CVM_BUILTIN);
    cvm_reset(v);
    a.off = 1;
    assert(!cvm_write(v,a,x) && cvm_complete(v,2,&stop) == CVM_MISSING);
    a.seg = 3;
    assert(!cvm_write(v,a,x) && cvm_complete(v,3,&stop) == CVM_MISSING);
    cvm_free(v);
    cvm_program_free(p);
}

/* Enter after a gap, then mix immediate data, AP feedback and fixed FP
 * sources in either operand. The AP sources overlap previous outputs.
 * Distinct raw offsets must be counted even when their addresses alias. */
static void append_usage(void)
{
    static const CvmWord ops[] = {
        0x480680017fff8000UL,   /* push 13 */
        0x48307ffe7fff8000UL,   /* [ap-1] + [ap-2] */
        0x48327ffe7fff8000UL,   /* [fp-1] + [ap-2] */
        0x482880027fff8000UL    /* [ap-1] + [fp+2] */
    };
    CvmConfig cfg = {"plain",NULL,0,1,0,0,0,0};
    CvmRegs rows[2][64];
    CvmProof q[2];
    unsigned char seen[2][64];
    Felt code[64];
    CvmProgram *p;
    Cvm *v;
    size_t caps[2] = {0,64};
    size_t len, n, i, j;
    int fast;
    for (len = 2; len <= 12; ++len) {
        memset(code,0,sizeof code);
        code[0].limb[0] = 0x040780017fff7fffUL;
        code[1].limb[0] = 2;
        n = 2;
        for (i = 0; i < sizeof ops/sizeof ops[0]; ++i)
            for (j = 0; j < len; ++j) {
                code[n++].limb[0] = ops[i];
                if (!i) code[n++].limb[0] = 13;
            }
        cfg.finish = n;
        code[n].limb[0] = 0x010780017fff7fffUL;
        caps[0] = n+2;
        p = cvm_program(code,caps[0]);
        assert(p);
        v = cvm_new(p,caps,2,0);
        assert(v);
        for (fast = 0; fast <= 1; ++fast) {
            assert(!cvm_proof_run(v,&cfg,64,rows[fast],seen[fast],64,q+fast,fast));
            assert(q[fast].holes == 3 && q[fast].sizes[1] == 4+4*len);
            assert(q[fast].rc_min == 32766 && q[fast].rc_max == 32770);
        }
        assert(!memcmp(q,q+1,sizeof q[0]));
        assert(!memcmp(rows[0],rows[1],q[0].steps*sizeof rows[0][0]));
        assert(!memcmp(seen[0],seen[1],q[0].sizes[1]));
        cvm_free(v);
        cvm_program_free(p);
    }
}

/* Reserve a stack gap, write one cell and end in the canonical loop.
 * Two real instructions need 1,024 rows because 1,025 addresses were
 * never accessed. A power-of-two round-up alone would choose four. */
int main(void)
{
    Felt image[] = {
        {{0x040780017fff7fffUL,0,0,0}}, {{1024,0,0,0}},
        {{0x480680017fff8000UL,0,0,0}}, {{7,0,0,0}},
        {{0x010780017fff7fffUL,0,0,0}}, {{0,0,0,0}}
    };
    CvmConfig cfg = {"plain",NULL,0,1,0,0,0,4};
    CvmProof q;
    CvmProgram *p;
    Cvm *v;
    size_t caps[] = {6,1027};
    unsigned char seen[1027];
    CvmRegs trace[1024];
    size_t i;
    int fast;
    p = cvm_program(image,6);
    assert(p);
    v = cvm_new(p,caps,2,0);
    assert(v);
    for (fast = 0; fast < 2; ++fast) {
        assert(cvm_proof_run(v,&cfg,1023,trace,seen,sizeof seen,&q,fast) == CVM_LIMIT);
        assert(cvm_proof_run(v,&cfg,1024,trace,seen,1026,&q,fast) == CVM_LIMIT);
        assert(!cvm_proof_run(v,&cfg,1024,trace,seen,sizeof seen,&q,fast));
        assert(q.steps == 1024 && q.padding == 1022 && q.holes == 1025);
        assert(q.return_base == 1027 && q.sizes[0] == 6 && q.sizes[1] == 1027);
        assert(q.rc_min == 32767 && q.rc_max == 32769);
        assert(seen[1] && seen[1026] && !seen[0] && !seen[1025]);
        assert(trace[0].pc.off == 0 && trace[1].pc.off == 2);
        for (i = 2; i < 1024; ++i) {
            assert(!trace[i].pc.seg && trace[i].pc.off == 4);
            assert(trace[i].ap == 1027 && trace[i].fp == 2);
        }
    }
    cfg.proof = 0;
    assert(cvm_proof_run(v,&cfg,1024,trace,seen,sizeof seen,&q,1) == CVM_OPERAND);
    cfg.proof = 1;
    cfg.finish = 2;
    assert(cvm_proof_run(v,&cfg,1024,trace,seen,sizeof seen,&q,1) == CVM_INSTRUCTION);
    cvm_free(v);
    cvm_program_free(p);
    /* 2^k instances, at least 16, and none for a builtin without use. */
    unpadded(0,0,"all_cairo_stwo");
    unpadded(1,16,"stwo_no_ecop");
    unpadded(15,16,"all_cairo_stwo");
    unpadded(16,16,"stwo_no_ecop");
    unpadded(17,32,"all_cairo_stwo");
    unpadded(33,64,"stwo_no_ecop");
    refused();
    instructions();
    complete();
    append_usage();
    return 0;
}
