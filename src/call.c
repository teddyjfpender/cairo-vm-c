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
    return w->spent > w->limits.steps ? cvm_over(w,"limits.steps") : CVM_OK;
}

/* What segment zero holds until a class writes behind it: the program, and in
 * Cairo 1 the pointer to the prices. */
static size_t program_cells(const CvmClass *image)
{
    return image->program->count+!image->legacy;
}

/* The segment that stands for the frame pointer of whoever called the entry
 * point. In Starknet that is the number zero, which nobody can write through. */
static long caller_frame(const Frame *f)
{
    return f->system.seg+(f->image->legacy ? 3 : 2);
}

static int counts_holes(const Frame *f)
{
    return f->w->calls[f->call].metering == CVM_BY_STEPS ||
        (f->w->request->flags & CVM_COUNT_HOLES);
}

/* A write behind the end of a segment, which was narrowed to what it holds.
 * Starknet lets the class go on. When it is done, the program must have its size,
 * and in Cairo 0 also the arrays that the class was given: finish refuses
 * them then. So make room, once for each segment and only in the memory
 * that this call has for it: cvm_clear empties all of it. */
CVM_COLD
static int grow(void *context, long seg)
{
    CvmTouch *touch;
    CvmAddr a;
    Segment *s;
    size_t cap;
    Frame *f;
    f = context;
    cap = f->w->limits.cells;
    if (!seg) cap += f->image->program->count+1;
    else if (seg <= f->system.seg || seg == caller_frame(f) ||
             (!f->image->legacy && seg == (long)f->info)) return 0;
    s = f->vm->segments+seg;
    if (s->cap == cap) return 0;
    s->cap = cap;
    touch = &f->machine->touch;
    if (!touch->whole[seg]) return 1;
    if (f->image->legacy) f->refused = 1;
    /* The cells that it had count as touched, but no hole behind them. */
    a.seg = seg;
    if (counts_holes(f))
        for (a.off = 0; a.off < s->used; ++a.off) cvm_touch_cell(f->vm,touch,a);
    touch->whole[seg] = 0;
    return 1;
}

/* Bind the machine to the class. If that fails, the machine is still empty and
 * has the class of an earlier call, which may be gone: do not look at it. */
static CvmError bind(Frame *f, const CvmClass *image, const CvmEntry *e)
{
    CvmWorker *w;
    Segment *s;
    size_t i, plain;
    int changed;
    w = f->w;
    plain = e->count+2;
    if (w->calls[f->call].count > w->limits.cells) return cvm_over(w,"limits.cells");
    /* reserve_caps fixes the stack and plain tail. cvm_clear restores
     * narrowed plain segments, so only builtin positions can differ.
     * Only compare lengths here. The old program may have been freed. */
    s = f->vm->segments;
    changed = s[0].cap-s[0].used != 1+w->limits.cells;
    w->caps[0] = image->program->count+1+w->limits.cells;
    for (i = 2; i < CVM_CONTRACT_BUILTINS+2; ++i) {
        w->caps[i] = i < plain ? w->limits.builtin_cells : w->limits.cells;
        changed |= s[i].cap != w->caps[i];
    }
    if (changed) {
        if (cvm_shape(f->vm,image->program,w->caps)) return cvm_over(w,NULL);
    } else {
        s[0].used = image->program->count;
        f->vm->program = image->program;
    }
    /* Keep segment zero's backing pointer for cvm_cells_before. Its
     * reserved suffix opens only to a write there, see grow. */
    s[0].cap = program_cells(image);
    return CVM_OK;
}

/* Lay out the segments of a call and fill in its arguments, as Starknet does:
 * builtins, prices, syscalls, calldata, return frame, return address, and the
 * records of an arena if there is one. */
static void prepare(Frame *f, const CvmEntry *e, CvmWord gas)
{
    const CvmCall *c;
    CvmWorker *w;
    CvmRegs start;
    CvmValue *cell;
    Segment *s;
    size_t i, n, info;
    w = f->w;
    c = w->calls+f->call;
    n = e->count;
    info = 0;
    s = f->vm->segments;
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
    cvm_prices_write(s[n+2].data,w->request->rules);
    for (i = 0; i < c->count; ++i) set(s[n+4].data+i,c->args+i);
    /* Nobody may add to prices or calldata, and the OS reads all of them. */
    memset(f->machine->touch.whole,0,w->limits.segments);
    s[n+2].cap = s[n+2].used = CVM_PRICES;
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
}

/* The deprecated wrapper receives four arguments. Calldata is allocated
 * before the runner materializes the implicit argument array. There is no
 * program suffix, gas counter, price table or pair of span endpoints. */
static void prepare_legacy(Frame *f, const CvmEntry *e)
{
    const CvmCall *c;
    CvmRegs start;
    Segment *s;
    CvmValue *stack, *implicit;
    size_t i, n;
    c = f->w->calls+f->call;
    s = f->vm->segments;
    stack = s[1].data;
    n = e->count;
    implicit = s[n+4].data;
    implicit[0] = pointer(n+2,0);
    for (i = 0; i < n; ++i) {
        s[i+2].builtin = e->builtins[i];
        implicit[i+1] = pointer(i+2,0);
    }
    s[n+4].used = n+1;
    set(stack,&c->selector);
    stack[1] = pointer(n+4,0);
    set_word(stack+2,c->count);
    stack[3] = pointer(n+3,0);
    stack[4] = pointer(n+5,0);
    stack[5] = pointer(n+6,0);
    s[1].used = 6;
    for (i = 0; i < c->count; ++i) set(s[n+3].data+i,c->args+i);
    s[n+3].cap = s[n+3].used = c->count;
    s[n+5].cap = s[n+6].cap = 0;
    memset(f->machine->touch.whole,0,f->w->limits.segments);
    f->machine->touch.whole[n+3] = 1;
    f->host.next_segment = n+7;
    f->host.syscall = cvm_legacy_syscall;
    f->host.context = f;
    f->system.seg = (long)n+2;
    f->vm->sign_at_write = 1;
    start.pc.seg = 0;
    start.pc.off = e->pc;
    start.ap = start.fp = 6;
    cvm_start(f->vm,start);
}

/* The steps that a call may still take, when all that ran are counted. */
static CvmWord steps_left(const CvmWorker *w, CvmWord metering)
{
    CvmWord all, own;
    all = w->limits.steps-w->spent;
    own = w->request->steps-w->spent_by_steps;
    /* Blockifier's ResourceTracker only debits steps-metered code but
     * tests the shared counter before every instruction. A gas-metered
     * parent must stop after a child uses the last step. An omitted
     * budget (zero) still permits an entirely gas-metered request. */
    if (!own && w->request->steps) return 0;
    return metering == CVM_BY_STEPS && own < all ? own : all;
}

/* Do the instruction at which the loop ended. Both cases below share this one call:
 * with two, GCC inlines other things and the loops with rows get slower. */
static CvmError last_step(Frame *f, CvmRegs *rows)
{
    if (rows) *rows = f->vm->r;
    TRY(cvm_step(f->vm));
    ++f->done;
    return CVM_OK;
}

/* A syscall that ran calls has ended the loop. Do the rest of its instruction, as
 * the Rust VM does before it looks at the steps again. No compiler writes a second
 * syscall there, and nobody could tell which of them it was. */
static CvmError finish_step(Frame *f, const CvmHints *h, CvmRegs *rows)
{
    size_t i, k, end;
    f->cut = 0;
    end = h->bounds[f->vm->r.pc.off+1];
    for (i = h->bounds[f->vm->r.pc.off]; h->hints[i].kind != CVM_SYSCALL; ++i) {}
    for (k = i+1; k < end; ++k)
        if (h->hints[k].kind == CVM_SYSCALL) return cvm_stop(f->w,CVM_WHY_HINT,CVM_HINT);
    while (++i < end) TRY(cvm_hint_run(f->vm,h->hints+i,&f->host));
    f->vm->hint_failed = 0;             /* the syscall that ended the loop */
    return last_step(f,rows);
}

/* An instruction wrote behind the end of a segment. It checks all its writes before it
 * changes anything, so if the segment can grow, do it again. */
CVM_COLD
static CvmError grown_step(Frame *f, CvmRegs *rows)
{
    CvmError err;
    do {
        if (!cvm_room(f->vm)) return CVM_LIMIT;
        err = last_step(f,rows);
    } while (err == CVM_LIMIT);
    return err;
}

/* Something is full, and grow has made no room. Name the limit, so that the
 * host can raise it. No limit helps a write through the frame pointer of the
 * caller, which fails, nor one behind the prices or the execution info of a Cairo 1
 * class: they are other segments in Starknet, so there is no verdict. */
CVM_COLD
static CvmError too_full(Frame *f)
{
    const char *name;
    long seg;
    seg = *f->vm->full;
    switch (seg) {
    case CVM_FULL_NOTHING: name = NULL; break;          /* memory ran out */
    case CVM_FULL_SEGMENTS: name = "limits.segments"; break;
    case CVM_FULL_KEYS: name = "limits.dict_keys"; break;
    case CVM_FULL_ACCESSES: name = "limits.dict_accesses"; break;
    case CVM_FULL_GATES: name = "limits.gates"; break;
    case 1: name = "limits.stack"; break;
    default:
        if (seg > 1 && seg < (f->image->legacy ? f->system.seg : PRICES(f)))
            name = "limits.builtin_cells";
        else if (seg == caller_frame(f)) return cvm_stop(f->w,CVM_WHY_VM,CVM_ADDRESS);
        else if (!f->image->legacy && (seg == PRICES(f) || (seg && seg == (long)f->info)))
            return cvm_stop(f->w,CVM_WHY_RETURN,CVM_LIMIT);
        else name = "limits.cells";
    }
    return cvm_over(f->w,name);
}

/* Inspect only the instruction that actually stopped the innermost
 * frame. Never invoke a hint, deduce a builtin, or modify memory here.
 * For other segments Rust allocates in a different order. Decline to
 * name those pointers rather than put local offsets into a receipt. */
static int diagnostic_value(CvmFault *fault, int i, CvmValue x)
{
    if (x.kind == CVM_FELT) {
        fault->segment[i] = -1;
        fault->value[i] = x.as.f;
    } else if (x.kind == CVM_PTR && (x.as.p.seg == 0 || x.as.p.seg == 1)) {
        fault->segment[i] = (int)x.as.p.seg;
        fault->value[i].limb[0] = x.as.p.off;
    } else return 0;
    return 1;
}

static void diagnostic_pair(CvmFault *fault, CvmFaultKind kind, CvmValue a, CvmValue b)
{
    if (diagnostic_value(fault,0,a) && diagnostic_value(fault,1,b)) fault->kind = kind;
}

CVM_COLD
static void instruction_fault(CvmFault *fault, const Cvm *v, CvmError err)
{
    CvmAddr a[3];
    CvmValue x, y, dst, result;
    CvmInsn d;
    CvmError e;
    if (v->r.pc.seg || (err != CVM_ASSERT && err != CVM_MISSING && err != CVM_OPERAND &&
                          err != CVM_INSTRUCTION))
        return;
    x = cvm_read(v,v->r.pc);
    if (x.kind != CVM_FELT || (x.as.f.limb[1] | x.as.f.limb[2] | x.as.f.limb[3]) ||
        !cvm_decode(&d,x.as.f.limb[0],0) || d.ext) return;
    e = cvm_operands_at(v,&v->r,&d,a);
    if (e) {
        if (d.source == 1 && e == CVM_OPERAND) fault->kind = CVM_FAULT_IMMEDIATE;
        if (e != err) return;
        if (!d.source && e == CVM_MISSING) fault->kind = CVM_FAULT_DEREF;
        if (!d.source && e == CVM_OPERAND) fault->kind = CVM_FAULT_NOT_PTR;
        return;
    }
    if (err == CVM_INSTRUCTION) return;
    x = cvm_read(v,a[0]);
    y = cvm_read(v,a[1]);
    dst = cvm_read(v,a[2]);
    if (err == CVM_MISSING) {
        if (!x.kind && d.opcode != 1) {
            if (d.opcode == 4 && d.res && dst.kind && y.kind) return;
            fault->kind = CVM_FAULT_OP0;
            fault->segment[0] = 1;
            fault->value[0].limb[0] = a[0].off;
        } else if (!y.kind && (unsigned long)a[1].seg <= 1) {
            if (d.opcode == 4 && dst.kind) return;
            fault->kind = CVM_FAULT_OP1;
            fault->segment[0] = (int)a[1].seg;
            fault->value[0].limb[0] = a[1].off;
        } else if (!dst.kind && x.kind && y.kind && d.opcode != 4 && d.opcode != 1)
            fault->kind = CVM_FAULT_DST;
        return;
    }
    if (!x.kind || !y.kind) return;
    if (err == CVM_OPERAND) {
        if (d.res == 2 && (x.kind == CVM_PTR || y.kind == CVM_PTR))
            diagnostic_pair(fault,CVM_FAULT_MUL,x,y);
        else if (d.pc == 2 && !d.res && y.kind == CVM_PTR && !d.ap && !d.opcode)
            fault->kind = CVM_FAULT_JUMP;
        return;
    }
    if (d.opcode == 1) {
        result = pointer(0,v->r.pc.off+1+(d.source == 1));
        if (!cvm_equal(&x,&result)) diagnostic_pair(fault,CVM_FAULT_RETURN_PC,x,result);
        else diagnostic_pair(fault,CVM_FAULT_RETURN_FP,dst,pointer(1,v->r.fp));
    } else if (d.opcode == 4 && d.pc != 4) {
        if (!d.res) result = y;
        else {
            if (x.kind != CVM_FELT || y.kind != CVM_FELT) return;
            result.kind = CVM_FELT;
            if (d.res == 1) felt_add(&result.as.f,&x.as.f,&y.as.f);
            else if (d.res == 2) felt_mul(&result.as.f,&x.as.f,&y.as.f);
            else return;
        }
        if (dst.kind && !cvm_equal(&dst,&result))
            diagnostic_pair(fault,CVM_FAULT_ASSERT,dst,result);
    }
}

/* Did a Cairo 1 class fail because its execution info holds another value than it
 * wants there? The info is one segment here and eight in Starknet: a write behind the
 * end of one, which succeeds there, meets the next one here. */
CVM_COLD
static int info_missed(const Frame *f)
{
    CvmAddr at[3];
    CvmValue x;
    CvmInsn d;
    if (f->image->legacy || !f->info) return 0;
    x = cvm_read(f->vm,f->vm->r.pc);
    if (x.kind != CVM_FELT || !cvm_decode(&d,x.as.f.limb[0],x.as.f.limb[1]) ||
        cvm_operands_at(f->vm,&f->vm->r,&d,at)) return 0;
    if (at[1].seg == (long)f->info) return 1;
    at[0].seg = 1;
    at[0].off = f->vm->r.ap;
    x = cvm_read(f->vm,at[0]);
    return (d.ext == 1 || d.ext == 2) && x.kind == CVM_PTR && x.as.p.seg == (long)f->info;
}

/* Execute up to the return address, an error or the end of the steps. */
static CvmError execute(Frame *f, const CvmHints *h, CvmAddr stop, int count_holes,
                        CvmError *diagnose)
{
    CvmWorker *w;
    CvmRegs *rows;
    CvmError err;
    size_t n, skipped;
    int trace;
    *diagnose = CVM_OK;
    w = f->w;
    trace = (w->limits.flags & CVM_WORKER_TRACE) != 0;
    err = CVM_OK;
    while (!err && !SAME(f->vm->r.pc,stop) &&
           (n = steps_left(w,w->calls[f->call].metering)) != 0) {
        skipped = 0;
        rows = NULL;
        if (trace || count_holes) {
            rows = f->machine->rows+(trace ? f->base : 0);
            if (n > w->row_count) n = w->row_count;
        }
        if (w->limits.flags & CVM_WORKER_CHECKED)
            err = cvm_run_hinted(f->vm,h,&f->host,n,&stop,rows,&f->done,0);
        else if (count_holes && !trace)
            err = cvm_meter_hinted(f->vm,h,&f->host,n,&stop,rows,&f->done,
                                   &f->machine->touch,&skipped);
        else if (rows)
            err = cvm_observe_hinted(f->vm,h,&f->host,n,&stop,rows,&f->done);
        else err = cvm_run_hinted(f->vm,h,&f->host,n,&stop,NULL,&f->done,1);
        if (f->cut) err = finish_step(f,h,rows ? rows+(f->done-skipped) : NULL);
        if (!f->vm->hint_failed && err == CVM_LIMIT)
            err = grown_step(f,rows ? rows+(f->done-skipped) : NULL);
        if (count_holes && cvm_touch_rows(f->vm,&f->machine->touch,rows,f->done-skipped) && !err)
            err = CVM_HINT;
        f->base += f->done;
        f->done = 0;
        TRY(cvm_count_steps(f));
    }
    if (err) {
        if (!f->image->legacy && cvm_price_missed(f,h)) return cvm_stop(w,CVM_WHY_PRICE,err);
        if (err == CVM_LIMIT) return too_full(f);
        if ((err == CVM_ASSERT || err == CVM_CONFLICT) && w->status == CVM_RETURNED &&
            info_missed(f)) return cvm_stop(w,CVM_WHY_RETURN,err);
        if (w->status == CVM_RETURNED && f->sys < 0 && !f->vm->hint_failed)
            *diagnose = err;
        /* Versions of the Rust VM differ about an instruction that no compiler writes. */
        if (err == CVM_INSTRUCTION && !f->vm->hint_failed && cvm_open_instruction(f->vm))
            return cvm_stop(w,CVM_WHY_HINT,err);
        /* A value that a builtin refuses is a fault of the contract. */
        return cvm_stop(w,err <= CVM_MATH || err == CVM_BUILTIN ? CVM_WHY_VM : CVM_WHY_HINT,err);
    }
    if (SAME(f->vm->r.pc,stop)) return CVM_OK;
    if (w->spent == w->limits.steps) return cvm_over(w,"limits.steps");
    return cvm_stop(w,CVM_WHY_STEPS,CVM_LIMIT);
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

/* The class wrote behind its program. Starknet looks at that before anything else,
 * except for the pointer of range_check96: a Cairo 1 class with this builtin that
 * returns none into its segment gets no verdict. */
CVM_COLD
static CvmError outgrown(Frame *f, const CvmEntry *e)
{
    CvmAddr a;
    CvmValue x;
    size_t i;
    for (i = 0; i < e->count && e->builtins[i] != CVM_RANGE96; ++i) {}
    if (!f->image->legacy && i < e->count) {
        a.seg = 1;
        a.off = f->vm->r.ap-e->count-5+i;
        x = cvm_read(f->vm,a);
        if (x.kind != CVM_PTR || (size_t)x.as.p.seg != i+2)
            return cvm_stop(f->w,CVM_WHY_RETURN,CVM_HINT);
    }
    return cvm_stop(f->w,CVM_WHY_VM,CVM_ADDRESS);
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
    size_t i, n, cells;
    int legacy;
    w = f->w;
    c = w->calls+f->call;
    n = e->count;
    legacy = f->image->legacy != NULL;
    cells = n+(legacy ? 3 : 5);
    s = f->vm->segments;
    if (!legacy && cvm_price_invented(f)) return cvm_stop(w,CVM_WHY_PRICE,CVM_HINT);
    if (s[0].used != program_cells(f->image)) return outgrown(f,e);
    /* Compiled Cairo 0 code leaves its registers so. No rule says what becomes of
     * code that does not, so there is no verdict on it. */
    if (legacy && !f->refused &&
        (!f->base || f->vm->r.fp || f->vm->r.ap != s[1].used || f->vm->r.ap < cells))
        return cvm_stop(w,CVM_WHY_RETURN,CVM_HINT);
    if (!f->base || f->scope_count || f->vm->r.fp || f->vm->r.ap != s[1].used || f->vm->r.ap < cells ||
        s[f->system.seg].used != f->system.off) goto unknown;
    x = s[1].data+f->vm->r.ap-cells;
    for (i = 0; i < cells; ++i) if (!x[i].kind) goto unknown;
    if (legacy) {
        if (x->kind != CVM_PTR || !SAME(x->as.p,f->system)) goto unknown;
        ++x;
    }
    for (i = 0; i < n; ++i, ++x) {
        if (x->kind != CVM_PTR || (size_t)x->as.p.seg != i+2 ||
            (e->builtins[i] == CVM_RANGE96 && !fill96(s+i+2,x->as.p.off))) goto unknown;
        err = cvm_validate(f->vm,(long)i+2,&end);
        if (err == CVM_LIMIT) return too_full(f);
        if (err) return cvm_stop(w,legacy ? CVM_WHY_VM : CVM_WHY_RETURN,err);
        if (!SAME(x->as.p,end)) goto unknown;
        w->counts[f->call].builtins[e->builtins[i]] =
            (end.off-(e->builtins[i] == CVM_ARENA ? 3 : 0))/widths[e->builtins[i]];
    }
    if (legacy) {
        if (x[0].kind != CVM_FELT || !FITS_WORD(x[0].as.f) || x[1].kind != CVM_PTR)
            goto unknown;
        a = b = x[1].as.p;
        b.off += x[0].as.f.limb[0];
    } else {
        if (x[0].kind != CVM_FELT || !FITS_WORD(x[0].as.f) ||
            x[1].kind != CVM_PTR || !SAME(x[1].as.p,f->system) ||
            x[2].kind != CVM_FELT || !FITS_WORD(x[2].as.f) || x[2].as.f.limb[0] > 1 ||
            x[3].kind != CVM_PTR || x[4].kind != CVM_PTR ||
            !valid_counter(gas,c->gas_given-gas,x[0].as.f.limb[0])) goto unknown;
        a = x[3].as.p;
        b = x[4].as.p;
    }
    /* Starknet does not look where the pointer of an empty Cairo 0 result leads. */
    if (!(legacy && SAME(a,b)) &&
        ((size_t)a.seg >= f->vm->count || a.seg != b.seg || a.off > b.off ||
         b.off > s[a.seg].used)) goto unknown;
    n = b.off-a.off;
    result = cvm_words(w,n);
    if (!result) return CVM_LIMIT;
    out = n ? s+a.seg : s;
    for (i = 0; i < n; ++i, ++a.off) {
        CvmValue v;
        v = a.seg ? out->data[a.off] : cvm_read(f->vm,a);
        if (v.kind != CVM_FELT) goto unknown;
        result[i] = v.as.f;
    }
    /* This is the last thing that Starknet looks at. */
    if (f->refused) return cvm_stop(w,CVM_WHY_VM,CVM_ADDRESS);
    c->result = result;
    c->result_count = n;
    if (c->metering == CVM_BY_GAS) c->gas_used = c->gas_given-x[0].as.f.limb[0];
    c->status = !legacy && x[2].as.f.limb[0] ? CVM_PANICKED : CVM_RETURNED;
    return CVM_OK;
unknown:
    if (legacy) return cvm_stop(w,CVM_WHY_VM,CVM_ASSERT);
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
    return cvm_answer(w,"host.witness",w->host->witness(w->host->context,&seen),0);
}

/* A call that fails before its first step has one word to say. */
CVM_COLD
static CvmError fail_early(CvmWorker *w, CvmCall *c, const char *why)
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

static int is_call(CvmValue x)
{
    CvmInsn d;
    return x.kind == CVM_FELT && !(x.as.f.limb[2] | x.as.f.limb[3]) &&
        cvm_decode(&d,x.as.f.limb[0],x.as.f.limb[1]) && d.opcode == 1 &&
        !d.res && (d.pc == 1 || d.pc == 2);
}

/* Follow the saved frame pointers from the function that runs to the entry
 * point. Below each frame lie the frame of its caller and the address after the
 * call instruction, which has one word or two. What compiled code does not do,
 * such as a call from outside the code, ends the list. */
CVM_COLD
static size_t open_functions(const Frame *f, CvmWord *out)
{
    const Cvm *vm;
    CvmValue back, saved;
    CvmAddr fp, at;
    size_t n;
    vm = f->vm;
    fp.seg = 1;
    fp.off = vm->r.fp;
    for (n = 0; n < CVM_FRAMES && fp.off >= 2; ++n) {
        at = fp;
        --at.off;
        back = cvm_read(vm,at);
        --at.off;
        saved = cvm_read(vm,at);
        /* The entry point returns to a segment of its own, not to code. */
        if (back.kind != CVM_PTR || back.as.p.seg || saved.kind != CVM_PTR ||
            saved.as.p.seg != 1 || saved.as.p.off == fp.off) break;
        fp = saved.as.p;
        at = back.as.p;
        if (!at.off--) break;
        if (!is_call(cvm_read(vm,at)) && (!at.off-- || !is_call(cvm_read(vm,at)))) break;
        out[n] = at.off;
    }
    return n;
}

/* Does a Cairo 0 class have an error message for one of the places where c stands? */
CVM_COLD
static int has_message(const CvmClass *image, const CvmCall *c)
{
    const CvmLegacyMessage *m;
    CvmWord pc;
    size_t i, k;
    for (i = 0; i < image->message_count; ++i)
        for (m = image->messages+i, k = 0; k <= c->frame_count; ++k) {
            pc = k ? c->frames[k-1] : c->pc;
            if (pc >= m->start && pc < m->end) return 1;
        }
    return 0;
}

static CvmError run(Frame *f, const CvmClass *image, const CvmEntry *e, CvmWord gas)
{
    CvmWorker *w;
    CvmCall *c;
    CvmError err, late, diagnose;
    CvmWord holes;
    CvmAddr stop;
    int count_holes;
    w = f->w;
    c = w->calls+f->call;
    c->status = CVM_BAD_REQUEST;        /* open, until finish says otherwise */
    f->machine = cvm_machine(w,image->program,c->depth-1);
    if (!f->machine) return CVM_LIMIT;
    f->vm = f->machine->vm;
    f->image = image;
    TRY(bind(f,image,e));
    *f->vm->full = CVM_FULL_NOTHING;
    f->vm->draw = draw;
    f->vm->draw_context = w;
    f->vm->grow = grow;
    f->vm->grow_context = f;
    f->first_point = w->point_count;
    stop.seg = (long)e->count+6;
    stop.off = 0;
    count_holes = counts_holes(f);
    if (image->legacy) prepare_legacy(f,e);
    else prepare(f,e,gas);
    err = execute(f,image->hints,stop,count_holes,&diagnose);
    /* Preserve the innermost failure before formatting it. Only the
     * diagnostic needs to reconstruct a possible failed felt product.
     * Its inputs are still live until finish/clear, and its only output
     * is the fault detail, independent of the price and VM verdict. */
    if (diagnose) instruction_fault(&w->fault,f->vm,diagnose);
    if (!err) err = finish(f,e,gas);
    c->own.steps = f->base;
    c->own.blakes = f->vm->blakes;
    if (count_holes) {
        holes = cvm_touch_holes(f->vm,&f->machine->touch,image->legacy ? 4 : e->count+4);
        if (!err) c->own.holes = holes;
    } else c->own.holes = CVM_NOT_COUNTED;
    late = show_witness(f,err);
    /* A program that made up a price is not one to judge, whatever stopped it. */
    if (err && !image->legacy && w->status == CVM_ENDED && cvm_price_invented(f)) {
        memset(&w->failure,0,sizeof w->failure);
        w->status = CVM_RETURNED;
        (void)cvm_stop(w,CVM_WHY_PRICE,err);
    }
    if (err && !w->failure.depth) {
        w->failure.call = f->call;
        w->failure.depth = c->depth;
        w->failure.pc = f->vm->r.pc.off;
        w->failure.class_hash = c->class_hash;
        w->failure.contract = c->contract;
        if (f->sys >= 0) w->failure.syscall = w->engine->names[f->sys];
    }
    if (err) {
        c->pc = f->vm->r.pc.off;
        c->frames = f->machine->frames;
        c->frame_count = open_functions(f,f->machine->frames);
        c->message = has_message(image,c);
    }
    /* cvm_clear leaves segment zero as it is, so make it wide again here. */
    f->vm->segments[0].cap = image->program->count+1+w->limits.cells;
    cvm_clear(f->vm,e->count+2,w->limits.cells);
    f->vm->grow = NULL;
    w->point_count = f->first_point;
    return err ? err : late;
}

CvmError cvm_invoke(CvmWorker *w, const Frame *parent, const Target *t, size_t *index)
{
    const CvmRules *rules;
    const CvmCode *code;
    const CvmEntry *e;
    Target found;
    CvmWord depth, gas;
    CvmCall *c;
    CvmError err;
    size_t i, first;
    Frame f;
    Mark m;
    rules = w->request->rules;
    depth = parent ? w->calls[parent->call].depth+1 : 1;
    if (t->kind != CVM_CONSTRUCTOR && depth > rules->max_depth)
        return cvm_refuse(w,t,CVM_WHY_DEPTH);
    code = t->code;
    if (!code) TRY(cvm_code_of(w,&t->class_hash,t,&code));
    e = NULL;
    for (i = 0; i < code->image->count && !e; ++i)
        if (code->image->entries[i].kind == t->kind && (t->kind == CVM_CONSTRUCTOR ||
            cvm_same(&code->image->entries[i].selector,&t->selector)))
            e = code->image->entries+i;
    if (!e && code->image->legacy) {
        for (i = 0; i < code->image->count; ++i) {
            if (code->image->entries[i].kind != t->kind) continue;
            if (cvm_zero(&code->image->entries[i].selector)) e = code->image->entries+i;
            break;
        }
    }
    if (t->kind == CVM_CONSTRUCTOR) {
        if (!e && t->count) return cvm_refuse(w,t,CVM_WHY_CONSTRUCTOR);
        if (e && depth > rules->max_depth) {
            found = *t;
            found.selector = constructor;
            return cvm_refuse(w,&found,CVM_WHY_DEPTH);
        }
        /* Compilers give it this name. Starknet runs no other. */
        if (e && code->image->legacy && !cvm_same(&e->selector,&constructor)) {
            found = *t;
            found.selector = e->selector;
            return cvm_refuse(w,&found,CVM_WHY_VM);
        }
    }
    if (w->call_count == w->limits.calls) return cvm_over(w,"limits.calls");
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
    c->own.syscall_count = code->image->legacy ? (size_t)CVM_SYS_WITH_LEGACY : CVM_SYS_COUNT;
    c->metering = code->metering == CVM_BY_STEPS ||
        (parent && w->calls[parent->call].metering == CVM_BY_STEPS) ? CVM_BY_STEPS : CVM_BY_GAS;
    gas = c->gas_given = c->metering == CVM_BY_STEPS ? rules->steps_call_gas : t->gas;
    c->status = CVM_RETURNED;
    if (!e && t->kind == CVM_CONSTRUCTOR) return CVM_OK;
    /* Zero may be true or forgotten. Both are safe on the other VM. */
    if (!parent && !code->image->legacy && t->kind != CVM_CONSTRUCTOR && cvm_zero(&t->selector)) {
        c->status = CVM_UNSUPPORTED;
        return cvm_blame(w,"selector",CVM_WHY_NO_SELECTOR);
    }
    if (c->metering == CVM_BY_STEPS ? !w->request->steps : !w->request->gas) {
        c->status = CVM_UNSUPPORTED;
        return c->metering == CVM_BY_STEPS ? cvm_blame(w,"steps",CVM_WHY_NO_STEPS) :
            cvm_blame(w,"gas",CVM_WHY_NO_GAS);
    }
    if (!e) err = fail_early(w,c,"ENTRYPOINT_NOT_FOUND");
    else if (!code->image->legacy && !charge(&gas,rules->entry)) err = fail_early(w,c,"Out of gas");
    else {
        memset(&f,0,sizeof f);
        f.w = w;
        f.call = *index;
        f.sys = -1;
        f.tx = t->tx ? t->tx : parent ? parent->tx : w->request->tx;
        f.shown = code->shown;
        err = run(&f,code->image,e,gas);
    }
    if (err) return err;
    if (c->status == CVM_PANICKED)
        for (i = *index; i < w->call_count; ++i) w->calls[i].undone = 1;
    cvm_state_close(w,c->status == CVM_PANICKED,m,first);
    return CVM_OK;
}

/* ---- One request ------------------------------------------------------- */

CVM_APART
static void add(CvmResources *sum, Counts *into, const CvmResources *more)
{
    size_t i;
    if (sum->syscall_count < more->syscall_count) sum->syscall_count = more->syscall_count;
    sum->steps += more->steps;
    if (more->holes == CVM_NOT_COUNTED) sum->holes = CVM_NOT_COUNTED;
    else if (sum->holes != CVM_NOT_COUNTED) sum->holes += more->holes;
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

CVM_COLD
static CvmStatus refused(CvmReceipt *out, CvmReason why, const char *field)
{
    out->failure.reason = why;
    out->failure.field = field;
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
    if (r->kind != CVM_CONSTRUCTOR) t.selector = r->selector;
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
    const char *field;
    CvmAccess *a;
    size_t i, first;
    if (!out) return CVM_BAD_REQUEST;
    memset(out,0,sizeof *out);
    if (!w || !r) return refused(out,CVM_WHY_REQUEST,w ? "request" : "worker");
    if (w->busy) return refused(out,CVM_WHY_BUSY,NULL);
    w->call_count = 0;
    w->fault.kind = CVM_FAULT_NONE;
    field = cvm_worker_rules_fault(w,r->rules,&i);
    if (field) {
        if (i < CVM_SYS_COUNT) out->failure.syscall = w->engine->names[i];
        return refused(out,CVM_WHY_RULES,field);
    }
    field = cvm_request_fault(r,w->engine);
    if (field) return refused(out,CVM_WHY_REQUEST,field);
    w->busy = 1;
    w->request = r;
    w->host = r->host;
    w->status = CVM_RETURNED;
    memset(&w->failure,0,sizeof w->failure);
    w->failure.call = CVM_NO_CALL;
    memset(&w->fault,0,sizeof w->fault);
    w->fault.segment[0] = w->fault.segment[1] = -1;
    w->gas_left = r->gas;
    w->spent = w->spent_by_steps = w->drawn = 0;
    w->point_count = 0;
    cvm_state_clear(w);
    if (start(w,r,&first)) {
        out->status = w->status;
        out->failure = w->failure;
        out->failure.gas_left = w->gas_left;
        out->failure.steps = w->spent_by_steps < r->steps ? w->spent_by_steps : r->steps;
        for (i = 0; i < w->call_count; ++i) {
            if (w->calls[i].status == CVM_BAD_REQUEST) w->calls[i].status = w->status;
            if (w->status == CVM_ENDED) w->calls[i].undone = 1;
        }
        /* The OS needs the initial value of every written key, including
         * writes before a protocol stop. No changes or logs survive. */
        if (w->status == CVM_ENDED) {
            for (i = 0; i < w->access_count; ++i) w->accesses[i].undone = 1;
            out->accesses = w->access_count ? w->accesses : NULL;
            out->access_count = w->access_count;
        }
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

const CvmFault *cvm_worker_fault(const CvmWorker *w)
{
    return w && !w->busy && w->status == CVM_ENDED && w->fault.kind ? &w->fault : NULL;
}
