/* One generated program in the C VM and in the stock Rust VM. Promises:
 * equal registers after every step, equal memory, the same builtin results
 * and a failure at the same step. The loops of the C VM (checked, fast
 * with a trace, fast without one, a replay of finished memory) agree with
 * each other in everything, including the error. peer/src/lib.rs lists
 * what differs between the two by design. */
#include "circuit.h"
#include "dict.h"
#include "program.h"

typedef struct {
    const Felt *code; size_t words;
    const CvmHint *hints; size_t hint_count;
    const Seed *seeds; size_t seed_count;
    const CvmBuiltin *builtins; size_t builtin_count;
    const Felt *points; size_t pairs;
    size_t segments;
    CvmRegs start;
    CvmAddr stop;
} Case;
typedef struct Peer Peer;
enum { BUDGET, STOP, REJECTED, CRASHED };
Peer *peer_new(const Case *c);
int peer_run(Peer *peer, size_t budget, CvmRegs *trace, size_t *done);
size_t peer_size(Peer *peer, size_t seg);
CvmValue peer_cell(const Peer *peer, CvmAddr a);
long peer_builtin(Peer *peer, size_t seg);
void peer_free(Peer *peer);

#ifdef CVM_AUDIT_LOOP
CvmError cvm_observe_hinted(Cvm *v, const CvmHints *h, CvmHost *host, size_t budget,
                            const CvmAddr *stop, CvmRegs *trace, size_t *done);
#endif

/* Marks a report about the other VM. run.py keeps such inputs private. */
#define PEER(c, text) do { if (!(c)) { \
    fprintf(stderr,"%s:%d: the two VMs differ: %s\n",__FILE__,__LINE__,text); \
    abort(); } } while (0)

typedef struct {
    Cvm *v;
    CvmError error;
    size_t done;
    CvmRegs trace[MAX_STEPS+2];
} Run;

static Program p;
static Seed seeds[SEEDS+1];
static Case program;
static CvmHints *hints;

static int same_regs(const CvmRegs *a, const CvmRegs *b)
{
    return a->pc.seg == b->pc.seg && a->pc.off == b->pc.off && a->ap == b->ap && a->fp == b->fp;
}

static int same(const CvmValue *a, const CvmValue *b)
{
    if (a->kind != b->kind) return 0;
    if (a->kind == CVM_PTR) return a->as.p.seg == b->as.p.seg && a->as.p.off == b->as.p.off;
    return !a->kind || !memcmp(&a->as.f,&b->as.f,sizeof(Felt));
}

static int same_memory(const Cvm *a, const Cvm *b)
{
    CvmAddr i;
    CvmValue x, y;
    for (i.seg = 0; i.seg < SEGMENTS; ++i.seg) {
        if (cvm_size(a,i.seg) != cvm_size(b,i.seg)) return 0;
        for (i.off = 0; i.off < cvm_size(a,i.seg); ++i.off) {
            x = cvm_read(a,i);
            y = cvm_read(b,i);
            if (!same(&x,&y)) return 0;
        }
    }
    return 1;
}

static int has_pointer(const Cvm *v, long seg)
{
    CvmAddr a;
    a.seg = seg;
    for (a.off = 0; a.off < cvm_size(v,seg); ++a.off)
        if (cvm_read(v,a).kind == CVM_PTR) return 1;
    return 0;
}

static void start(Run *r)
{
    size_t i;
    cvm_reset(r->v);
    for (i = 0; i < program.seed_count; ++i)
        PROMISE(!cvm_write(r->v,seeds[i].at,seeds[i].value),"an initial cell is accepted");
    cvm_start(r->v,program.start);
}

enum { CHECKED, TRACED, UNTRACED, OBSERVED, SPLIT, LOOPS };

static void run(Run *r, size_t budget, int loop)
{
    CvmHost host;
    size_t first, more;
    memset(&host,0,sizeof host);
    host.next_segment = program.segments;
    host.syscall = program_echo;
    start(r);
    r->done = more = 0;
    if (loop == CHECKED || loop == TRACED)
        r->error = cvm_run_hinted(r->v,hints,&host,budget,&program.stop,r->trace,&r->done,
                                  loop == TRACED);
#ifdef CVM_AUDIT_LOOP
    else if (loop == OBSERVED)
        r->error = cvm_observe_hinted(r->v,hints,&host,budget,&program.stop,r->trace,&r->done);
#endif
    else {
        /* In two parts, which must not show. */
        first = loop == SPLIT ? p.words % (budget+1) : budget;
        r->error = cvm_run_hinted(r->v,hints,&host,first,&program.stop,NULL,&r->done,1);
        if (!r->error && r->done == first && first < budget) {
            r->error = cvm_run_hinted(r->v,hints,&host,budget-first,&program.stop,NULL,&more,1);
            r->done += more;
        }
    }
}

static void compare_loops(const Run *checked, Run *r, size_t budget)
{
    static const char *const names[] = {"checked","fast traced","fast","fast observed","fast in two parts"};
    CvmRegs a, b;
    CvmError e;
    size_t i, done;
    int loop;
    a = cvm_regs(checked->v);
    for (loop = TRACED; loop < LOOPS; ++loop) {
#ifndef CVM_AUDIT_LOOP
        if (loop == OBSERVED) continue;
#endif
        run(r,budget,loop);
        b = cvm_regs(r->v);
        if (r->error != checked->error || r->done != checked->done || !same_regs(&a,&b)) {
            fprintf(stderr,"%s loop: %s after %lu steps, checked loop: %s after %lu\n",names[loop],
                    cvm_error(r->error),(unsigned long)r->done,cvm_error(checked->error),
                    (unsigned long)checked->done);
            PROMISE(0,"all loops end alike");
        }
        PROMISE(same_memory(checked->v,r->v),"all loops leave the same memory");
        if (loop == TRACED || loop == OBSERVED)
            for (i = 0; i < r->done; ++i)
                PROMISE(same_regs(r->trace+i,checked->trace+i),"all loops give one trace");
    }
    if (checked->error) {
        run(r,checked->done,CHECKED);
        PROMISE(!r->error && r->done == checked->done,"a shorter budget gives a prefix");
        return;
    }
    /* Again on the finished memory, where nothing may be filled in. */
    for (loop = 0; loop < 2; ++loop) {
        cvm_assigned_only(r->v,1);
        cvm_start(r->v,program.start);
        e = cvm_run(r->v,checked->done,&program.stop,r->trace,&done,loop);
        b = cvm_regs(r->v);
        cvm_assigned_only(r->v,0);
        PROMISE(!e && done == checked->done && same_regs(&a,&b),"finished memory replays");
        PROMISE(same_memory(checked->v,r->v),"a replay changes nothing");
    }
}

typedef struct { CvmError error; size_t stop; int pointer; } Check;

/* The modulo builtins take pointers. The Rust VM also lets a bitwise or Pedersen
 * instance with a pointer stand, and says itself whether the segment is valid. */
static int takes_pointers(CvmBuiltin b)
{
    return b == CVM_ADD_MOD || b == CVM_MUL_MOD || b == CVM_BITWISE || b == CVM_PEDERSEN;
}

/* The final check of each builtin segment. */
static void check_builtins(const Cvm *v, Check *out)
{
    CvmAddr a;
    size_t i;
    for (i = 0; i < program.builtin_count; ++i) {
        if (program.builtins[i] == CVM_ARENA) continue;
        a.off = 0;
        out[i].error = cvm_validate(v,(long)i+2,&a);
        out[i].stop = a.off;
        out[i].pointer = !takes_pointers(program.builtins[i]) && has_pointer(v,(long)i+2);
        PROMISE(out[i].error || !out[i].pointer,"a pointer is no input of a builtin");
    }
}

/* A new peer that has made the same steps as the C VM. */
static Peer *follow(const Run *full, CvmRegs *trace)
{
    Peer *peer;
    size_t done;
    int end;
    peer = peer_new(&program);
    PEER(peer,"the program loads");
    end = peer_run(peer,full->done,trace,&done);
    PEER(end != CRASHED,"a crash");
    PEER(end == BUDGET && done == full->done,"the number of steps");
    return peer;
}

/* `r` has the state before the failing step, if there was one. */
static void compare_peer(const Run *full, const Run *r, const Check *checks, size_t budget)
{
    static CvmRegs trace[MAX_STEPS+2];
    Peer *peer;
    CvmAddr a;
    CvmValue x, y;
    CvmRegs now;
    size_t i, hint, done;
    long stop;
    int end;
    peer = follow(full,trace);
    for (i = 0; i < full->done; ++i)
        for (hint = 0; hint < p.hint_count; ++hint)
            if (!full->trace[i].pc.seg && full->trace[i].pc.off == p.hints[hint].pc)
                program_hints(p.hints+hint,1);
    now = cvm_regs(r->v);
    for (i = 0; i < full->done; ++i)
        PEER(same_regs(trace+i,i+1 < full->done ? full->trace+i+1 : &now),"registers");
    for (a.seg = 0; a.seg < SEGMENTS; ++a.seg) {
        PEER(peer_size(peer,(size_t)a.seg) == cvm_size(r->v,a.seg),"the size of a segment");
        for (a.off = 0; a.off < cvm_size(r->v,a.seg); ++a.off) {
            x = cvm_read(r->v,a);
            y = peer_cell(peer,a);
            PEER(same(&x,&y),"memory");
        }
    }
    if (!full->error && full->done < budget)
        PEER(peer_run(peer,1,trace,&done) == STOP,"the end of the program");
    /* A full reservation is no error of the program, so stop before it. */
    if (full->error && full->error != CVM_LIMIT) {
        end = peer_run(peer,1,trace,&done);
        PEER(end != CRASHED,"a crash");
        PEER(end == REJECTED,"whether a step is rejected");
        /* A rejected step may leave a part of its writes. */
        peer_free(peer);
        peer = follow(full,trace);
    }
    /* The peer notes which cells it has checked, so no step may come after. */
    for (i = 0; i < program.builtin_count; ++i) {
        if (program.builtins[i] == CVM_ARENA || checks[i].pointer) continue;
        stop = peer_builtin(peer,i+2);
        PEER(stop != -2,"a crash in a builtin");
        if (checks[i].error == CVM_LIMIT && stop > (long)p.limits.builtin_cells) continue; /* no room for the stop */
        PEER((checks[i].error == CVM_OK) == (stop >= 0),"whether a builtin segment is valid");
        PEER(checks[i].error || checks[i].stop == (size_t)stop,"the stop pointer of a builtin");
    }
    peer_free(peer);
}

/* For the comparison in the README: words without any plan. */
static void random_words(Input *in)
{
    static const CvmBuiltin kinds[] = {CVM_RANGE128,CVM_BITWISE};
    size_t i;
    memset(&p,0,sizeof p);
    p.entry.count = 2;
    p.entry.builtins[0] = kinds[0];
    p.entry.builtins[1] = kinds[1];
    p.gas = 100000000;
    p.limits.stack = 512;
    p.limits.builtin_cells = 256;
    p.limits.gates = 8;
    memcpy(p.points,program_points,sizeof p.points);
    p.cells = 8;
    p.words = 1+in->left/8;
    if (p.words > 256) p.words = 256;
    for (i = 0; i < p.words; ++i) p.code[i] = small(bytes(in,8) >> 1);
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static Run checked, other;
    Check checks[CVM_ENTRY_BUILTINS];
    Input in;
    CvmProgram *image;
    size_t budget;
    in.data = data;
    in.left = size;
    if (getenv("FUZZ_RANDOM_WORDS")) random_words(&in);
    else program_build(&p,&in,0);
    image = cvm_program(p.code,p.words);
    PROMISE(image,"a program is created");
    hints = cvm_hints(image,p.hints,p.hint_count);
    PROMISE(hints,"hints are accepted");
    checked.v = program_vm(&p,image);
    other.v = program_vm(&p,image);
    program.code = p.code;
    program.words = p.words;
    program.hints = p.hints;
    program.hint_count = p.hint_count;
    program.seeds = seeds;
    program.seed_count = program_seeds(&p,seeds+1,&program.start,&program.stop)+1;
    /* As in a class: the word after the code points to the prices. */
    seeds[0].at.seg = 0;
    seeds[0].at.off = p.words;
    seeds[0].value.kind = CVM_PTR;
    seeds[0].value.as.p.seg = (long)p.entry.count+2;
    seeds[0].value.as.p.off = 0;
    program.builtins = p.entry.builtins;
    program.builtin_count = p.entry.count;
    program.points = p.points;
    program.pairs = 2;
    program.segments = program_next_segment(&p);
    budget = MAX_STEPS+1;
    run(&checked,budget,CHECKED);
    if (getenv("FUZZ_RANDOM_WORDS")) program_count(checked.done,checked.error);
    compare_loops(&checked,&other,budget);
    check_builtins(other.v,checks);
    if (!getenv("FUZZ_NO_PEER")) compare_peer(&checked,&other,checks,budget);
    cvm_free(checked.v);
    cvm_free(other.v);
    cvm_hints_free(hints);
    cvm_program_free(image);
    return 0;
}
