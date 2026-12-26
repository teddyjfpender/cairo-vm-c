/* Temporary segments, relocation and saved memory. Promises: moving the
 * temporary segments gives the memory that the rules describe or changes
 * nothing, and relocated and saved cells are all there, in order. */
#define CvmSink CvmCellSink
#include "encode.h"
#undef CvmSink
#include "input.h"
#include "builtin.h"
#include "temporary.h"

enum { SEGS = 5, TEMPS = 4, WIDTH = 24, IMAGE = 2 };
typedef struct { CvmValue cell[SEGS][2*WIDTH]; size_t size[SEGS]; } Memory;

static const size_t caps[SEGS] = {IMAGE+4,2*WIDTH,2*WIDTH,WIDTH,WIDTH};
static const size_t temps[TEMPS] = {WIDTH,WIDTH,4,0};

static CvmAddr at(long seg, size_t off)
{
    CvmAddr a;
    a.seg = seg;
    a.off = off;
    return a;
}

static int equal(const CvmValue *a, const CvmValue *b)
{
    if (a->kind != b->kind) return 0;
    if (a->kind == CVM_PTR) return a->as.p.seg == b->as.p.seg && a->as.p.off == b->as.p.off;
    return !a->kind || !memcmp(&a->as.f,&b->as.f,sizeof(Felt));
}

/* Follow the rules one by one. More steps than rules is a circle. */
static int resolve(const CvmAddr *rule, CvmAddr *a)
{
    int i;
    for (i = 0; a->seg < 0; ++i) {
        if (i == TEMPS || a->seg < -TEMPS || a->off > ~0UL-rule[-1-a->seg].off) return 0;
        a->off += rule[-1-a->seg].off;
        a->seg = rule[-1-a->seg].seg;
    }
    return 1;
}

static void copy(const Cvm *v, Memory *m)
{
    long i;
    size_t j;
    for (i = 0; i < SEGS; ++i) {
        m->size[i] = cvm_size(v,i);
        for (j = 0; j < 2*WIDTH; ++j) m->cell[i][j] = cvm_read(v,at(i,j));
    }
}

static int same(const Memory *a, const Memory *b)
{
    int i, j;
    for (i = 0; i < SEGS; ++i) {
        if (a->size[i] != b->size[i]) return 0;
        for (j = 0; j < 2*WIDTH; ++j) if (!equal(a->cell[i]+j,b->cell[i]+j)) return 0;
    }
    return 1;
}

/* The memory after the move, or 0 if the rules cannot hold. */
static int move(const Cvm *v, const CvmAddr *rule, Memory *m)
{
    CvmAddr a;
    CvmValue x, *to;
    long i;
    size_t j;
    for (i = 0; i < TEMPS; ++i) {
        a = at(-1-i,0);
        if (!resolve(rule,&a) || !a.seg || a.seg >= SEGS || a.seg == 3) return 0;
        if (cvm_size(v,-1-i) && (a.off > ~0UL-cvm_size(v,-1-i) ||
                                 a.off+cvm_size(v,-1-i) > caps[a.seg])) return 0;
    }
    for (i = 0; i < SEGS; ++i) for (j = 0; j < 2*WIDTH; ++j)
        if (m->cell[i][j].kind == CVM_PTR && !resolve(rule,&m->cell[i][j].as.p)) return 0;
    for (i = 0; i < TEMPS; ++i) for (j = 0; j < cvm_size(v,-1-i); ++j) {
        x = cvm_read(v,at(-1-i,j));
        if (!x.kind) continue;
        a = at(-1-i,j);
        resolve(rule,&a);
        if (x.kind == CVM_PTR && !resolve(rule,&x.as.p)) return 0;
        to = &m->cell[a.seg][a.off];
        if (to->kind && !equal(to,&x)) return 0;
        *to = x;
        if (m->size[a.seg] <= a.off) m->size[a.seg] = a.off+1;
    }
    return 1;
}

typedef struct { unsigned char data[SEGS*2*WIDTH*40]; size_t n; } Bytes;

static CvmError collect(void *context, const unsigned char *data, size_t n)
{
    Bytes *b;
    b = context;
    PROMISE(n <= sizeof b->data-b->n,"no more cells than the memory has");
    memcpy(b->data+b->n,data,n);
    b->n += n;
    return CVM_OK;
}

static unsigned long number(const unsigned char *p)
{
    unsigned long x;
    int i;
    for (x = 0, i = 7; i >= 0; --i) x = x << 8 | p[i];
    return x;
}

static void relocate(const Cvm *v, const Memory *m, Input *in)
{
    static Bytes b;
    static const CvmRange none[SEGS] = {{0,0}};
    CvmRange r[SEGS];
    const CvmValue *x;
    size_t sizes[SEGS], i, j, n;
    unsigned long base, key;
    Felt y;
    int spaced, fits;
    spaced = byte(in) & 1;
    for (i = 0; i < SEGS; ++i) sizes[i] = m->size[i]+(spaced ? below(in,16) : 0);
    PROMISE(!cvm_ranges(v,spaced ? sizes : NULL,r,SEGS),"finished memory has ranges");
    for (base = 1, i = 0; i < SEGS; base += sizes[i++])
        PROMISE(r[i].base == base && r[i].width == sizes[i],"segments follow each other");
    for (fits = 1, i = 0; i < SEGS; ++i) for (j = 0; j < 2*WIDTH; ++j) {
        x = &m->cell[i][j];
        if (x->kind == CVM_PTR && ((unsigned long)x->as.p.seg >= SEGS ||
            x->as.p.off > ~0UL-r[x->as.p.seg].base)) fits = 0;
    }
    b.n = 0;
    PROMISE((cvm_encode_memory(v,r,SEGS,collect,&b) == CVM_OK) == fits,
            "memory is relocated unless a pointer leaves the address space");
    PROMISE(cvm_encode_memory(v,none,SEGS,collect,&b),"foreign ranges are refused");
    if (!fits) return;
    for (n = i = 0; i < SEGS; ++i) for (j = 0; j < m->size[i]; ++j) {
        x = &m->cell[i][j];
        if (!x->kind) continue;
        PROMISE(n+40 <= b.n,"every cell is written");
        PROMISE(!cvm_relocate_cell(r,SEGS,at((long)i,j),&key) &&
                key == number(b.data+n) && key == r[i].base+j,"a cell has its address");
        y = x->kind == CVM_PTR ? small(r[x->as.p.seg].base+x->as.p.off) : x->as.f;
        for (key = 0; key < 4; ++key)
            PROMISE(number(b.data+n+8+8*key) == y.limb[key],"a cell has its value");
        n += 40;
    }
    PROMISE(n == b.n,"no cell is written twice");
}

static void save(const Cvm *v, const CvmProgram *program, const Memory *m)
{
    static Bytes b;
    static Memory loaded;
    Cvm *copied;
    CvmError e;
    CvmAddr p;
    size_t i, j;
    int inside;
    b.n = 0;
    if (cvm_encode_pie(v,collect,&b)) return;
    /* Loading is stricter: a pointer ends within the capacity. */
    for (inside = 1, i = 0; i < SEGS; ++i) for (j = 0; j < 2*WIDTH; ++j)
        if (m->cell[i][j].kind == CVM_PTR) {
            p = m->cell[i][j].as.p;
            if (p.off > caps[p.seg]) inside = 0;
        }
    copied = cvm_new(program,caps,SEGS,0);
    PROMISE(copied && !cvm_bind(copied,3,CVM_RANGE128),"a VM is created");
    e = cvm_load_pie(copied,b.data,b.n);
    PROMISE((e == CVM_OK) == inside,"a saved memory can be loaded if its pointers are in bounds");
    if (e) {
        cvm_free(copied);
        return;
    }
    copy(copied,&loaded);
    PROMISE(same(m,&loaded),"a saved memory loads unchanged");
    cvm_free(copied);
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static const Felt code[IMAGE] = {{{1,0,0,0}},{{2,0,0,0}}};
    static CvmProgram *program;
    static Cvm *v;
    static Memory old, expected, got;
    CvmAddr rule[TEMPS], a;
    CvmValue x;
    Input in;
    CvmError e;
    size_t i, n;
    in.data = data;
    in.left = size;
    if (!v) {
        program = cvm_program(code,IMAGE);
        v = program ? cvm_new(program,caps,SEGS,0) : NULL;
        PROMISE(v && !cvm_bind(v,3,CVM_RANGE128) && !cvm_temp_reserve(v,temps,TEMPS),
                "a VM with temporary segments is created");
    }
    cvm_reset(v);
    for (i = 0; i < TEMPS; ++i) {
        n = byte(&in);
        rule[i].seg = n < 160 ? 1+(long)(n%2)*(1+(long)(n & 2)) : n < 250 ? -1-(long)(n%5) : (long)(n%8)-1;
        rule[i].off = n < 250 ? below(&in,WIDTH) : bytes(&in,8);
    }
    for (n = 4+below(&in,60); n-- > 0;) {
        i = byte(&in);
        a = at((long)(i % (SEGS+TEMPS))-TEMPS,below(&in,WIDTH+2));
        if (i & 128) {
            x.kind = CVM_FELT;
            x.as.f = i & 64 ? small(byte(&in) & 1) : value(&in);
        } else {
            x.kind = CVM_PTR;
            i = byte(&in);
            x.as.p = at((long)(i % (SEGS+TEMPS))-TEMPS,i < 250 ? below(&in,4) : bytes(&in,8));
        }
        (void)cvm_write(v,a,x);
    }
    copy(v,&old);
    expected = old;
    i = (size_t)move(v,rule,&expected);
    e = cvm_temp_finish(v,rule,TEMPS);
    PROMISE((e == CVM_OK) == (int)i,"the move is accepted exactly if its rules hold");
    copy(v,&got);
    PROMISE(same(&got,i ? &expected : &old),"the move gives the memory of the rules, or nothing");
    PROMISE(e || cvm_temp_finish(v,rule,TEMPS),"a move happens once");
    if (e) {
        for (n = 0; n < TEMPS; ++n) rule[n] = at(1,2*WIDTH+n);
        cvm_reset(v);
        PROMISE(!cvm_temp_finish(v,rule,TEMPS),"empty segments fit everywhere");
        copy(v,&got);
    }
    relocate(v,&got,&in);
    save(v,program,&got);
    return 0;
}
