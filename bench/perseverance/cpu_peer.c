/* Trusted, hint-free peer for bench/rust/src/bin/blood_peer.rs.
 * FILE CALLS STEPS plain|trace|proof|padded warm|cold [0xFELT|SEG:OFF ...]
 * Compile with -DCPU_PEER_BASE against a tree predating compact.h. */
#define _POSIX_C_SOURCE 200809L
#include "proof.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef CPU_PEER_BASE
#define CPU(name, args) cvm_##name args
#else
#include "compact.h"
/* One worker type for the entire process, including an untimed dump. */
static int compact;
#define CPU(name, args) (compact ? cvm_compact_##name args : cvm_##name args)
#endif

enum { PLAIN, TRACE, PROOF, PADDED };

typedef struct {
    Felt *code;
    CvmValue *stack;
    size_t words, count, steps;
    int mode, return_only;
} Input;

typedef struct {
    CvmRegs regs;
    size_t cells;
    CvmWord memory, rows;
} State;

static void die(const char *message)
{
    fprintf(stderr, "cpu_peer: %s\n", message);
    exit(2);
}

static int enabled(const char *name)
{
    const char *value = getenv(name);
    return value && !strcmp(value, "1");
}

static CvmWord now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) die("clock_gettime failed");
    return (CvmWord)t.tv_sec * 1000000000UL + (CvmWord)t.tv_nsec;
}

static CvmWord number(const char *s, char delimiter)
{
    char *end;
    CvmWord n;
    errno = 0;
    n = strtoul(s, &end, 10);
    if (!isdigit((unsigned char)*s) || errno || *end != delimiter)
        die("expected unsigned decimal integer");
    return n;
}

static Felt word(const char *s)
{
    Felt x = {{0}};
    if (strncmp(s, "0x", 2) || !felt_parse(&x, s)) die("invalid hex felt");
    return x;
}

static void load(Input *in, const char *path)
{
    FILE *f;
    char *line = NULL, *s, *end;
    size_t cap = 0, len = 0;
    ssize_t n;
    Felt *code;
    f = fopen(path, "r");
    if (!f) die("cannot open program");
    while ((n = getline(&line, &len, f)) >= 0) {
        if (memchr(line, 0, (size_t)n)) die("invalid program line");
        s = line;
        end = line + n;
        while (s < end && isspace((unsigned char)*s)) ++s;
        if (s == end) continue;
        while (isspace((unsigned char)end[-1])) --end;
        *end = 0;
        if (in->words == cap) {
            if (cap > (size_t)-1 / sizeof *code / 2) die("program too large");
            cap = cap ? 2 * cap : 64;
            code = realloc(in->code, cap * sizeof *code);
            if (!code) die("program allocation failed");
            in->code = code;
        }
        in->code[in->words++] = word(s);
    }
    free(line);
    if (!feof(f) || ferror(f) || fclose(f) || !in->words) die("cannot read program");
}

static void parse_stack(Input *in, size_t count, char **args)
{
    size_t i;
    CvmWord seg;
    const char *colon;
    in->count = count;
    in->stack = calloc(count, sizeof *in->stack);
    if (count && !in->stack) die("stack allocation failed");
    for (i = 0; i < count; ++i) {
        colon = strchr(args[i], ':');
        if (colon) {
            seg = number(args[i], ':');
            if (seg > LONG_MAX) die("segment out of range");
            in->stack[i].kind = CVM_PTR;
            in->stack[i].as.p.seg = (long)seg;
            in->stack[i].as.p.off = number(colon + 1, 0);
        } else {
            in->stack[i].kind = CVM_FELT;
            in->stack[i].as.f = word(args[i]);
        }
    }
}

static CvmWord mix(CvmWord hash, CvmWord x)
{
    return (hash ^ x) * 1099511628211UL;
}

/* Plain CairoZero proof entry, no builtins. Both paths initialize
 * [1:2, 0], run to __end__ and include the first self-jump. */
static size_t proof_run(const Input *in, Cvm *vm, CvmRegs *trace, unsigned char *seen)
{
    CvmConfig cfg = {"plain", NULL, 0, 1, 0, 0, 0, 0};
    CvmRunner runner;
    CvmProof proof;
    CvmRegs end;
    CvmError rc;
    size_t done, base;
    cfg.finish = in->words-2;
    if (in->mode == PADDED) {
        rc = cvm_proof_run(vm, &cfg, in->steps, trace, seen, 2+2*in->steps, &proof, 1);
        if (rc) die(cvm_error(rc));
        return proof.steps;
    }
    rc = cvm_prepare_runner(&runner, &cfg);
    if (rc) die(cvm_error(rc));
    rc = cvm_initialize(vm, &runner);
    if (rc) die(cvm_error(rc));
    rc = cvm_run(vm, in->steps, &runner.target, trace, &done, 1);
    if (rc) die(cvm_error(rc));
    if (done != in->steps-1) die("wrong proof step count");
    rc = cvm_finish(vm, &runner, &base);
    if (rc) die(cvm_error(rc));
    trace[done] = cvm_regs(vm);
    rc = cvm_step(vm);
    if (rc) die(cvm_error(rc));
    end = cvm_regs(vm);
    if (end.ap != trace[done].ap || end.fp != trace[done].fp)
        die("end jump changed registers");
    return done+1;
}

/* Fold the whole execution segment by default. CVM_BENCH_RETURN=1
 * consumes only the last two used cells and leaves any trace unscanned. */
static State run(const Input *in, void *vm, CvmRegs *trace, unsigned char *seen, int dump)
{
    CvmAddr a = {1, 0}, stop = {0, 0};
    CvmRegs start = {{0, 0}, 0, 0};
    size_t i, done;
    CvmValue v;
    CvmError rc;
    Felt x;
    State out;
    if (in->mode >= PROOF) {
        stop.off = in->words-2;
        done = proof_run(in, vm, trace, seen);
    } else {
        stop.off = in->words;
        start.ap = start.fp = in->count;
        CPU(start, (vm, start));
        for (a.off = 0; a.off < in->count; ++a.off)
            if (CPU(write, (vm, a, in->stack[a.off]))) die("seed write failed");
        rc = CPU(run, (vm, in->steps, &stop, trace, &done, 1));
        if (rc) die(cvm_error(rc));
    }
    out.regs = CPU(regs, (vm));
    if (done != in->steps || out.regs.pc.seg || out.regs.pc.off != stop.off)
        die("wrong step count or final PC");
    out.cells = CPU(size, (vm, 1));
    out.memory = 14695981039346656037UL;
    if (in->return_only && out.cells < 2) die("return needs two used cells");
    for (a.off = in->return_only ? out.cells-2 : 0; a.off < out.cells; ++a.off) {
        v = CPU(read, (vm, a));
        if (v.kind == CVM_PTR) {
            x.limb[0] = (CvmWord)v.as.p.seg;
            x.limb[1] = v.as.p.off;
            x.limb[2] = 0;
            x.limb[3] = ULONG_MAX;
        } else if (v.kind == CVM_FELT) x = v.as.f;
        else die("hole in execution segment");
        for (i = 0; i < 4; ++i) out.memory = mix(out.memory, x.limb[i]);
        if (dump) printf("0x%016lx%016lx%016lx%016lx\n", x.limb[3], x.limb[2],
                         x.limb[1], x.limb[0]);
    }
    out.rows = 0;
    if (!trace || in->return_only) return out;
    out.rows = 14695981039346656037UL;
    for (i = 0; i < done; ++i) {
        if (trace[i].pc.seg) die("trace PC outside program segment");
        out.rows = mix(out.rows, trace[i].pc.off);
        out.rows = mix(out.rows, trace[i].ap);
        out.rows = mix(out.rows, trace[i].fp);
        if (dump) printf("%lu %lu %lu\n", trace[i].pc.off, trace[i].ap, trace[i].fp);
    }
    return out;
}

static void verify(State a, State b)
{
    /* The PC and step count have already been checked against the input. */
    if (a.regs.ap != b.regs.ap || a.regs.fp != b.regs.fp || a.cells != b.cells ||
        a.memory != b.memory || a.rows != b.rows) die("inconsistent calls");
}

/* Cold calls own their program, worker and trace. Warm calls reuse one
 * worker and trace per batch, including their creation and cleanup. */
static State batch(const Input *in, CvmProgram *shared, size_t calls, int dump)
{
    size_t caps[2], i;
    CvmProgram *p = NULL;
    CvmRegs *trace = NULL;
    unsigned char *seen = NULL;
    void *vm = NULL;
    State out, first;
    caps[0] = in->words;
    /* At most two new cells per instruction in a dense execution segment. */
    caps[1] = (in->mode >= PROOF ? 2 : in->count) + 2 * in->steps;
    for (i = 0; i < calls; ++i) {
        if (!shared || !i) {
            p = shared ? shared : cvm_program(in->code, in->words);
            if (!p) die("program construction failed");
#ifndef CPU_PEER_BASE
            if (compact) vm = cvm_compact_new(p, caps, 2);
            else
#endif
                vm = cvm_new(p, caps, 2, 0);
            if (!vm) die("worker allocation failed");
            CPU(require_v4, (vm, 1));
            if (in->mode != PLAIN) {
                trace = malloc(in->steps * sizeof *trace);
                if (!trace) die("trace allocation failed");
            }
            if (in->mode == PADDED) {
                seen = malloc(caps[1]);
                if (!seen) die("access bitmap allocation failed");
            }
        } else if (in->mode < PROOF) CPU(reset, (vm));
        out = run(in, vm, trace, seen, dump);
        if (!i) first = out;
        else verify(first, out);
        if (!shared || i + 1 == calls) {
            CPU(free, (vm));
            free(trace);
            free(seen);
            if (!shared) cvm_program_free(p);
        }
    }
    return first;
}

int main(int argc, char **argv)
{
    Input in = {0};
    CvmProgram *shared = NULL;
    size_t calls;
    int dump;
    CvmWord begin, elapsed;
    State result;
    if (argc < 6) die("expected FILE CALLS STEPS plain|trace|proof|padded warm|cold [CELL...]");
#ifdef CPU_PEER_BASE
    if (enabled("CVM_COMPACT")) die("baseline has no compact worker");
#else
    compact = enabled("CVM_COMPACT");
#endif
    calls = number(argv[2], 0);
    in.steps = number(argv[3], 0);
    if (!calls || !in.steps || in.steps > (size_t)-1 / sizeof(CvmRegs))
        die("invalid calls or steps");
    dump = enabled("CVM_BENCH_DUMP");
    in.return_only = enabled("CVM_BENCH_RETURN");
    if (dump && in.return_only) die("dump and return are mutually exclusive");
    if (dump && calls != 1) die("dump needs one call");
    if (!strcmp(argv[4], "plain")) in.mode = PLAIN;
    else if (!strcmp(argv[4], "trace")) in.mode = TRACE;
    else if (!strcmp(argv[4], "proof")) in.mode = PROOF;
    else if (!strcmp(argv[4], "padded")) in.mode = PADDED;
    else die("expected plain, trace, proof or padded");
    load(&in, argv[1]);
    if (in.mode >= PROOF) {
        static const Felt end[] = {{{0x010780017fff7fffUL}}, {{0}}};
        if (argc != 6) die("proof entry takes no stack arguments");
#ifndef CPU_PEER_BASE
        if (compact) die("compact worker does not support proof entry");
#endif
        if (in.words < 2 || memcmp(in.code+in.words-2, end, sizeof end))
            die("proof program must end with jmp rel 0");
    } else parse_stack(&in, (size_t)(argc - 6), argv + 6);
    if (!strcmp(argv[5], "warm")) {
        shared = cvm_program(in.code, in.words);
        if (!shared) die("program construction failed");
    } else if (strcmp(argv[5], "cold")) die("expected warm or cold");
    begin = now();
    result = batch(&in, shared, calls, 0);
    elapsed = now() - begin;
    printf("%lu %lu %ld %lu %lu %lu %lu %lu\n", elapsed, (CvmWord)in.steps,
           result.regs.pc.seg, result.regs.pc.off, result.regs.ap, result.regs.fp,
           result.memory, result.rows);
    if (dump) verify(result, batch(&in, shared, 1, 1));
    cvm_program_free(shared);
    free(in.stack);
    free(in.code);
    return fflush(stdout) || ferror(stdout);
}
