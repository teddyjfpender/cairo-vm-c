/* Differential BLAKE2s opcode replay, including failed runs and worker reuse.
 * Linux, GCC or Clang. Both shared libraries must match src/internal.h
 * (the product/1 VM layout), since we inspect the instruction counter.
 *
 * cc -O2 -std=c89 -Wall -Wextra -Werror -pedantic-errors -Isrc -Iinclude \
 *    bench/crypto/blake_replay.c -ldl -o build/blake-replay
 * build/blake-replay ../reference/build/libcvm.so build/libcvm.so 50000 123
 *
 * Append "chain" after the seed to test both exact and interrupted digest
 * chains with a separate row of state pointers.
 * Pass a different seed to explore new inputs. A failure prints the exact
 * seed for replay as a single trial. This is a differential check, not a
 * replacement for the independent RFC and hashlib checks in tests/blake.py.
 */
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"

#define MAX_STEPS 50
#define SEGMENTS 6
#define FUNCTIONS(X) \
    X(cvm_program) X(cvm_program_free) X(cvm_new) X(cvm_free) \
    X(cvm_hints) X(cvm_hints_free) X(cvm_run) X(cvm_run_hinted) \
    X(cvm_reset) X(cvm_start) X(cvm_write) X(cvm_bind) \
    X(cvm_require_v4) X(cvm_assigned_only)

#define DECLARE(name) __typeof__(&name) name;
typedef struct {
    void *handle;
    FUNCTIONS(DECLARE)
} Library;

typedef struct {
    CvmProgram *program;
    CvmHints *hints;
    Cvm *vm;
    CvmRegs rows[MAX_STEPS+2];
    CvmError status;
    size_t done;
} Run;

typedef struct {
    CvmValue stack[2+3*MAX_STEPS], state[8], message[16*MAX_STEPS];
    CvmRegs start;
    CvmAddr stop;
    size_t budget, occupied;
    int use_stop, trace, fast, host, strict, assigned;
} Input;

static unsigned long seed, trial_seed, steps, statuses[CVM_IDENTITY+1];
static int hinted, chain;

static unsigned stack_size(unsigned n)
{
    return 2+(chain ? 3 : 2)*n;
}

static void require(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr,"BLAKE replay failed (%s), seed %lu, hinted %d\n",
                what,trial_seed,hinted);
        exit(EXIT_FAILURE);
    }
}

static unsigned pick(unsigned limit)
{
    seed = seed*0xad3d5873731daa19UL + 1;
    return (unsigned)(seed >> 32) % limit;
}

/* Avoid casting between object and function pointers in ISO C. */
static Library open_library(const char *path)
{
    Library lib;
    void *symbol;

    lib.handle = dlopen(path,RTLD_NOW | RTLD_LOCAL);
    if (!lib.handle) {
        fprintf(stderr,"%s\n",dlerror());
        exit(EXIT_FAILURE);
    }
#define LOAD(name) \
    symbol = dlsym(lib.handle,#name); \
    require(symbol && sizeof symbol == sizeof lib.name,#name); \
    memcpy(&lib.name,&symbol,sizeof lib.name);
    FUNCTIONS(LOAD)
#undef LOAD
    return lib;
}

static CvmValue pointer(long seg, size_t off)
{
    CvmValue x;
    x.kind = CVM_PTR;
    x.as.p.seg = seg;
    x.as.p.off = off;
    return x;
}

static CvmValue number(void)
{
    CvmValue x;
    x.kind = CVM_FELT;
    memset(&x.as.f,0,sizeof x.as.f);
    x.as.f.limb[0] = pick(6) ? pick(UINT_MAX) : UINT_MAX;
    return x;
}

/* FP points to a shared initial state pointer and counter, then one
 * message pointer per step. AP walks a row of output pointers. A state
 * may instead start at one of the message blocks. */
static void program(Felt *code, unsigned n)
{
    unsigned i, last, k;

    memset(code,0,n*sizeof *code);
    for (i = 0; i < n; ++i) {
        last = pick(2);
        code[i].limb[0] = (last ? 0x080b000080008001UL : 0x880b000080008001UL)
            + ((32768UL+(chain ? n : 0)+i+2) << 32);
        code[i].limb[1] = last;
        if (chain) code[i].limb[0] += (2UL+i) << 16;
        else if (pick(4)) code[i].limb[0] += (2UL+pick(n)) << 16;
    }
    k = pick(n);
    switch (pick(20)) {
    case 0: code[k].limb[0] ^= 1UL << 59; break; /* do not advance AP */
    case 1: code[k].limb[0] ^= 1UL << pick(64); break;
    case 2: code[k].limb[1] = 4; break;
    case 3: code[k].limb[0] -= 4; break;        /* negative offset */
    case 4: code[k].limb[0] ^= 3UL << 51; break;
    case 5: code[k].limb[0] ^= 1UL << 49; break;
    }
}

static void inputs(Input *t, unsigned n, unsigned capacity)
{
    CvmValue *s, *x;
    unsigned i, left, j, message;

    memset(t,0,sizeof *t);
    s = t->stack;
    message = 2+(chain ? n : 0);
    t->start.ap = message+n;
    s[0] = pointer(2,0);
    s[1] = number();
    for (i = 0; i < n; ++i) {
        s[message+i] = pointer(3,16*i);
        s[message+n+i] = pointer(4,8*i);
        if (chain) {
            s[2+i] = i && pick(16) ? pointer(4,8*(i-1)) : pointer(2,0);
            if (i && !pick(50)) s[2+i] = pointer(4,pick(8*i));
            if (i > 1 && !pick(50)) s[message+i] = pointer(4,8*(i-2));
        }
    }
    for (i = 0; i < 8; ++i) t->state[i] = number();
    for (i = 0; i < 16*n; ++i) t->message[i] = number();
    /* Combine faults so a later malformed word cannot mask an earlier
     * failure. Include dependencies on prior output and overlapping writes. */
    for (left = pick(4); left; --left) {
        i = pick(n);
        j = message+n+i;
        switch (pick(16)) {
        case 0: s[2+i] = pointer(4,i ? 8*(i-1) : 0); break;
        case 1: s[j] = pointer(4,8*pick(n)); break;
        case 2: s[j] = pointer(4,ULONG_MAX-pick(12)); break;
        case 3: s[2+i] = pointer(3,ULONG_MAX-pick(12)); break;
        case 4: s[2+i] = pointer((long)pick(10)-2,i); break;
        case 5: s[j] = pointer((long)pick(10)-2,8*i); break;
        case 6: s[pick(stack_size(n))].kind = CVM_EMPTY; break;
        case 7: t->start.fp = pick(2) ? ULONG_MAX-pick(n) : pick(2*n); break;
        case 8: t->start.ap = pick(2) ? ULONG_MAX-pick(n) : pick(2*n); break;
        case 9: t->occupied = 1+pick(capacity); break;
        case 10: x = s+pick(stack_size(n)); *x = number(); break;
        default:
            x = pick(4) ? t->message+pick(16*n) : pick(2) ? s+1 : t->state+pick(8);
            switch (pick(4)) {
            case 0: x->kind = CVM_EMPTY; break;
            case 1: *x = pointer(1,i); break;
            case 2: *x = number(); x->as.f.limb[0] |= 1UL << 32; break;
            case 3: *x = number(); x->as.f.limb[1+pick(3)] = 1; break;
            }
        }
    }
    t->strict = pick(2);
    t->assigned = !pick(20);
    t->budget = pick(4) ? n : pick(n+3);
    t->stop.off = pick(n+2);
    t->use_stop = !pick(5);
    t->trace = !pick(6);
    t->fast = pick(8) != 0;
    t->host = pick(5) != 0;
}

static void load(const Library *lib, Cvm *v, long seg, const CvmValue *row, unsigned n)
{
    CvmAddr a;
    a.seg = seg;
    for (a.off = 0; a.off < n; ++a.off)
        if (row[a.off].kind)
            require(!lib->cvm_write(v,a,row[a.off]),"input write");
}

static void execute(const Library *lib, Run *r, const Input *t, unsigned n)
{
    CvmHost host = {0,NULL,NULL};
    Cvm *v = r->vm;
    const CvmAddr *stop;
    CvmAddr at;
    CvmValue prior;
    CvmRegs *trace;

    lib->cvm_reset(v);
    require(v->blakes == 0,"reset counter");
    lib->cvm_require_v4(v,t->strict);
    lib->cvm_assigned_only(v,0);
    load(lib,v,1,t->stack,stack_size(n));
    load(lib,v,2,t->state,8);
    load(lib,v,3,t->message,16*n);
    if (t->occupied) {
        at.seg = 4;
        at.off = t->occupied-1;
        prior.kind = CVM_FELT;
        memset(&prior.as.f,0,sizeof prior.as.f);
        require(!lib->cvm_write(v,at,prior),"output prefill");
    }
    lib->cvm_start(v,t->start);
    lib->cvm_assigned_only(v,t->assigned);
    memset(r->rows,0,sizeof r->rows);
    trace = t->trace ? r->rows : NULL;
    stop = t->use_stop ? &t->stop : NULL;
    if (hinted)
        r->status = lib->cvm_run_hinted(v,r->hints,t->host ? &host : NULL,
                                         t->budget,stop,trace,&r->done,t->fast);
    else
        r->status = lib->cvm_run(v,t->budget,stop,trace,&r->done,t->fast);
}

static int same_regs(CvmRegs a, CvmRegs b)
{
    return SAME(a.pc,b.pc) && a.ap == b.ap && a.fp == b.fp;
}

static int same_value(const CvmValue *a, const CvmValue *b)
{
    if (a->kind != b->kind) return 0;
    if (a->kind == CVM_PTR) return SAME(a->as.p,b->as.p);
    return !a->kind || !memcmp(a->as.f.limb,b->as.f.limb,sizeof a->as.f.limb);
}

static void compare(const Run *a, const Run *b, unsigned n)
{
    const Segment *x, *y;
    size_t i, j;

    require(a->status == b->status && (unsigned)a->status <= CVM_IDENTITY,"status");
    require(a->done == b->done,"step count");
    require(a->vm->blakes == b->vm->blakes,"compression count");
    require(same_regs(a->vm->r,b->vm->r),"exit registers");
    for (i = 0; i < MAX_STEPS+2; ++i)
        require(same_regs(a->rows[i],b->rows[i]),"trace");
    for (i = 0; i < SEGMENTS; ++i) {
        x = a->vm->segments+i;
        y = b->vm->segments+i;
        require(x->used == y->used && x->cap == y->cap,"segment length");
        /* Segment zero contains only the suffix after the immutable code. */
        for (j = 0; j < x->cap-(i == 0 ? n : 0); ++j)
            require(same_value(x->data+j,y->data+j),"memory");
    }
    ++statuses[a->status];
    steps += a->done;
}

static void trial(const Library lib[2])
{
    Felt code[MAX_STEPS];
    CvmHint hints[2];
    Run r[2];
    Input t;
    size_t caps[SEGMENTS], nh;
    unsigned n, ext, range;
    int i;

    trial_seed = seed;
    n = 1+pick(MAX_STEPS);
    program(code,n);
    caps[0] = n+32;
    caps[1] = 3*n+10;
    caps[2] = 8;
    caps[3] = 16*n;
    caps[4] = 8*n;
    caps[5] = 10;
    if (!pick(10)) caps[4] -= pick(8*n);
    ext = pick(10) ? 3 : pick(4);
    range = !pick(16);
    memset(hints,0,sizeof hints);
    hints[0].pc = pick(n);
    /* Unknown hints now fail at class load. Divide by zero supplies
     * a valid hint that fails at execution, including inside a chain. */
    hints[0].kind = pick(2) ? CVM_DIVMOD : CVM_LT;
    hints[0].out[0].fp = 1;
    hints[0].out[0].offset = stack_size(n);
    hints[1].pc = hints[0].pc+pick(n-(unsigned)hints[0].pc);
    hints[1].kind = CVM_DIVMOD;
    nh = pick(3);

    for (i = 0; i < 2; ++i) {
        r[i].program = lib[i].cvm_program(code,n);
        require(r[i].program != NULL,"program");
        r[i].hints = lib[i].cvm_hints(r[i].program,hints,nh);
        require(r[i].hints != NULL,"hints");
        r[i].vm = lib[i].cvm_new(r[i].program,caps,SEGMENTS,ext);
        require(r[i].vm != NULL,"worker");
        if (range) require(!lib[i].cvm_bind(r[i].vm,4,CVM_RANGE128),"range check");
    }
    for (hinted = 0; hinted < 2; ++hinted) {
        inputs(&t,n,(unsigned)caps[4]);
        for (i = 0; i < 2; ++i) execute(lib+i,r+i,&t,n);
        compare(r,r+1,n);
    }
    for (i = 0; i < 2; ++i) {
        lib[i].cvm_free(r[i].vm);
        lib[i].cvm_hints_free(r[i].hints);
        lib[i].cvm_program_free(r[i].program);
    }
}

static unsigned long parse(const char *s)
{
    char *end;
    unsigned long value;

    errno = 0;
    value = strtoul(s,&end,10);
    if (errno || *s < '0' || *s > '9' || *end) {
        fprintf(stderr,"Invalid unsigned integer %s\n",s);
        exit(EXIT_FAILURE);
    }
    return value;
}

int main(int argc, char **argv)
{
    Library lib[2];
    unsigned long count, initial, i;

    if (argc < 3 || argc > 6 || (argc == 6 && strcmp(argv[5],"chain"))) {
        fprintf(stderr,"Usage: %s baseline.so candidate.so [trials [seed [chain]]]\n",argv[0]);
        return EXIT_FAILURE;
    }
    chain = argc == 6;
    count = argc > 3 ? parse(argv[3]) : 50000;
    seed = initial = argc > 4 ? parse(argv[4]) : 131313;
    if (!count || count > ULONG_MAX/(2*(MAX_STEPS+2))) {
        fprintf(stderr,"Invalid trial count\n");
        return EXIT_FAILURE;
    }
    lib[0] = open_library(argv[1]);
    lib[1] = open_library(argv[2]);
    require(lib[0].handle != lib[1].handle,"use two different libraries");
    for (i = 0; i < count; ++i) trial(lib);
    printf("seed=%lu runs=%lu steps=%lu",initial,2*count,steps);
    for (i = 0; i <= CVM_IDENTITY; ++i)
        if (statuses[i]) printf(" status[%lu]=%lu",i,statuses[i]);
    puts("");
    dlclose(lib[1].handle);
    dlclose(lib[0].handle);
    return EXIT_SUCCESS;
}
