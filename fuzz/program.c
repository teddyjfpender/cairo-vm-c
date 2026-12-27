#include "program.h"
#include "circuit.h"
#include "dict.h"

/* Layout of the calldata, which programs read through a pointer. */
enum { VALUES = 0, BLAKE = 24, PACKED = 48, POINTS = 52, GATES = 56, TABLE = 80 };
/* Flag bits of an instruction word, above its three 16-bit offsets. */
enum { DST_FP = 1, OP0_FP = 2, IMM = 4, FP = 8, AP = 16, ADD = 32, MUL = 64,
       JUMP = 128, REL = 256, JNZ = 512, AP_ADD = 1024, AP_INC = 2048,
       CALL = 4096, RET = 8192, ASSERT = 16384 };
#define NONE ((size_t)-1)
#define ENTRY_GAS 10000         /* of Starknet 0.14.4 */

typedef struct { size_t pc, fp, ap; } Loop;

typedef struct {
    Program *p;
    Input *in;
    Cvm *v;
    CvmHost host;
    unsigned char used[CODE];
    size_t n; /* builtins */
    size_t region, loops, dict[4], dicts, last_word, last_width;
    Loop loop[4];
    CvmAddr last[3];
    unsigned last_flags;
    int over, syscalls;
} Build;

const Felt program_points[4] = {
    {{0x3d723d8bc943cfcaUL,0xdeacfd9b0d1819e0UL,0x7beced415a40f0c7UL,0x01ef15c18599971bUL}},
    {{0x2873000c36e8dc1fUL,0xde53ecd11abe43a3UL,0xb7be4801df46ec62UL,0x005668060aa49730UL}},
    {{0x551fde4050ca6804UL,0x716b0b1022947733UL,0x00ee1b87eb599f16UL,0x049ee3eba8c16007UL}},
    {{0xd0405d266e10268aUL,0x4e621062c0e056c1UL,0xf346d49d06ea0ed3UL,0x03ca0cfe4b3bc6ddUL}}
};

static CvmAddr at(size_t seg, size_t off)
{
    CvmAddr a;
    a.seg = (long)seg;
    a.off = off;
    return a;
}

static CvmValue pointer(size_t seg, size_t off)
{
    CvmValue x;
    x.kind = CVM_PTR;
    x.as.p = at(seg,off);
    return x;
}

static CvmValue number(Felt f)
{
    CvmValue x;
    x.kind = CVM_FELT;
    x.as.f = f;
    return x;
}

/* A program that has run out of room lacks the cells that it wanted to write.
 * They read as zero here, and so does the rest of a pointer. */
static CvmValue look(const Cvm *v, CvmAddr a)
{
    CvmValue x, y;
    x = cvm_read(v,a);
    memset(&y,0,sizeof y);
    y.kind = x.kind;
    if (x.kind == CVM_FELT) y.as.f = x.as.f;
    if (x.kind == CVM_PTR) y.as.p = x.as.p;
    return y;
}
static CvmValue cell(const Build *b, size_t i) { return look(b->v,at(1,i)); }
static size_t ap(const Build *b) { return cvm_regs(b->v).ap; }
static size_t pc(const Build *b) { return cvm_regs(b->v).pc.off; }

static void stop(Build *b, CvmError e)
{
    b->over = 1;
    b->p->end = e;
}

/* Frame layout, as in engine.c. */
static int has_arena(const Program *p)
{
    size_t i;
    for (i = 0; i < p->entry.count; ++i)
        if (p->entry.builtins[i] == CVM_ARENA) return 1;
    return 0;
}

size_t program_next_segment(const Program *p) { return p->entry.count+7+has_arena(p); }

size_t program_seeds(const Program *p, Seed *out, CvmRegs *start, CvmAddr *end)
{
    Seed *s;
    size_t i, n, arena;
    s = out;
    n = p->entry.count;
#define SEED(seg, off, x) (s->at = at(seg,off), s->value = (x), ++s)
    for (i = 0; i < n; ++i) {
        arena = p->entry.builtins[i] == CVM_ARENA ? 3 : 0;
        SEED(1,i,pointer(i+2,arena));
        if (!arena) continue;
        SEED(i+2,0,pointer(n+7,0));
        SEED(i+2,1,number(small(0)));
        SEED(i+2,2,number(small(0)));
    }
    SEED(1,n,number(small(p->gas-ENTRY_GAS)));
    SEED(1,n+1,pointer(n+3,0));
    SEED(1,n+2,pointer(n+4,0));
    SEED(1,n+3,pointer(n+4,p->cells));
    SEED(1,n+4,pointer(n+5,0));
    SEED(1,n+5,pointer(n+6,0));
    for (i = 0; i < p->cells; ++i) SEED(n+4,i,number(p->calldata[i]));
#undef SEED
    start->pc = at(0,p->entry.pc);
    start->ap = start->fp = n+6;
    *end = at(n+6,0);
    return (size_t)(s-out);
}

void program_start(const Program *p, Cvm *v)
{
    static Seed seeds[SEEDS];
    CvmRegs start;
    CvmAddr end;
    size_t i, n;
    n = program_seeds(p,seeds,&start,&end);
    cvm_reset(v);
    for (i = 0; i < n; ++i)
        PROMISE(!cvm_write(v,seeds[i].at,seeds[i].value),"an initial cell is accepted");
    cvm_start(v,start);
}

Cvm *program_vm(const Program *p, const CvmProgram *image)
{
    size_t caps[SEGMENTS], i, n;
    Cvm *v;
    n = p->entry.count;
    caps[0] = CODE+8;
    caps[1] = p->limits.stack;
    for (i = 2; i < SEGMENTS; ++i) caps[i] = p->limits.builtin_cells;
    caps[n+4] = CALLDATA;
    v = cvm_new(image,caps,SEGMENTS,7);
    PROMISE(v,"a VM is created");
    cvm_require_v4(v,1);
    for (i = 0; i < n; ++i)
        if (p->entry.builtins[i] != CVM_ARENA)
            PROMISE(!cvm_bind(v,(long)i+2,p->entry.builtins[i]),"a builtin is bound");
    PROMISE(!cvm_dict_reserve(v,p->limits.dict_keys,p->limits.dict_accesses),
            "dictionaries are reserved");
    PROMISE(!cvm_circuit_reserve(v,p->limits.gates),"circuits are reserved");
    PROMISE(!cvm_hint_points(v,p->points,2),"points on the curve are accepted");
    return v;
}

static void step(Build *b)
{
    CvmError e;
    CvmRegs r;
    size_t i;
    if (b->over) return;
    r = cvm_regs(b->v);
    if (r.pc.seg || r.pc.off >= CODE || !b->used[r.pc.off]) { stop(b,CVM_OK); return; }
    e = cvm_step(b->v);
    if (e) { stop(b,e); return; }
    if (++b->p->steps >= MAX_STEPS) { stop(b,CVM_OK); return; }
    /* Hints of code that runs again. New code gets them from hint(). */
    r = cvm_regs(b->v);
    if (r.pc.seg || r.pc.off >= CODE) return;
    for (i = 0; !b->over && i < b->p->hint_count; ++i)
        if (b->p->hints[i].pc == r.pc.off && (e = cvm_hint(b->v,b->p->hints+i,&b->host)))
            stop(b,e);
}


static void word(Build *b, size_t i, Felt x)
{
    b->p->code[i] = x;
    b->used[i] = 1;
    if (b->p->words <= i) b->p->words = i+1;
    if (cvm_write(b->v,at(0,i),number(x))) stop(b,CVM_OK);
}

/* Write one instruction at PC, unless earlier code is there, and run it. */
static void emit(Build *b, unsigned flags, int dst, int op0, int op1, const Felt *imm, int ext)
{
    Felt x;
    size_t i;
    if (b->over) return;
    i = pc(b);
    if (cvm_regs(b->v).pc.seg || i+2 >= CODE) { stop(b,CVM_OK); return; }
    if (!b->used[i] && !(imm && b->used[i+1])) {
        x = small(((CvmWord)(flags | (ext & 1 ? 32768U : 0)) << 48) |
                  ((CvmWord)((op1+32768) & 65535) << 32) |
                  ((CvmWord)((op0+32768) & 65535) << 16) | (CvmWord)((dst+32768) & 65535));
        x.limb[1] = (CvmWord)ext >> 1;
        word(b,i,x);
        if (imm) word(b,i+1,*imm);
        b->last_word = i;
        b->last_width = imm ? 2 : 1;
        b->last_flags = flags;
    }
    step(b);
}

/* Address a stack cell from FP or AP. Each round of a loop has a new AP and
 * must write new cells, so inside a loop there is only one right choice. */
static int from(Build *b, size_t i, int *fp)
{
    CvmRegs r;
    const Loop *l;
    r = cvm_regs(b->v);
    l = b->loops ? b->loop+b->loops-1 : NULL;
    if (i < r.fp) *fp = 1;
    else if (l && l->fp == r.fp) *fp = i+1 < l->ap;
    else *fp = (int)(byte(b->in) & 1);
    return (int)((long)i - (long)(*fp ? r.fp : r.ap));
}

static void hint(Build *b, const CvmHint *source)
{
    CvmHint *h;
    CvmError e;
    int i;
    if (b->over || b->p->hint_count == HINTS || pc(b)+1 >= CODE || b->used[pc(b)]) return;
    h = b->p->hints + b->p->hint_count++;
    *h = *source;
    h->pc = pc(b);
    if (b->p->words <= h->pc) b->p->words = h->pc+1;
    for (i = 0; i < 6; ++i) {
        if (h->args[i].a.fp == 2)
            h->args[i].a.offset = from(b,(size_t)h->args[i].a.offset,&h->args[i].a.fp);
        if (h->args[i].b.fp == 2)
            h->args[i].b.offset = from(b,(size_t)h->args[i].b.offset,&h->args[i].b.fp);
    }
    e = cvm_hint(b->v,h,&b->host);
    if (!e) return;
    /* A good instruction (ap += 1) must follow, or its failure at the same
     * step would hide that another VM accepts the hint. */
    b->p->code[h->pc] = small(0x040780017fff7fffUL);
    b->p->code[h->pc+1] = small(1);
    b->p->words = h->pc+2 > b->p->words ? h->pc+2 : b->p->words;
    stop(b,e);
}

/* [dst] = [a] op [k], where NONE as dst means [ap] and ap++. */
static void equation(Build *b, unsigned op, size_t dst, size_t a, size_t k, const Felt *imm)
{
    unsigned flags;
    int d, x, y, fp;
    flags = ASSERT | op;
    d = 0;
    x = y = -1;
    if (dst == NONE) flags |= AP_INC;
    else {
        d = from(b,dst,&fp);
        if (fp) flags |= DST_FP;
    }
    fp = 1;
    if (a != NONE) x = from(b,a,&fp);
    if (fp) flags |= OP0_FP;
    if (imm) {
        flags |= IMM;
        y = 1;
    } else {
        y = from(b,k,&fp);
        flags |= fp ? FP : AP;
    }
    b->last[2] = at(1,dst == NONE ? ap(b) : dst);
    b->last[0] = at(1,a);
    b->last[1] = at(1,imm ? NONE : k);
    emit(b,flags,d,x,y,imm,0);
}

static size_t push(Build *b, Felt x)
{
    equation(b,0,NONE,NONE,NONE,&x);
    return ap(b)-1;
}

/* [dst] = [[ptr]+off], in either direction. */
static void through(Build *b, size_t dst, size_t ptr, long off)
{
    unsigned flags;
    int d, x, fp;
    flags = ASSERT;
    d = 0;
    if (off < -32768 || off > 32767) return;
    if (dst == NONE) flags |= AP_INC;
    else {
        d = from(b,dst,&fp);
        if (fp) flags |= DST_FP;
    }
    x = from(b,ptr,&fp);
    if (fp) flags |= OP0_FP;
    emit(b,flags,d,x,(int)off,NULL,0);
}

static void advance(Build *b, unsigned long n)
{
    Felt x;
    x = small(n);
    emit(b,AP_ADD|IMM|OP0_FP|DST_FP,-1,-1,1,&x,0);
}

static int fits(const Felt *x, unsigned bits)
{
    Felt y;
    y = narrow(*x,bits);
    return !memcmp(&y,x,sizeof y);
}

/* A recent cell with a felt below 2^bits, or a pointer for bits = 0. */
static size_t pick(Build *b, unsigned bits)
{
    size_t i, n, top, skip;
    CvmValue x;
    top = ap(b);
    skip = below(b->in,16);
    for (n = 0; n < 48 && n < top; ++n) {
        i = top-1-(n+skip)%(top < 48 ? top : 48);
        x = cell(b,i);
        if (bits ? x.kind == CVM_FELT && fits(&x.as.f,bits) : x.kind == CVM_PTR) return i;
    }
    return NONE;
}

static size_t want(Build *b, unsigned bits)
{
    size_t i;
    i = byte(b->in) & 1 ? pick(b,bits) : NONE;
    return i == NONE ? push(b,narrow(value(b->in),bits)) : i;
}

/* Operands are chosen while AP still moves. Keep the cell itself, marked
 * with fp = 2, until hint() knows the registers. */
static CvmRef ref(size_t i)
{
    CvmRef r;
    r.fp = 2;
    r.offset = (int)i;
    return r;
}

/* A hint operand of any form whose value stays below 2^bits. */
static CvmExpr operand(Build *b, unsigned bits)
{
    CvmExpr e;
    CvmValue x, y;
    Felt sum;
    size_t i;
    unsigned form;
    memset(&e,0,sizeof e);
    form = below(b->in,8);
    if (form < 2) {
        e.kind = CVM_IMM;
        e.imm = narrow(value(b->in),bits);
        return e;
    }
    i = want(b,bits);
    x = cell(b,i);
    e.kind = CVM_DEREF;
    e.a = ref(i);
    if (form == 2 || form == 3) {
        e.imm = narrow(value(b->in),bits);
        if (form == 2) felt_add(&sum,&x.as.f,&e.imm);
        else felt_mul(&sum,&x.as.f,&e.imm);
        if (fits(&sum,bits)) e.kind = form == 2 ? CVM_ADD_IMM : CVM_MUL_IMM;
    } else if (form == 4 || form == 5) {
        i = want(b,bits);
        y = cell(b,i);
        e.b = ref(i);
        if (form == 4) felt_add(&sum,&x.as.f,&y.as.f);
        else felt_mul(&sum,&x.as.f,&y.as.f);
        if (fits(&sum,bits)) e.kind = form == 4 ? CVM_ADD_REF : CVM_MUL_REF;
    } else if (form == 6) {
        i = below(b->in,BLAKE);
        x = look(b->v,at(b->n+4,i));
        if (fits(&x.as.f,bits)) {
            e.kind = CVM_DOUBLE;
            e.a = ref(b->n+2);
            e.b.fp = 0;
            e.b.offset = (int)i;
        }
    }
    return e;
}

static CvmExpr buffer(Build *b, size_t i, size_t off)
{
    CvmExpr e;
    memset(&e,0,sizeof e);
    e.kind = off || (byte(b->in) & 1) ? CVM_ADD_IMM : CVM_DEREF;
    e.a = ref(i);
    e.imm = small(off);
    return e;
}

static CvmExpr immediate(size_t n)
{
    CvmExpr e;
    memset(&e,0,sizeof e);
    e.kind = CVM_IMM;
    e.imm = small(n);
    return e;
}

/* Run a hint with n results at AP and move AP past them. */
static void results(Build *b, CvmHint *h, int n)
{
    CvmValue x;
    Felt skip;
    int i;
    for (i = 0; i < n; ++i) {
        h->out[i].fp = 0;
        h->out[i].offset = i;
    }
    hint(b,h);
    if (b->over) return;
    x = cell(b,ap(b));
    if (n == 1 && x.kind == CVM_FELT && byte(b->in) & 1) {
        /* As compiled code does: jmp rel if [ap] != 0, ap++. */
        skip = small(2+below(b->in,4));
        emit(b,JNZ|IMM|OP0_FP|AP_INC,0,-1,1,&skip,0);
    } else advance(b,(unsigned long)n);
}

static size_t allocate(Build *b)
{
    CvmHint h;
    memset(&h,0,sizeof h);
    h.kind = byte(b->in) & 3 ? CVM_ALLOC : CVM_ALLOC_CONST;
    h.args[0] = immediate(1+below(b->in,40));
    results(b,&h,1);
    return ap(b)-1;
}

/* Index of a builtin of the frame, whose base is the same stack cell. */
static size_t builtin(const Build *b, CvmBuiltin kind)
{
    size_t i;
    for (i = 0; i < b->n; ++i) if (b->p->entry.builtins[i] == kind) return i;
    return NONE;
}

static size_t frontier(const Build *b, size_t i, size_t width)
{
    size_t used;
    used = cvm_size(b->v,(long)i+2);
    return (used+width-1)/width*width;
}

/* Write the inputs of one instance and read some of its results. */
static void instance(Build *b)
{
    static const struct { CvmBuiltin kind; unsigned inputs, width, bits; } row[] = {
        {CVM_RANGE128,1,1,128}, {CVM_RANGE96,1,1,96}, {CVM_BITWISE,2,5,251},
        {CVM_PEDERSEN,2,3,256}, {CVM_POSEIDON,3,6,256}, {CVM_KECCAK,8,16,200},
        {CVM_EC_OP,5,7,256}
    };
    size_t i, base, cells[8];
    unsigned k, j, order;
    k = below(b->in,sizeof row/sizeof *row);
    i = builtin(b,row[k].kind);
    if (i == NONE) return;
    base = frontier(b,i,row[k].width);
    order = byte(b->in);
    for (j = 0; j < row[k].inputs; ++j)
        if (row[k].kind != CVM_EC_OP || j == 4) cells[j] = want(b,row[k].bits);
        else cells[j] = push(b,program_points[order > 250 ? j%2 : j ^ (order & 2)]);
    for (j = 0; j < row[k].inputs; ++j) through(b,cells[j],i,(long)(base+j));
    for (; j < row[k].width; ++j)
        if (byte(b->in) & 1) through(b,NONE,i,(long)(base+j));
}

static void plain_hint(Build *b)
{
    /* A zero divisor is an error, so most divisors are odd. */
    static const struct { CvmHintKind kind; unsigned char in, out, bits, divisor; } row[] = {
        {CVM_LT,2,1,0,0}, {CVM_LE,2,1,0,0}, {CVM_LE_ADDR,2,1,0,0}, {CVM_SPLIT,3,2,0,1},
        {CVM_DIVMOD,2,2,0,1}, {CVM_WIDE,2,2,128,0}, {CVM_DIV256,4,4,128,2},
        {CVM_DIV512,6,6,128,4}, {CVM_SQRT,1,1,0,0}, {CVM_SQRT256,2,5,128,0},
        {CVM_FIELD_SQRT,1,1,0,0}, {CVM_U256_INV,4,6,128,2}, {CVM_POINT,0,2,0,0}
    };
    CvmHint h;
    size_t i;
    unsigned k, j;
    memset(&h,0,sizeof h);
    k = below(b->in,sizeof row/sizeof *row);
    h.kind = row[k].kind;
    for (j = 0; j < row[k].in; ++j) h.args[j] = operand(b,row[k].bits ? row[k].bits : 256);
    if (row[k].divisor && byte(b->in) < 250) {
        h.args[row[k].divisor].kind = CVM_IMM;
        /* 251 bits, because P-1 made odd is P, which is no felt. */
        h.args[row[k].divisor].imm = narrow(value(b->in),row[k].bits ? row[k].bits : 251);
        h.args[row[k].divisor].imm.limb[0] |= 1;
    }
    if ((h.kind == CVM_LE || h.kind == CVM_LE_ADDR) && byte(b->in) & 1) {
        i = pick(b,0);
        if (i != NONE) h.args[byte(b->in) & 1] = buffer(b,i,0);
    }
    results(b,&h,row[k].out);
}

static int before(const Felt *a, const Felt *b)
{
    int i;
    for (i = 3; i >= 0; --i) if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i];
    return 0;
}

static void arcs(Build *b)
{
    CvmHint h;
    CvmExpr larger;
    CvmValue low, high;
    size_t i, x, y;
    i = builtin(b,CVM_RANGE128);
    if (i == NONE) return;
    memset(&h,0,sizeof h);
    h.kind = CVM_ARCS;
    x = want(b,256);
    y = want(b,256);
    h.args[1] = buffer(b,x,0);
    h.args[2] = buffer(b,y,0);
    low = cell(b,x);
    high = cell(b,y);
    if (before(&high.as.f,&low.as.f) && byte(b->in) < 250) {
        larger = h.args[1];
        h.args[1] = h.args[2];
        h.args[2] = larger;
    }
    h.args[0] = buffer(b,i,frontier(b,i,1));
    hint(b,&h);
    memset(&h,0,sizeof h);
    h.kind = CVM_ARC_FIRST;
    results(b,&h,1);
    h.kind = CVM_ARC_SECOND;
    results(b,&h,1);
}

/* Walk the accesses at [ptr+off] in the order of (key, index). */
static void squash(Build *b, size_t ptr, size_t off, size_t n)
{
    CvmHint h;
    CvmAddr a;
    CvmValue key[256];
    size_t order[256], i, j, rc;
    int same;
    rc = builtin(b,CVM_RANGE128);
    if (!n || n > 256 || rc == NONE) return;
    a = cell(b,ptr).as.p;
    for (i = 0; i < n; ++i) {
        key[i] = look(b->v,at((size_t)a.seg,a.off+off+3*i));
        if (key[i].kind != CVM_FELT) return;
        for (j = i; j && before(&key[i].as.f,&key[order[j-1]].as.f); --j) order[j] = order[j-1];
        order[j] = i;
    }
    memset(&h,0,sizeof h);
    h.kind = CVM_DICT_SQUASH;
    h.args[0] = buffer(b,ptr,off);
    h.args[1] = immediate(3*n);
    h.args[2] = immediate(n);
    results(b,&h,2);
    for (i = 0; i < n && i < 14 && !b->over; ++i) {
        same = i+1 < n && !memcmp(&key[order[i]].as.f,&key[order[i+1]].as.f,sizeof(Felt));
        if (!i || memcmp(&key[order[i]].as.f,&key[order[i-1]].as.f,sizeof(Felt))) {
            h.kind = CVM_DICT_ACCESS;
            h.args[0] = buffer(b,rc,frontier(b,rc,1));
            hint(b,&h);
            h.kind = CVM_DICT_SKIP;
            results(b,&h,1);
        }
        if (same) {
            h.kind = CVM_DICT_DELTA;
            results(b,&h,1);
            h.kind = CVM_DICT_CONTINUE;
        } else {
            if (i+1 == n) break;
            h.kind = CVM_DICT_NEXT;
        }
        results(b,&h,1);
    }
}

/* A cell with the start of dictionary i. Its next access is at *next. */
static size_t dictionary_at(Build *b, size_t arena, size_t i, size_t *next)
{
    through(b,NONE,arena,-3);
    through(b,NONE,ap(b)-1,(long)(3*i));
    *next = (cvm_size(b->v,(long)b->dict[i])+2)/3*3;
    return ap(b)-1;
}

static void dictionary(Build *b)
{
    CvmHint h;
    CvmValue x;
    size_t i, k, used, arena, infos, dict, key;
    unsigned choice;
    arena = builtin(b,CVM_ARENA);
    if (arena == NONE) return;
    choice = byte(b->in);
    memset(&h,0,sizeof h);
    if (!b->dicts || (choice < 32 && b->dicts < 4)) {
        used = cvm_size(b->v,(long)arena+2);
        h.kind = CVM_DICT_ALLOC;
        h.args[0] = buffer(b,arena,used-3);
        k = b->host.next_segment;
        hint(b,&h);
        if (b->over) return;
        b->dict[b->dicts++] = k;
        /* The next record of the arena: infos, dictionaries, squashed. */
        through(b,NONE,arena,-3);
        infos = ap(b)-1;
        through(b,infos,arena,(long)used-3);
        through(b,push(b,small(b->dicts)),arena,(long)used-2);
        through(b,push(b,small(0)),arena,(long)used-1);
        return;
    }
    dict = dictionary_at(b,arena,choice % b->dicts,&k);
    if (b->over) return;
    if (choice > 224) {
        h.kind = CVM_DICT_INDEX;
        h.args[0] = buffer(b,dict,k);
        results(b,&h,1);
        squash(b,dict,0,k/3);
        return;
    }
    if (choice & 64 && k) {
        /* The same key once more. */
        through(b,NONE,dict,(long)(3*(choice%(k/3))));
        key = ap(b)-1;
    } else key = want(b,choice & 32 ? 8 : 256);
    through(b,key,dict,(long)k);
    h.kind = CVM_DICT_INIT;
    h.args[0] = buffer(b,dict,k);
    h.args[1].kind = CVM_DEREF;
    h.args[1].a = ref(key);
    hint(b,&h);
    i = want(b,256);
    through(b,i,dict,(long)k+2);
    h.kind = CVM_DICT_UPDATE;
    h.args[0] = buffer(b,dict,k+3);
    x = cell(b,i);
    if (x.kind == CVM_FELT) h.args[1].a = ref(i);
    hint(b,&h);
}

/* The hints of the compilers before Cairo 1.0.0-rc0, and DebugPrint. The
 * accesses may mix with those of dictionary(). */
static void old(Build *b)
{
    static const CvmHintKind checks[] = {
        CVM_OLD_NO_INDICES, CVM_OLD_ALL_ACCESSES, CVM_OLD_ALL_KEYS, CVM_OLD_THIRD_ARC,
        CVM_OLD_LT_INPUT
    };
    CvmHint h;
    CvmExpr swap;
    size_t arena, dict, key, x, k;
    unsigned n;
    memset(&h,0,sizeof h);
    n = byte(b->in);
    if (n < 48) {
        /* The end first, or one cell too many, is an error. */
        k = below(b->in,(unsigned)b->p->cells+1);
        h.kind = CVM_PRINT;
        h.args[0] = buffer(b,b->n+2,k);
        h.args[1] = buffer(b,b->n+3,n == 47);
        if (n == 46) {
            swap = h.args[0];
            h.args[0] = h.args[1];
            h.args[1] = swap;
        }
        hint(b,&h);
        return;
    }
    arena = builtin(b,CVM_ARENA);
    if (n < 96 || arena == NONE) {
        h.kind = checks[n%5];
        h.args[0] = operand(b,256);
        h.args[1] = operand(b,256);
        hint(b,&h);
        return;
    }
    if (!b->dicts) { dictionary(b); return; }
    dict = dictionary_at(b,arena,n%b->dicts,&k);
    if (b->over) return;
    if (n & 16 && k) {
        through(b,NONE,dict,(long)(3*(n%(k/3))));
        key = ap(b)-1;
    } else key = want(b,n & 8 ? 8 : 256);
    h.args[0] = buffer(b,dict,k);
    h.args[1].kind = CVM_DEREF;
    h.args[1].a = ref(key);
    if (n & 32) {
        h.kind = CVM_DICT_READ;
        results(b,&h,1);
        x = ap(b)-1;
        through(b,x,dict,(long)k+1);
    } else {
        x = n & 4 ? pick(b,0) : NONE;
        if (x == NONE) x = want(b,256);
        h.kind = CVM_DICT_WRITE;
        h.args[2].kind = CVM_DEREF;
        h.args[2].a = ref(x);
        hint(b,&h);
    }
    through(b,key,dict,(long)k);
    through(b,x,dict,(long)k+2);
}

/* Values, one modulus and a table of gates for the modulo builtins. */
static void circuit(Build *b)
{
    CvmHint h;
    size_t add, mul, values, adds, muls, i, k, m, offsets, width;
    Felt x;
    add = builtin(b,CVM_ADD_MOD);
    mul = builtin(b,CVM_MUL_MOD);
    if (add == NONE || mul == NONE) return;
    adds = below(b->in,5);
    muls = below(b->in,5);
    if (!(adds+muls)) return;
    values = allocate(b);
    for (i = 0; i < 12; ++i) through(b,want(b,96),values,(long)i);
    k = frontier(b,add,7);
    m = frontier(b,mul,7);
    x = narrow(value(b->in),96);
    if (byte(b->in) < 250) x.limb[0] |= 2; /* a modulus of 0 or 1 is an error */
    through(b,push(b,x),mul,(long)m);
    width = byte(b->in) < 224 ? 4 : byte(b->in) % 4;
    for (i = 1; i < 4; ++i) through(b,want(b,i < width ? 96 : 1),mul,(long)(m+i));
    through(b,values,mul,(long)m+4);
    x = small(GATES);
    equation(b,ADD,NONE,b->n+2,NONE,&x);
    offsets = ap(b)-1;
    if (adds) through(b,offsets,add,(long)k+5);
    x = small(3*adds);
    equation(b,ADD,NONE,offsets,NONE,&x);
    through(b,ap(b)-1,mul,(long)m+5);
    memset(&h,0,sizeof h);
    h.kind = CVM_CIRCUIT;
    h.args[0] = immediate(adds);
    h.args[1] = buffer(b,add,k);
    h.args[2] = immediate(muls);
    h.args[3] = buffer(b,mul,m);
    hint(b,&h);
}

/* Point AP at a fresh or repeated output and compress. */
static void blake(Build *b)
{
    CvmHint h;
    Felt x;
    size_t state, message, count;
    int fp, d, y, fp1, z, fp2;
    unsigned flags;
    x = small(BLAKE);
    equation(b,ADD,NONE,b->n+2,NONE,&x);
    state = ap(b)-1;
    x = small(BLAKE+below(b->in,9));
    equation(b,ADD,NONE,b->n+2,NONE,&x);
    message = ap(b)-1;
    count = want(b,32);
    memset(&h,0,sizeof h);
    h.kind = CVM_ALLOC;
    hint(b,&h);
    if (b->over) return;
    d = from(b,count,&fp);
    y = from(b,state,&fp1);
    z = from(b,message,&fp2);
    flags = AP_INC | (fp ? DST_FP : 0) | (fp1 ? OP0_FP : 0) | (fp2 ? FP : AP);
    emit(b,flags,d,y,z,NULL,1+(int)(byte(b->in) & 1));
}

static void packed(Build *b)
{
    size_t x, y;
    int d, z, fp, fp1;
    unsigned op;
    through(b,NONE,b->n+2,PACKED+(long)below(b->in,4));
    x = ap(b)-1;
    through(b,NONE,b->n+2,PACKED+(long)below(b->in,4));
    y = ap(b)-1;
    if (b->over) return;
    op = byte(b->in);
    d = from(b,x,&fp);
    z = from(b,y,&fp1);
    if (op & 2) emit(b,ASSERT|AP_INC|(op & 1 ? ADD : MUL)|(fp ? OP0_FP : 0)|(fp1 ? FP : AP),
                     0,d,z,NULL,3);
    else emit(b,ASSERT|AP_INC|(op & 1 ? ADD : MUL)|(fp ? DST_FP : 0)|(fp1 ? FP : AP),
              d,0,z,NULL,3);
}

static const Felt selectors[] = {
    {{0x74696f6e496e666fUL,0x4765744578656375UL,0,0}}, {{0x7261676552656164UL,0x53746fUL,0,0}},
    {{0x6167655772697465UL,0x53746f72UL,0,0}}, {{0x6d69744576656e74UL,0x45UL,0,0}},
    {{0x7261727943616c6cUL,0x4c6962UL,0,0}}
};

/* Answers of a host, close enough to go on building. The library gives
 * its own when the finished program runs. */
static CvmError answer(void *context, Cvm *v, CvmAddr a)
{
    static const int widths[] = {2,4,5,6,6};
    Build *b;
    CvmValue x;
    CvmError e;
    int op;
    b = context;
    x = look(v,a);
    if (x.kind != CVM_FELT) return CVM_HINT;
    for (op = 0; op < 5 && memcmp(&x.as.f,selectors+op,sizeof(Felt)); ++op) {}
    if (op == 5) return CVM_HINT;
    a.off += (CvmWord)widths[op];
    e = cvm_write(v,a,cell(b,b->n));
    ++a.off;
    if (!e) e = cvm_write(v,a,number(small(0)));
    ++a.off;
    if (!e && op == 1) e = cvm_write(v,a,number(b->p->state[0].value));
    if (!e && op == 0) {
        b->host.next_segment += 3;
        e = cvm_write(v,a,pointer(b->host.next_segment-1,0));
    }
    return e;
}

/* Without a host each system call gives its number back. */
CvmError program_echo(void *context, Cvm *v, CvmAddr a)
{
    CvmValue x;
    (void)context;
    x = look(v,a);
    if (x.kind != CVM_FELT) return CVM_HINT;
    ++a.off;
    return cvm_write(v,a,x);
}

static void syscall(Build *b)
{
    CvmHint h;
    size_t cells[6], k;
    unsigned op, i, n;
    if (!b->syscalls) {
        k = cvm_size(b->v,(long)b->n+3);
        n = byte(b->in);
        if (n < 250) through(b,want(b,256),b->n+1,(long)k); /* else no number */
        memset(&h,0,sizeof h);
        h.kind = CVM_SYSCALL;
        h.args[0] = buffer(b,b->n+1,k);
        hint(b,&h);
        if (n & 1) through(b,NONE,b->n+1,(long)k+1);
        return;
    }
    op = below(b->in,8);
    if (op > 4) op = op == 7 ? 3 : op-4;
    n = op == 0 ? 2 : op == 1 ? 4 : op == 2 ? 5 : 6;
    k = cvm_size(b->v,(long)b->n+3);
    cells[0] = push(b,selectors[op]);
    cells[1] = byte(b->in) & 15 ? b->n : want(b,64);
    if (op == 1 || op == 2) {
        cells[2] = push(b,small(byte(b->in) & 15 ? 0 : 1));
        cells[3] = push(b,b->p->state[below(b->in,3)].key);
        cells[4] = want(b,256);
    } else {
        cells[2] = cells[4] = b->n+2;
        cells[3] = cells[5] = b->n+(byte(b->in) & 1 ? 2 : 3);
        if (op == 4) cells[2] = cells[3] = want(b,256);
    }
    for (i = 0; i < n; ++i) through(b,cells[i],b->n+1,(long)(k+i));
    memset(&h,0,sizeof h);
    h.kind = CVM_SYSCALL;
    h.args[0] = buffer(b,b->n+1,k);
    hint(b,&h);
    if (!b->over && byte(b->in) & 1) through(b,NONE,b->n+1,(long)(k+n+1));
}

/* Any instruction word, or the last one with a few bits changed. */
static void wild(Build *b)
{
    Felt x;
    size_t i;
    if (b->over) return;
    i = pc(b);
    if (cvm_regs(b->v).pc.seg || i+2 >= CODE || b->used[i]) { step(b); return; }
    if (byte(b->in) & 1) {
        x = b->p->code[b->last_word];
        x.limb[0] ^= 1UL << (byte(b->in)%64);
        if (byte(b->in) & 1) x.limb[1] ^= 1;
    } else if (byte(b->in) & 1) {
        x = small(bytes(b->in,8));
        x.limb[1] = byte(b->in) & 1;
    } else x = value(b->in);
    word(b,i,x);
    if (byte(b->in) & 1 && !b->used[i+1]) word(b,i+1,value(b->in));
    step(b);
}

/* Give a known sum or product and one operand. The other is a hole. */
static void deduce(Build *b)
{
    size_t dst, known, hole;
    unsigned op;
    op = byte(b->in);
    if (op & 4) {
        dst = pick(b,0);
        known = b->n+2;
        if (dst == NONE || cell(b,dst).as.p.seg != (long)b->n+4) dst = b->n+3;
    } else {
        dst = want(b,256);
        known = want(b,256);
    }
    hole = ap(b)+below(b->in,3);
    if (op & 1) equation(b,op & 6 ? ADD : MUL,dst,hole,known,NULL);
    else if (op & 6) equation(b,ADD,dst,known,hole,NULL);
    else if (op & 8) equation(b,0,dst,NONE,hole,NULL);
    else equation(b,MUL,dst,known,hole,NULL);
    if (!b->over) advance(b,hole+1-ap(b));
}

static void jump(Build *b)
{
    Felt to;
    size_t i;
    unsigned kind;
    int d, fp;
    if (b->over) return;
    kind = byte(b->in);
    to = small(2+below(b->in,5));
    if (kind < 96) emit(b,REL|IMM|OP0_FP|DST_FP,-1,-1,1,&to,0);
    else if (kind < 224) {
        i = pick(b,256);
        if (i == NONE) i = push(b,value(b->in));
        d = from(b,i,&fp);
        emit(b,JNZ|IMM|OP0_FP|(fp ? DST_FP : 0)|(kind & 1 ? AP_INC : 0),d,-1,1,&to,0);
    } else {
        /* A return address or another pointer into the code. */
        for (i = ap(b); i-- > 0;)
            if (cell(b,i).kind == CVM_PTR && !cell(b,i).as.p.seg) break;
        if (i == NONE) return;
        d = from(b,i,&fp);
        if (kind & 1) emit(b,CALL|JUMP|(fp ? FP : AP),0,1,d,NULL,0);
        else emit(b,JUMP|OP0_FP|DST_FP|(fp ? FP : AP),-1,-1,d,NULL,0);
    }
}

static void call(Build *b)
{
    Felt to, here;
    size_t target;
    if (b->over) return;
    if (byte(b->in) & 3 || b->region <= 512) {
        target = b->region;
        if (target+64 > CODE) return;
        b->region += 64;
    } else target = 512+64*(size_t)below(b->in,(unsigned)((b->region-512)/64));
    to = small(target);
    here = small(pc(b));
    felt_sub(&to,&to,&here);
    emit(b,CALL|REL|IMM,0,1,1,&to,0);
}

static void loop(Build *b)
{
    Felt x;
    Loop *l;
    CvmRegs r;
    size_t counter;
    int back;
    if (b->over) return;
    r = cvm_regs(b->v);
    l = b->loops ? b->loop+b->loops-1 : NULL;
    if (l && l->fp == r.fp && byte(b->in) & 3) {
        --b->loops;
        if (r.ap < l->ap) return;
        /* The counter is just below the AP at which each round starts. */
        x = small(1);
        felt_neg(&x,&x);
        counter = l->ap-1;
        emit(b,ASSERT|AP_INC|IMM|ADD,0,(int)((long)counter-(long)r.ap),1,&x,0);
        if (b->over) return;
        back = (int)((long)l->pc-(long)pc(b));
        x = small((CvmWord)-back);
        felt_neg(&x,&x);
        emit(b,JNZ|IMM|OP0_FP,-1,-1,1,&x,0);
    } else if (b->loops < 4) {
        push(b,small(2+below(b->in,12)));
        if (b->over) return;
        r = cvm_regs(b->v);
        l = b->loop+b->loops++;
        l->pc = r.pc.off;
        l->fp = r.fp;
        l->ap = r.ap;
    }
}

/* Copy cells to consecutive places behind one pointer. */
static void store(Build *b)
{
    CvmAddr a;
    size_t p, i, used;
    unsigned n;
    p = pick(b,0);
    if (p == NONE || cell(b,p).as.p.seg <= (long)b->n+6) p = allocate(b);
    if (b->over) return;
    a = cell(b,p).as.p;
    if (a.seg <= 1) return;
    used = cvm_size(b->v,a.seg);
    i = byte(b->in) & 3 ? pick(b,256) : pick(b,0);
    if (i == NONE) return;
    for (n = 1+below(b->in,6); n-- > 0; ++i, ++used)
        if (cell(b,i).kind && used >= a.off) through(b,i,p,(long)(used-a.off));
}

static void load(Build *b)
{
    CvmAddr a, target;
    size_t p, used;
    int tries;
    p = pick(b,0);
    if (p == NONE || b->over) return;
    a = target = cell(b,p).as.p;
    used = cvm_size(b->v,a.seg);
    if (!used) return;
    target.off = bytes(b->in,2)%used;
    for (tries = 64; tries && !look(b->v,target).kind; --tries)
        target.off = (target.off+1)%used;
    if (!tries && byte(b->in) < 250) return;
    through(b,NONE,p,(long)target.off-(long)a.off);
}

/* The same relation once more, now with every cell assigned. */
static void check(Build *b)
{
    if (b->last_width == 1 && b->last[1].off != NONE && b->last_flags & ASSERT &&
        b->last_flags & (FP|AP))
        equation(b,b->last_flags & (ADD|MUL),b->last[2].off,b->last[0].off,b->last[1].off,NULL);
}

static void choose(Build *b)
{
    CvmValue x;
    Felt f;
    size_t i, k;
    unsigned n;
    switch (byte(b->in) % 32) {
    case 0: case 1: push(b,value(b->in)); break;
    case 2: case 3:
        i = pick(b,byte(b->in) & 1 ? 256 : 0);
        if (i != NONE) equation(b,0,NONE,NONE,i,NULL);
        break;
    case 4: case 5: case 6: case 7:
        i = want(b,256);
        n = byte(b->in);
        if (n & 1) equation(b,n & 2 ? ADD : MUL,NONE,i,want(b,256),NULL);
        else {
            f = value(b->in);
            equation(b,n & 2 ? ADD : MUL,NONE,i,NONE,&f);
        }
        break;
    case 8: case 9: /* one instruction many times */
        i = b->last_word;
        for (n = 2+below(b->in,9); n-- > 0 && !b->over;) {
            if (!(b->last_flags & AP_INC) || !(b->last_flags & ASSERT) || pc(b)+2 >= CODE) break;
            if (b->used[pc(b)]) break;
            k = pc(b);
            word(b,k,b->p->code[i]);
            if (b->last_width == 2 && !b->over) word(b,k+1,b->p->code[i+1]);
            step(b);
        }
        break;
    case 10: deduce(b); break;
    case 11: check(b); break;
    case 12: case 13: load(b); break;
    case 14: case 15: store(b); break;
    case 16: /* pointer arithmetic */
        i = pick(b,0);
        if (i == NONE) break;
        f = small(below(b->in,24));
        n = byte(b->in);
        if (n & 1 && (n > 250 || f.limb[0] <= cell(b,i).as.p.off)) felt_neg(&f,&f);
        equation(b,ADD,NONE,i,NONE,&f);
        break;
    case 17: advance(b,below(b->in,6)); break;
    case 18: jump(b); break;
    case 19: call(b); break;
    case 20: if (cvm_regs(b->v).fp != b->n+6) emit(b,RET|OP0_FP|DST_FP|FP|JUMP,-2,-1,-1,NULL,0); break;
    case 21: case 22: loop(b); break;
    case 23: plain_hint(b); break;
    case 24: old(b); break;
    case 25: instance(b); break;
    case 26:
        n = byte(b->in);
        if (n < 64) arcs(b);
        else if (b->p->cells > TABLE)
            squash(b,b->n+2,TABLE,1+n%((b->p->cells-TABLE)/3));
        break;
    case 27: dictionary(b); break;
    case 28: circuit(b); break;
    case 29:
        if (byte(b->in) & 1) blake(b);
        else packed(b);
        break;
    case 30: syscall(b); break;
    default:
        if (byte(b->in) < 248) { /* compare two equal cells */
            i = pick(b,256);
            if (i == NONE) break;
            x = cell(b,i);
            equation(b,0,i,NONE,NONE,&x.as.f);
        } else wild(b);
    }
}

/* Leave all calls, then return what a Cairo 1 entry point returns. */
static void finish(Build *b)
{
    CvmAddr end;
    CvmRegs r;
    Felt f;
    size_t i, size;
    for (i = 0; i < 64 && !b->over; ++i) {
        r = cvm_regs(b->v);
        if (r.pc.seg || r.pc.off >= CODE) return;
        if (b->used[r.pc.off]) step(b);
        else if (r.fp == b->n+6) break;
        else emit(b,RET|OP0_FP|DST_FP|FP|JUMP,-2,-1,-1,NULL,0);
    }
    if (b->over || i == 64) return;
    size = cvm_size(b->v,1);
    if (size > ap(b)) advance(b,size-ap(b));
    for (i = 0; i < b->n; ++i) {
        end.off = cvm_size(b->v,(long)i+2);
        if (b->p->entry.builtins[i] == CVM_ARENA) end.off -= 3;
        else if (cvm_validate(b->v,(long)i+2,&end)) return;
        f = small(end.off);
        equation(b,ADD,NONE,i,NONE,&f);
    }
    equation(b,0,NONE,NONE,b->n,NULL);
    f = small(cvm_size(b->v,(long)b->n+3));
    equation(b,ADD,NONE,b->n+1,NONE,&f);
    push(b,small(byte(b->in) & 1));
    equation(b,0,NONE,NONE,b->n+2,NULL);
    equation(b,0,NONE,NONE,b->n+3,NULL);
    emit(b,RET|OP0_FP|DST_FP|FP|JUMP,-2,-1,-1,NULL,0);
}

static void fill(Program *p, Input *in)
{
    unsigned long seed;
    unsigned mode;
    size_t i, k;
    Felt x;
    for (i = 0; i < 4; ++i) p->calldata[VALUES+i] = value(in);
    seed = bytes(in,2);
    for (; i < BLAKE; ++i) {
        for (k = 0; k < 4; ++k) p->calldata[i].limb[k] = mix(&seed);
        p->calldata[i] = narrow(p->calldata[i],i & 1 ? 251 : 128);
    }
    for (; i < PACKED; ++i) p->calldata[i] = small(mix(&seed) >> 32);
    for (; i < POINTS; ++i) {
        /* Four 31-bit coordinates at the bits 0, 36, 72 and 108. */
        x = small(mix(&seed)%0x7fffffffUL);
        k = mix(&seed)%0x7fffffffUL;
        x.limb[0] |= k << 36;
        x.limb[1] = k >> 28 | (mix(&seed)%0x7fffffffUL) << 8;
        k = mix(&seed)%0x7fffffffUL;
        x.limb[1] |= k << 44;
        x.limb[2] = k >> 20;
        p->calldata[i] = x;
    }
    for (k = 0; k < 4; ++k, ++i) p->calldata[i] = program_points[k];
    /* Operands of a gate are earlier values, or for an inverse the first
     * operand is new and the other two are known. */
    for (k = 0; k < 8; ++k) {
        mode = byte(in);
        p->calldata[i++] = small(4*(mode & 64 ? 3+k : (mode & 7)%(3+k)));
        p->calldata[i++] = small(4*((mode >> 3 & 7)%(3+k)));
        p->calldata[i++] = small(4*(mode & 64 ? mode%(3+k) : 3+k));
    }
    mode = byte(in);
    k = mode < 128 ? 0 : mode < 224 ? 1+mode%24 : 120+mode;
    if (k > 200) k = 200;
    for (; k-- > 0; i += 3) {
        p->calldata[i] = narrow(small(mix(&seed)),mode & 1 ? 8 : 3);
        if (mode & 2 && !k) p->calldata[i] = value(in);
        p->calldata[i+1] = p->calldata[i+2] = small(0);
    }
    p->cells = i;
}

/* How far programs get, printed at exit when FUZZ_STATS is set. */
static unsigned long built, steps, ten, ended[CVM_IDENTITY+1], hinted[CVM_HINT_COUNT];

static void report(void)
{
    const CvmHintInfo *row;
    size_t n = 0;
    int i;
    printf("programs %lu, steps %lu, %.1f each, ten or more %.1f%%\n",built,steps,
           (double)steps/(double)built,100.0*(double)ten/(double)built);
    for (i = 0; i <= CVM_IDENTITY; ++i)
        if (ended[i]) printf("  ended by %s: %.1f%%\n",i ? cvm_error((CvmError)i) : "nothing",
                             100.0*(double)ended[i]/(double)built);
    for (i = 0; i < CVM_HINT_COUNT && !hinted[i]; ++i) {}
    if (i == CVM_HINT_COUNT) return;
    for (row = cvm_hint_info(0); row && !row->refused; row = cvm_hint_info(++n))
        printf("hint %s: %lu\n",row->name,hinted[row->kind]);
}

void program_hints(const CvmHint *hints, size_t n)
{
    while (n-- > 0) ++hinted[hints[n].kind];
}

void program_count(size_t done, CvmError end)
{
    static int wanted = -1;
    if (wanted < 0 && (wanted = getenv("FUZZ_STATS") != NULL)) atexit(report);
    ++built;
    steps += done;
    ten += done >= 10;
    ++ended[end];
}

void program_build(Program *p, Input *in, int syscalls)
{
    static const CvmBuiltin order[] = {
        CVM_PEDERSEN, CVM_RANGE128, CVM_BITWISE, CVM_EC_OP, CVM_POSEIDON,
        CVM_ARENA, CVM_RANGE96, CVM_ADD_MOD, CVM_MUL_MOD, CVM_KECCAK
    };
    static Build b;
    CvmProgram *image;
    CvmHint h;
    unsigned mask;
    size_t i, j;
    memset(p,0,sizeof *p);
    memset(&b,0,sizeof b);
    mask = byte(in) ^ 255;
    /* Contracts do not have the last one. */
    for (i = 0; i < sizeof order/sizeof *order-(syscalls != 0); ++i)
        if (i < 6 ? mask >> i & 1 : mask >> (i < 9 ? 6 : 7) & 1)
            p->entry.builtins[p->entry.count++] = order[i];
    p->entry.kind = CVM_EXTERNAL;
    p->entry.selector = small(1);
    p->entry.pc = 1;
    for (i = 0; i < 4; ++i) p->points[i] = program_points[i];
    for (i = 0; i < 3; ++i) {
        p->state[i].key = small(7*i+1);
        p->state[i].value = small(i);
    }
    mask = byte(in);
    p->gas = mask & 2 ? ENTRY_GAS+20000 : 100000000;
    p->limits.segments = SEGMENTS;
    p->limits.stack = mask & 12 ? 4096 : 64+mask;
    p->limits.builtin_cells = mask & 48 ? 256 : 64;
    p->limits.steps = MAX_STEPS+1;
    p->limits.accesses = 32;
    p->limits.events = p->limits.messages = p->limits.points = 4;
    p->limits.calls = 16;
    p->limits.words = 4096;
    p->limits.cache_pairs = mask & 64 ? 8 : 0;
    p->limits.dict_keys = 24;
    p->limits.dict_accesses = 256;
    p->limits.gates = 8;
    fill(p,in);
    p->limits.cells = p->cells > 256 ? p->cells : 256;
    b.p = p;
    b.in = in;
    b.n = p->entry.count;
    b.region = 512;
    b.syscalls = syscalls;
    b.host.next_segment = program_next_segment(p);
    b.host.syscall = syscalls ? answer : program_echo;
    b.host.context = &b;
    p->words = 2;
    image = cvm_program(p->code,1);
    PROMISE(image,"a program is created");
    b.v = program_vm(p,image);
    program_start(p,b.v);
    while (!b.over && in->left) {
        if (cvm_regs(b.v).pc.seg) break;
        if (pc(&b) < CODE && b.used[pc(&b)]) step(&b);
        else choose(&b);
    }
    finish(&b);
    cvm_free(b.v);
    cvm_program_free(image);
    /* The table of hints is ordered by PC, and by age at one PC. */
    for (i = 1; i < p->hint_count; ++i) {
        h = p->hints[i];
        for (j = i; j && p->hints[j-1].pc > h.pc; --j) p->hints[j] = p->hints[j-1];
        p->hints[j] = h;
    }
    program_count(p->steps,p->end);
}
