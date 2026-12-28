/* Answers the questions of edges/cases.py with this library, one answer a line, in the
 * words of edges/reference. edges.py compares the two, and writes kinds as the numbers
 * they have in the headers. Every loop has to agree. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "worker.h"
#include "circuit.h"
#include "dict.h"
#include "temporary.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"edges:%d: line %lu: %s\n",__LINE__,line_number,#x); exit(1); } } while (0)
enum { LINE = 1<<16, CELLS = 1<<10, WORDS = 64, HINTS = 16, KINDS = 4, MOVES = 4, SEGMENTS = 16, LOOPS = 3 };

typedef struct { CvmAddr at; CvmValue x; } Cell;
typedef struct {
    Felt code[WORDS];
    CvmHint hints[HINTS];
    CvmLegacyKind legacy[HINTS];
    CvmBuiltin builtins[KINDS];
    Cell cells[CELLS];
    CvmAddr moves[MOVES];           /* where temporary segments go in the end */
    size_t words, hint_count, builtin_count, cell_count, move_count, steps;
    CvmRegs start;
    int check, regs;
} Question;

static unsigned long line_number;
static CvmEngine engine;
static Question q;

/* ---- Reading ------------------------------------------------------------- */

static Felt number(const char **s)
{
    Felt x = {{0,0,0,0}};
    const char *p, *digit;
    static const char digits[] = "0123456789abcdef";
    int i;
    p = *s;
    if (p[0] == '0' && p[1] == 'x') p += 2;
    for (; *p && (digit = strchr(digits,*p)) != NULL; ++p) {
        CHECK(!(x.limb[3] >> 60));
        for (i = 3; i; --i) x.limb[i] = x.limb[i] << 4 | x.limb[i-1] >> 60;
        x.limb[0] = x.limb[0] << 4 | (CvmWord)(digit-digits);
    }
    *s = p;
    return x;
}

static CvmAddr address(const char *s)
{
    CvmAddr a;
    char *end;
    a.seg = strtol(s,&end,10);
    CHECK(*end == ':');
    a.off = strtoul(end+1,NULL,10);
    return a;
}

static CvmValue value(const char *s)
{
    CvmValue x;
    x.kind = strchr(s,':') ? CVM_PTR : CVM_FELT;
    if (x.kind == CVM_PTR) x.as.p = address(s);
    else x.as.f = number(&s);
    return x;
}

/* "[fp+5]..." */
static CvmRef cell(const char **s)
{
    CvmRef r;
    char *end;
    CHECK(!strncmp(*s,"[fp",3));
    r.fp = 1;
    r.offset = (int)strtol(*s+3,&end,10);
    CHECK(*end == ']');
    *s = end+1;
    return r;
}

static CvmExpr operand(const char *s)
{
    CvmExpr e;
    char *end;
    memset(&e,0,sizeof e);
    if (*s == '#') {
        ++s;
        e.kind = CVM_IMM;
        e.imm = number(&s);
        return e;
    }
    if (s[1] == '[') {
        ++s;
        e.a = cell(&s);
        e.kind = CVM_DOUBLE;
        e.b.offset = (int)strtol(s,&end,10);
        return e;
    }
    e.a = cell(&s);
    e.kind = CVM_DEREF;
    if (!*s) return e;
    if (s[1] == '#') {
        e.kind = *s == '+' ? CVM_ADD_IMM : CVM_MUL_IMM;
        s += 2;
        e.imm = number(&s);
    } else {
        e.kind = *s == '+' ? CVM_ADD_REF : CVM_MUL_REF;
        ++s;
        e.b = cell(&s);
    }
    return e;
}

static void read_hint(char *kind, char *word)
{
    CvmHint *h;
    const char *s;
    int i, out;
    CHECK(q.hint_count < HINTS);
    h = q.hints+q.hint_count;
    memset(h,0,sizeof *h);
    h->pc = strtoul(word,NULL,10);
    word = strtok(NULL," \n");
    CHECK(word);
    if (!strcmp(kind,"old")) {
        q.legacy[q.hint_count] = (CvmLegacyKind)strtoul(word,NULL,10);
        h->kind = CVM_NO_HINT;
    } else h->kind = (CvmHintKind)strtoul(word,NULL,10);
    ++q.hint_count;
    out = 0;
    for (i = 0; (word = strtok(NULL," \n")) != NULL; ++i) {
        if (*word == '/') { out = 1; i = -1; continue; }
        CHECK(i < CVM_HINT_OPERANDS);
        s = word;
        if (out) h->out[i] = cell(&s);
        else h->args[i] = operand(s);
    }
    /* These two do what the hints of Cairo 1 do, and the compiler of classes says so. */
    if (h->kind == CVM_NO_HINT) switch (q.legacy[q.hint_count-1]) {
    case CVM_LEGACY_ALLOC: h->kind = CVM_ALLOC; break;
    case CVM_LEGACY_ARC_FIRST: h->kind = CVM_ARC_FIRST; break;
    case CVM_LEGACY_ARC_SECOND: h->kind = CVM_ARC_SECOND; break;
    default: break;
    }
}

/* One question up to its last line. 0 at the end of the input. */
static int read_question(void)
{
    static char line[LINE];
    char *word, *next;
    const char *s;
    memset(&q,0,sizeof q);
    while (fgets(line,sizeof line,stdin)) {
        ++line_number;
        CHECK(strchr(line,'\n'));
        word = strtok(line," \n");
        CHECK(word);
        next = strtok(NULL," \n");
        CHECK(next || !strcmp(word,"case"));
        if (!strcmp(word,"case")) {
            for (; next; next = strtok(NULL," \n")) {
                CHECK(q.builtin_count < KINDS);
                q.builtins[q.builtin_count++] = (CvmBuiltin)strtoul(next,NULL,10);
            }
        } else if (!strcmp(word,"code")) {
            for (; next; next = strtok(NULL," \n")) {
                CHECK(q.words < WORDS);
                s = next;
                q.code[q.words++] = number(&s);
            }
        } else if (!strcmp(word,"move")) {
            CHECK(q.move_count < MOVES);
            q.moves[q.move_count++] = address(next);
        } else if (!strcmp(word,"cell")) {
            CHECK(q.cell_count < CELLS);
            q.cells[q.cell_count].at = address(next);
            next = strtok(NULL," \n");
            CHECK(next);
            q.cells[q.cell_count++].x = value(next);
        } else if (!strcmp(word,"old") || !strcmp(word,"new")) read_hint(word,next);
        else {
            q.check = !strcmp(word,"check");
            q.regs = !strcmp(word,"regs");
            q.steps = strtoul(next,NULL,10);
            q.start.ap = strtoul(strtok(NULL," \n"),NULL,10);
            q.start.fp = strtoul(strtok(NULL," \n"),NULL,10);
            return 1;
        }
    }
    return 0;
}

/* ---- Running ------------------------------------------------------------- */

/* What a hint of Cairo 0 needs around it: the frame of a call. */
typedef struct {
    CvmWorker worker;
    CvmClass image;
    Machine machine;
    Frame frame;
} Around;

static int given(CvmAddr a)
{
    size_t i;
    if (q.move_count) return 0;
    for (i = 0; i < q.cell_count; ++i)
        if (q.cells[i].at.seg == a.seg && q.cells[i].at.off == a.off) return 1;
    return 0;
}

static char *print_memory(char *out, const Cvm *v)
{
    CvmAddr a;
    CvmValue x;
    const CvmWord *n;
    for (a.seg = 1; a.seg < SEGMENTS; ++a.seg) for (a.off = 0; a.off < cvm_size(v,a.seg); ++a.off) {
        x = cvm_read(v,a);
        if (!x.kind || given(a)) continue;
        out += sprintf(out," %ld:%lu=",a.seg,a.off);
        n = x.as.f.limb;
        if (x.kind == CVM_PTR) out += sprintf(out,"%ld:%lu",x.as.p.seg,x.as.p.off);
        else if (n[3]) out += sprintf(out,"0x%lx%016lx%016lx%016lx",n[3],n[2],n[1],n[0]);
        else if (n[2]) out += sprintf(out,"0x%lx%016lx%016lx",n[2],n[1],n[0]);
        else if (n[1]) out += sprintf(out,"0x%lx%016lx",n[1],n[0]);
        else out += sprintf(out,"0x%lx",n[0]);
    }
    return out;
}

static char *print_stops(char *out, const Cvm *v)
{
    char *start;
    CvmAddr stop;
    size_t i;
    start = out;
    out += sprintf(out," stops");
    for (i = 0; i < q.builtin_count; ++i) {
        if (q.builtins[i] == CVM_NONE || q.builtins[i] == CVM_ARENA) continue;
        if (cvm_validate(v,(long)i+2,&stop)) return start+sprintf(start," check fails");
        out += sprintf(out," %lu",stop.off);
    }
    return out;
}

/* The errors that src/call.c takes for the contract's fault. After any other one the
 * library gives no verdict and leaves the call to another VM. */
static int is_verdict(const Cvm *v, CvmError err)
{
    if (err == CVM_INSTRUCTION && cvm_open_instruction(v)) return 0;
    return err <= CVM_MATH || err == CVM_BUILTIN;
}

static void answer(char *out, int loop)
{
    static Around around;
    static CvmRegs rows[HINTS];
    Frame *f;
    Cvm *v;
    CvmProgram *program;
    CvmHints *hints;
    CvmError err;
    size_t caps[SEGMENTS], total, i, done, skipped;
    caps[0] = q.words;
    for (total = i = 1; i < SEGMENTS; ++i) total += caps[i] = 512;
    program = cvm_program(q.code,q.words);
    hints = program ? cvm_hints(program,q.hints,0) : NULL;
    CHECK(hints);
    cvm_hints_free(hints);
    hints = cvm_plan_hints(program,q.hints,q.hint_count);
    v = cvm_new(program,caps,SEGMENTS,7);          /* with BLAKE2s and QM31, as src/engine.c */
    CHECK(hints && v && !cvm_dict_reserve(v,64,256) && !cvm_circuit_reserve(v,8));
    cvm_require_v4(v,1);
    cvm_use_table(v,engine.pedersen);
    cvm_use_curve(v,engine.curve,NULL);
    for (i = 0; i < q.builtin_count; ++i)
        if (q.builtins[i]) CHECK(!cvm_bind(v,(long)i+2,q.builtins[i]));
    if (q.move_count) CHECK(!cvm_temp_reserve(v,caps+1,q.move_count));
    for (i = 0; i < q.cell_count; ++i) CHECK(!cvm_write(v,q.cells[i].at,q.cells[i].x));
    cvm_start(v,q.start);
    memset(&around,0,sizeof around);
    f = &around.frame;
    around.worker.engine = &engine;
    around.worker.limits.stack = 64;
    around.worker.limits.bytes = 1UL<<20;
    around.image.legacy = q.legacy;
    around.image.hints = hints;
    f->w = &around.worker;
    f->vm = v;
    f->machine = &around.machine;
    f->image = &around.image;
    f->system.seg = (long)q.builtin_count+2;
    f->host.next_segment = q.builtin_count+4;
    f->host.context = f;
    v->sign_at_write = 1;
    done = skipped = 0;
    if (loop < 2) err = cvm_run_hinted(v,hints,&f->host,q.steps,NULL,NULL,&done,loop);
    else {
        CvmTouch *t = &around.machine.touch;
        size_t count[SEGMENTS] = {0};
        unsigned char whole[SEGMENTS] = {0};
        t->seen = calloc(q.words+total,1);
        CHECK(t->seen);
        t->count = count;
        t->whole = whole;
        err = cvm_meter_hinted(v,hints,&f->host,q.steps,NULL,rows,&done,t,&skipped);
        free(t->seen);
    }
    if (err) sprintf(out,"%s %lu %s",v->hint_failed ? "hint" : "step",(unsigned long)done,
                     is_verdict(v,err) && !around.worker.status ? "fails" : "has no answer");
    else if (q.move_count && cvm_temp_finish(v,q.moves,q.move_count)) sprintf(out,"move fails");
    else {
        CHECK(done == q.steps);
        out = print_memory(out+sprintf(out,"ok"),v);
        if (q.check) out = print_stops(out,v);
        if (q.regs) out += sprintf(out," regs %ld:%lu %lu %lu",v->r.pc.seg,v->r.pc.off,v->r.ap,v->r.fp);
        *out = 0;
    }
    free(around.machine.scopes);
    free(around.machine.signatures);
    cvm_free(v);
    cvm_hints_free(hints);
    cvm_program_free(program);
}

int main(void)
{
    static char out[LOOPS][1<<16];
    int loop;
    engine.pedersen = cvm_pedersen_table_new();
    engine.curve = cvm_curve_table_new();
    CHECK(engine.pedersen && engine.curve);
    while (read_question()) {
        for (loop = 0; loop < LOOPS; ++loop) {
            answer(out[loop],loop);
            if (strcmp(out[0],out[loop])) sprintf(out[0],"loop %d says: %.60s",loop,out[loop]);
        }
        puts(out[0]);
    }
    CHECK(!ferror(stdin));
    cvm_pedersen_table_free(engine.pedersen);
    cvm_curve_table_free(engine.curve);
    return 0;
}
