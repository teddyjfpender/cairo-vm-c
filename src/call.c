/* Calls: how one starts, runs, ends and what its record says. */
#include <string.h>
#include "worker.h"
#include "gas.h"
#include "blake.h"

/* Cells of one instance, indexed by CvmBuiltin. */
static const unsigned char widths[] = {0,1,1,1,5,3,6,7,16,3,2,7,7};

/* sn_keccak("constructor") */
static const Felt constructor = {{
    0x0576e5aa71bc5194UL, 0xaa4f63a02a5621deUL, 0x107253e17a904099UL, 0x028ffe4ff0f226a9UL}};

static CvmValue pointer(size_t seg, size_t off)
{
    CvmValue x = {CVM_PTR, {{{0,0,0,0}}}};
    x.as.p.seg = (long)seg;
    x.as.p.off = off;
    return x;
}

static void set(CvmValue *cell, const Felt *x)
{
    cell->kind = CVM_FELT;
    cell->as.f = *x;
}

static void set_word(CvmValue *cell, CvmWord x)
{
    memset(&cell->as,0,sizeof cell->as);
    cell->kind = CVM_FELT;
    cell->as.f.limb[0] = x;
}

/* The next random point: x is the Starknet Blake2s hash of the two halves of
 * the seed, the number of the point and the attempt, the first x that is on
 * the curve wins, and y is the smaller root. */
static int draw(void *context, Felt xy[2])
{
    CvmWorker *w;
    Felt in[4], y;
    size_t i;
    w = context;
    memset(in,0,sizeof in);
    for (i = 0; i < 32; ++i)
        in[i/16].limb[i%16/8] |= (CvmWord)w->request->seed[i] << i%8*8;
    if (!(in[0].limb[0] | in[0].limb[1] | in[1].limb[0] | in[1].limb[1])) {
        (void)cvm_stop(w,CVM_WHY_SEED,CVM_HINT);
        return 0;
    }
    in[2].limb[0] = w->drawn++;
    do {
        cvm_blake_felts(xy,in,4);
        cvm_curve_square(&y,xy);
        ++in[3].limb[0];
    } while (!cvm_sqrt_fast(xy+1,&y,w->engine->curve));
    return 1;
}

int cvm_pay(CvmWord *gas, const CvmPrice *price, CvmWord prepaid, size_t n)
{
    return charge(gas,syscall_debit(price->base,price->item,prepaid,n));
}

CvmError cvm_count_steps(Frame *f)
{
    CvmWorker *w;
    CvmWord more;
    w = f->w;
    more = f->base+f->done-f->seen;
    f->seen += more;
    w->spent += more;
    if (w->calls[f->call].metering == CVM_BY_STEPS) {
        w->spent_by_steps += more;
        if (w->spent_by_steps > w->request->steps)
            return cvm_stop(w,CVM_WHY_STEPS,CVM_LIMIT);
    }
    return w->spent > w->limits.steps ? cvm_stop(w,CVM_WHY_LIMIT,CVM_LIMIT) : CVM_OK;
}

/* Lay out the segments of a call and fill in its arguments, as Starknet does:
 * builtins, prices, syscalls, calldata, return frame, return address, and the
 * records of an arena if there is one. */
static CvmError prepare(Frame *f, const CvmClass *image, const CvmEntry *e, CvmWord gas)
{
    const CvmRules *rules;
    const CvmCall *c;
    CvmWorker *w;
    CvmRegs start;
    CvmValue *cell;
    Segment *s;
    size_t i, n, info;
    int changed;
    w = f->w;
    c = w->calls+f->call;
    rules = w->request->rules;
    n = e->count;
    info = 0;
    /* Only the builtin slots can change size. reserve_caps fixes the
     * stack and plain tail, and cvm_clear restores narrowed capacities.
     * The program suffix always occupies one cell, even if the old
     * program has since been destroyed. */
    s = f->vm->segments;
    changed = s[0].cap-s[0].used != 1;
    w->caps[0] = image->program->count+1;
    for (i = 2; i < CVM_CONTRACT_BUILTINS+2; ++i) {
        w->caps[i] = i < n+2 ? w->limits.builtin_cells : w->limits.cells;
        changed |= s[i].cap != w->caps[i];
    }
    if (changed) {
        if (cvm_shape(f->vm,image->program,w->caps)) return cvm_stop(w,CVM_WHY_LIMIT,CVM_LIMIT);
    } else {
        s[0].cap = w->caps[0];
        s[0].used = image->program->count;
        f->vm->program = image->program;
    }
    /* Bind the current program even on a pre-execution refusal. Neither
     * the witness nor reset may refer to a previously destroyed class. */
    if (c->count > w->limits.cells) return cvm_stop(w,CVM_WHY_LIMIT,CVM_LIMIT);
    s[0].data[0] = pointer(n+2,0);
    s[0].used = s[0].cap;
    cell = s[1].data;
    for (i = 0; i < n; ++i) {
        *cell = pointer(i+2,0);
        s[i+2].builtin = e->builtins[i];
        if (e->builtins[i] == CVM_ARENA) {
            cell->as.p.off = 3;
            info = n+7;
            s[info].arena_info = 1;
            s[i+2].data[0] = pointer(info,0);
            set_word(s[i+2].data+1,0);
            set_word(s[i+2].data+2,0);
            s[i+2].used = 3;
        }
        ++cell;
    }
    set_word(cell++,gas);
    *cell++ = pointer(n+3,0);
    *cell++ = pointer(n+4,0);
    *cell++ = pointer(n+4,c->count);
    *cell++ = pointer(n+5,0);
    *cell = pointer(n+6,0);
    s[1].used = n+6;
    for (i = 0; i < rules->builtin_count; ++i) set_word(s[n+2].data+i,rules->builtins[i]);
    for (i = 0; i < c->count; ++i) set(s[n+4].data+i,c->args+i);
    /* Nobody may add to prices or calldata, and the OS reads all of them. */
    memset(f->machine->touch.whole,0,w->limits.segments);
    s[n+2].cap = s[n+2].used = rules->builtin_count;
    s[n+4].cap = s[n+4].used = c->count;
    s[n+5].cap = s[n+6].cap = 0;
    f->machine->touch.whole[n+2] = f->machine->touch.whole[n+4] = 1;
    f->host.next_segment = n+7+(info != 0);
    f->host.syscall = cvm_answer_syscall;
    f->host.context = f;
    f->system.seg = (long)n+3;
    start.pc.seg = 0;
    start.pc.off = e->pc;
    start.ap = start.fp = n+6;
    cvm_start(f->vm,start);
    return CVM_OK;
}

/* Execute up to the return address, an error or the end of the steps. */
static CvmError execute(Frame *f, const CvmHints *h, CvmAddr stop, int count_holes)
{
    CvmWorker *w;
    CvmRegs *rows;
    CvmError err;
    CvmWord budget, left;
    size_t n;
    int trace;
    w = f->w;
    budget = w->limits.steps-w->spent;
    if (w->calls[f->call].metering == CVM_BY_STEPS) {
        left = w->request->steps-w->spent_by_steps;
        if (left < budget) budget = left;
    }
    trace = (w->limits.flags & CVM_WORKER_TRACE) != 0;
    err = CVM_OK;
    while (!err && f->base < budget && !SAME(f->vm->r.pc,stop)) {
        n = budget-f->base;
        rows = NULL;
        if (trace || count_holes) {
            rows = f->machine->rows+(trace ? f->base : 0);
            if (n > w->row_count) n = w->row_count;
        }
        if (w->limits.flags & CVM_WORKER_CHECKED)
            err = cvm_run_hinted(f->vm,h,&f->host,n,&stop,rows,&f->done,0);
        else if (rows)
            err = cvm_observe_hinted(f->vm,h,&f->host,n,&stop,rows,&f->done);
        else err = cvm_run_hinted(f->vm,h,&f->host,n,&stop,NULL,&f->done,1);
        if (count_holes && cvm_touch_rows(f->vm,&f->machine->touch,rows,f->done) && !err)
            err = CVM_HINT;
        f->base += f->done;
        f->done = 0;
    }
    TRY(cvm_count_steps(f));
    if (err) {
        if (err == CVM_LIMIT) return cvm_stop(w,CVM_WHY_LIMIT,err);
        return cvm_stop(w,err <= CVM_MATH ? CVM_WHY_VM : CVM_WHY_HINT,err);
    }
    if (SAME(f->vm->r.pc,stop)) return CVM_OK;
    return cvm_stop(w,w->spent == w->limits.steps ? CVM_WHY_LIMIT : CVM_WHY_STEPS,CVM_LIMIT);
}

/* Cells that a circuit left empty after its first failed gate count as zero,
 * up to the pointer that the program returns. */
static int fill96(Segment *s, size_t end)
{
    size_t i;
    if (end > s->cap) return 0;
    for (i = 0; i < end; ++i) if (!s->data[i].kind) set_word(s->data+i,0);
    if (end > s->used) s->used = end;
    return 1;
}

/* Check the shape in which compiled code returns, then read the outcome. A
 * program that ends differently is not one that Starknet's compiler made. */
static CvmError finish(Frame *f, const CvmEntry *e, CvmWord gas)
{
    CvmWorker *w;
    CvmCall *c;
    CvmValue *x;
    Segment *s, *out;
    CvmAddr end, a, b;
    Felt *result;
    CvmError err;
    size_t i, n;
    w = f->w;
    c = w->calls+f->call;
    n = e->count;
    s = f->vm->segments;
    if (!f->base || f->vm->r.fp || f->vm->r.ap != s[1].used || f->vm->r.ap < n+5 ||
        s[0].used != s[0].cap || s[n+3].used != f->system.off) goto unknown;
    x = s[1].data+f->vm->r.ap-n-5;
    for (i = 0; i < n+5; ++i) if (!x[i].kind) goto unknown;
    for (i = 0; i < n; ++i, ++x) {
        if (x->kind != CVM_PTR || (size_t)x->as.p.seg != i+2 ||
            (e->builtins[i] == CVM_RANGE96 && !fill96(s+i+2,x->as.p.off))) goto unknown;
        err = cvm_validate(f->vm,(long)i+2,&end);
        if (err) return cvm_stop(w,err == CVM_LIMIT ? CVM_WHY_LIMIT : CVM_WHY_RETURN,err);
        if (!SAME(x->as.p,end)) goto unknown;
        w->counts[f->call].builtins[e->builtins[i]] =
            (end.off-(e->builtins[i] == CVM_ARENA ? 3 : 0))/widths[e->builtins[i]];
    }
    if (x[0].kind != CVM_FELT || !FITS_WORD(x[0].as.f) ||
        x[1].kind != CVM_PTR || !SAME(x[1].as.p,f->system) ||
        x[2].kind != CVM_FELT || !FITS_WORD(x[2].as.f) || x[2].as.f.limb[0] > 1 ||
        x[3].kind != CVM_PTR || x[4].kind != CVM_PTR ||
        !valid_counter(gas,c->gas_given-gas,x[0].as.f.limb[0])) goto unknown;
    a = x[3].as.p;
    b = x[4].as.p;
    if ((size_t)a.seg >= f->vm->count || a.seg != b.seg || a.off > b.off ||
        b.off > s[a.seg].used) goto unknown;
    n = b.off-a.off;
    result = cvm_words(w,n);
    if (!result) return CVM_LIMIT;
    out = s+a.seg;
    for (i = 0; i < n; ++i, ++a.off) {
        CvmValue v;
        v = a.seg ? out->data[a.off] : cvm_read(f->vm,a);
        if (v.kind != CVM_FELT) goto unknown;
        result[i] = v.as.f;
    }
    c->result = result;
    c->result_count = n;
    if (c->metering == CVM_BY_GAS) c->gas_used = c->gas_given-x[0].as.f.limb[0];
    c->status = x[2].as.f.limb[0] ? CVM_PANICKED : CVM_RETURNED;
    return CVM_OK;
unknown:
    return cvm_stop(w,CVM_WHY_RETURN,CVM_HINT);
}

static CvmError show_witness(Frame *f, CvmError err)
{
    CvmWitness seen;
    CvmWorker *w;
    w = f->w;
    if (!w->host || !w->host->witness) return CVM_OK;
    memset(&seen,0,sizeof seen);
    seen.call = f->call;
    seen.memory = f->vm;
    if (w->limits.flags & CVM_WORKER_TRACE) {
        seen.trace = f->machine->rows;
        seen.rows = f->base;
    }
    seen.segments = f->vm->count;
    seen.steps = f->base;
    seen.final_regs = f->vm->r;
    seen.error = err;
    seen.panicked = !err && w->calls[f->call].status == CVM_PANICKED;
    return cvm_answer(w,w->host->witness(w->host->context,&seen),0);
}

/* A call that fails before its first step has one word to say. */
static CvmError refuse(CvmWorker *w, CvmCall *c, const char *why)
{
    Felt *word;
    word = cvm_words(w,1);
    if (!word) return CVM_LIMIT;
    cvm_text(word,why);
    c->result = word;
    c->result_count = 1;
    c->status = CVM_PANICKED;
    return CVM_OK;
}

static CvmError run(Frame *f, const CvmClass *image, const CvmEntry *e, CvmWord gas)
{
    CvmWorker *w;
    CvmCall *c;
    CvmError err, late;
    CvmWord holes;
    CvmAddr stop;
    int count_holes;
    w = f->w;
    c = w->calls+f->call;
    c->status = CVM_BAD_REQUEST;        /* open, until finish says otherwise */
    f->machine = cvm_machine(w,image->program,c->depth-1);
    if (!f->machine) return cvm_stop(w,CVM_WHY_LIMIT,CVM_LIMIT);
    f->vm = f->machine->vm;
    f->vm->draw = draw;
    f->vm->draw_context = w;
    f->first_point = w->point_count;
    stop.seg = (long)e->count+6;
    stop.off = 0;
    count_holes = c->metering == CVM_BY_STEPS || (w->request->flags & CVM_COUNT_HOLES);
    err = prepare(f,image,e,gas);
    if (!err) err = execute(f,image->hints,stop,count_holes);
    if (!err) err = finish(f,e,gas);
    c->own.steps = f->base;
    c->own.blakes = f->vm->blakes;
    if (count_holes) {
        holes = cvm_touch_holes(f->vm,&f->machine->touch,e->count+4);
        if (!err) c->own.holes = holes;
    }
    late = show_witness(f,err);
    if (err && !w->failure.depth) {
        w->failure.call = f->call;
        w->failure.depth = c->depth;
        w->failure.pc = f->vm->r.pc.off;
        w->failure.class_hash = c->class_hash;
        w->failure.contract = c->contract;
        if (f->sys >= 0) w->failure.syscall = w->engine->names[f->sys];
    }
    if (err) c->pc = f->vm->r.pc.off;
    cvm_clear(f->vm,e->count+2,w->limits.cells);
    w->point_count = f->first_point;
    return err ? err : late;
}

CvmError cvm_invoke(CvmWorker *w, const Frame *parent, const Target *t, size_t *index)
{
    const CvmRules *rules;
    const CvmCode *code;
    const CvmEntry *e;
    CvmWord depth, gas;
    CvmCall *c;
    CvmError err;
    size_t i, first;
    Frame f;
    Mark m;
    rules = w->request->rules;
    depth = parent ? w->calls[parent->call].depth+1 : 1;
    if (t->kind != CVM_CONSTRUCTOR && depth > rules->max_depth)
        return cvm_stop(w,CVM_WHY_DEPTH,CVM_LIMIT);
    code = t->code;
    if (!code) TRY(cvm_code_of(w,&t->class_hash,&code));
    e = NULL;
    for (i = 0; i < code->image->count && !e; ++i)
        if (code->image->entries[i].kind == t->kind && (t->kind == CVM_CONSTRUCTOR ||
            cvm_same(&code->image->entries[i].selector,&t->selector)))
            e = code->image->entries+i;
    if (t->kind == CVM_CONSTRUCTOR) {
        if (!e && t->count) return cvm_stop(w,CVM_WHY_CONSTRUCTOR,CVM_HINT);
        if (e && depth > rules->max_depth) return cvm_stop(w,CVM_WHY_DEPTH,CVM_LIMIT);
    }
    if (w->call_count == w->limits.calls) return cvm_stop(w,CVM_WHY_LIMIT,CVM_LIMIT);
    m = cvm_state_mark(w);
    first = w->access_count;
    *index = w->call_count++;
    c = w->calls+*index;
    memset(c,0,sizeof *c);
    memset(w->counts+*index,0,sizeof *w->counts);
    c->parent = parent ? parent->call : CVM_NO_CALL;
    c->depth = depth;
    c->kind = t->kind;
    c->via = t->via;
    c->caller = t->caller;
    c->contract = t->contract;
    c->class_hash = t->class_hash;
    c->selector = t->kind == CVM_CONSTRUCTOR ? constructor : t->selector;
    c->args = t->args;
    c->count = t->count;
    c->own.builtins = w->counts[*index].builtins;
    c->own.builtin_count = CVM_MUL_MOD+1;
    c->own.syscalls = w->counts[*index].syscalls;
    c->own.syscall_count = CVM_SYS_COUNT;
    c->metering = code->metering == CVM_BY_STEPS ||
        (parent && w->calls[parent->call].metering == CVM_BY_STEPS) ? CVM_BY_STEPS : CVM_BY_GAS;
    gas = c->gas_given = c->metering == CVM_BY_STEPS ? rules->steps_call_gas : t->gas;
    c->status = CVM_RETURNED;
    if (!e && t->kind == CVM_CONSTRUCTOR) return CVM_OK;
    if (!e) err = refuse(w,c,"ENTRYPOINT_NOT_FOUND");
    else if (!charge(&gas,rules->entry)) err = refuse(w,c,"Out of gas");
    else {
        memset(&f,0,sizeof f);
        f.w = w;
        f.call = *index;
        f.sys = -1;
        f.tx_forced = parent && parent->tx_forced;
        f.tx = parent && parent->tx_forced ? parent->tx : code->tx ? code->tx : w->request->tx;
        if (t->tx) {
            f.tx = t->tx;
            f.tx_forced = 1;
        }
        err = run(&f,code->image,e,gas);
    }
    if (err) return err;
    if (c->status == CVM_PANICKED)
        for (i = *index; i < w->call_count; ++i) w->calls[i].undone = 1;
    cvm_state_close(w,c->status == CVM_PANICKED,m,first);
    return CVM_OK;
}

/* ---- One request ------------------------------------------------------- */

static int rules_valid(const CvmRules *r)
{
    const CvmPrice *p;
    size_t i;
    if (!r || !r->syscalls || r->syscall_count > CVM_SYS_COUNT || r->builtin_count > 16 ||
        (r->builtin_count && !r->builtins) || !r->max_depth || r->max_depth > CVM_DEPTHS ||
        r->entry >> 32 || r->syscall_prepaid >> 32 || (r->flags & ~7UL)) return 0;
    for (i = 0; i < r->syscall_count; ++i) {
        p = r->syscalls+i;
        if (p->base >> 32 || p->item >> 32 || (p->base && p->base < r->syscall_prepaid) ||
            (p->item && i != CVM_SYS_DEPLOY && i != CVM_SYS_KECCAK &&
             i != CVM_SYS_META_TX_V0 && i != CVM_SYS_SEND_MESSAGE_TO_L1)) return 0;
    }
    return 1;
}

static int request_valid(const CvmWorker *w, const CvmRequest *r)
{
    size_t i;
    if (!r->code.image || r->code.image->engine != w->engine ||
        r->code.metering > CVM_BY_STEPS || (r->code.tx && !cvm_tx_valid(r->code.tx)) ||
        r->kind < CVM_EXTERNAL || r->kind > CVM_L1_HANDLER ||
        !felt_valid(&r->class_hash) || !felt_valid(&r->selector) ||
        !felt_valid(&r->caller) || !felt_valid(&r->contract) || (r->count && !r->args) ||
        (r->block && !felt_valid(&r->block->sequencer)) ||
        (r->tx && !cvm_tx_valid(r->tx)) || (r->flags & ~(CVM_VALIDATE | CVM_COUNT_HOLES)))
        return 0;
    /* Anything below 2^251 is canonical. Keep the full field check at
     * and above that boundary, including the highest legal felt. */
    for (i = 0; i < r->count; ++i)
        if ((r->args[i].limb[3] >> 59) && !felt_valid(r->args+i)) return 0;
    return 1;
}

static void add(CvmResources *sum, Counts *into, const CvmResources *more)
{
    size_t i;
    sum->steps += more->steps;
    sum->holes += more->holes;
    sum->blakes += more->blakes;
    for (i = 0; i < more->builtin_count; ++i) into->builtins[i] += more->builtins[i];
    for (i = 0; i < more->syscall_count; ++i) {
        into->syscalls[i].count += more->syscalls[i].count;
        into->syscalls[i].items += more->syscalls[i].items;
    }
}

static void sum_up(CvmWorker *w, CvmReceipt *out)
{
    Counts *both;
    size_t i;
    /* With no nested calls the receipt can share the immutable counts
     * of its only record. All three views have the same lifetime. */
    if (w->call_count == 1) {
        static const Counts empty = {{0},{{0,0}}};
        out->total = w->calls[0].own;
        if (w->calls[0].metering == CVM_BY_STEPS) out->by_steps = out->total;
        else {
            out->by_steps.builtins = empty.builtins;
            out->by_steps.syscalls = empty.syscalls;
            out->by_steps.builtin_count = CVM_MUL_MOD+1;
            out->by_steps.syscall_count = CVM_SYS_COUNT;
        }
        return;
    }
    both = w->counts+w->limits.calls;
    memset(both,0,2*sizeof *both);
    out->total.builtins = both[0].builtins;
    out->total.syscalls = both[0].syscalls;
    out->by_steps.builtins = both[1].builtins;
    out->by_steps.syscalls = both[1].syscalls;
    out->total.builtin_count = out->by_steps.builtin_count = CVM_MUL_MOD+1;
    out->total.syscall_count = out->by_steps.syscall_count = CVM_SYS_COUNT;
    for (i = 0; i < w->call_count; ++i) {
        add(&out->total,both,&w->calls[i].own);
        if (w->calls[i].metering == CVM_BY_STEPS) add(&out->by_steps,both+1,&w->calls[i].own);
    }
}

static CvmStatus refused(CvmReceipt *out, CvmReason why)
{
    out->failure.reason = why;
    out->failure.call = CVM_NO_CALL;
    return out->status = CVM_BAD_REQUEST;
}

/* Copy the arguments and run the outermost call. */
static CvmError start(CvmWorker *w, const CvmRequest *r, size_t *index)
{
    Target t;
    Felt *args;
    memset(&t,0,sizeof t);
    args = cvm_words(w,r->count);
    if (!args) return CVM_LIMIT;
    if (r->count) memcpy(args,r->args,r->count*sizeof *args);
    t.kind = r->kind;
    t.caller = r->caller;
    t.contract = r->contract;
    t.class_hash = r->class_hash;
    t.selector = r->selector;
    t.args = args;
    t.count = r->count;
    t.gas = r->gas;
    t.code = &r->code;
    if (r->class_hash.limb[0] | r->class_hash.limb[1] | r->class_hash.limb[2] |
        r->class_hash.limb[3]) {
        w->classes[0].hash = r->class_hash;
        w->classes[0].code = r->code;
        w->classes[0].found = 1;
        w->class_count = 1;
    }
    return cvm_invoke(w,NULL,&t,index);
}

CvmStatus cvm_worker_call(CvmWorker *w, const CvmRequest *r, CvmReceipt *out)
{
    const CvmCall *c;
    CvmAccess *a;
    size_t i, first;
    if (!out) return CVM_BAD_REQUEST;
    memset(out,0,sizeof *out);
    if (!w || !r) return refused(out,CVM_WHY_REQUEST);
    if (w->busy) return refused(out,CVM_WHY_BUSY);
    w->call_count = 0;
    if (!rules_valid(r->rules)) return refused(out,CVM_WHY_RULES);
    if (!request_valid(w,r)) return refused(out,CVM_WHY_REQUEST);
    w->busy = 1;
    w->request = r;
    w->host = r->host;
    w->status = CVM_RETURNED;
    memset(&w->failure,0,sizeof w->failure);
    w->failure.call = CVM_NO_CALL;
    w->gas_left = r->gas;
    w->spent = w->spent_by_steps = w->drawn = 0;
    w->point_count = 0;
    cvm_state_clear(w);
    if (start(w,r,&first)) {
        out->status = w->status;
        out->failure = w->failure;
        out->failure.gas_left = w->gas_left;
        out->failure.steps = w->spent_by_steps < r->steps ? w->spent_by_steps : r->steps;
        for (i = 0; i < w->call_count; ++i)
            if (w->calls[i].status == CVM_BAD_REQUEST) w->calls[i].status = w->status;
    } else {
        c = w->calls+first;
        out->status = c->status;
        out->gas_used = c->gas_used;
        out->gas_left = r->gas-c->gas_used;
        out->result = c->result;
        out->result_count = c->result_count;
        sum_up(w,out);
        for (i = 0; i < w->access_count; ++i) {
            a = w->accesses+i;
            a->apply = !a->undone && (a->kind == CVM_ACCESS_WRITE ||
                a->kind == CVM_ACCESS_DEPLOY || a->kind == CVM_ACCESS_REPLACE);
        }
        out->accesses = w->access_count ? w->accesses : NULL;
        out->access_count = w->access_count;
        out->events = w->emitted ? w->events : NULL;
        out->event_count = w->emitted;
        out->messages = w->sent ? w->messages : NULL;
        out->message_count = w->sent;
    }
    out->calls = w->call_count;
    w->busy = 0;
    return out->status;
}

const CvmCall *cvm_call_at(const CvmWorker *w, size_t i)
{
    return w && i < w->call_count ? w->calls+i : NULL;
}
