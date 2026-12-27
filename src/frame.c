#include <string.h>
#include "internal.h"
#include "frame_internal.h"

typedef struct {
    CvmHost host;
    CvmFrame *f;
    int testing;
    CvmAddr system;
} Context;

static CvmValue num(CvmWord n)
{
    CvmValue v = { CVM_FELT, {{{0,0,0,0}}} };
    v.as.f.limb[0] = n;
    return v;
}

static CvmValue ptr(size_t seg, size_t off)
{
    CvmValue v = { CVM_PTR, {{{0,0,0,0}}} };
    v.as.p.seg = (long)seg;
    v.as.p.off = off;
    return v;
}

static int compare(const Felt *a, const Felt *b)
{
    int i;
    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i] ? -1 : 1;
    return 0;
}

static CvmError lookup(CvmFrame *f, const Felt *key, Felt *value, int sparse)
{
    size_t lo, hi, i;
    int cmp;
    for (i = f->write_count; i-- > 0;)
        if (!compare(key,&f->writes[i].key)) {
            *value = f->writes[i].value;
            return CVM_OK;
        }
    lo = 0;
    hi = f->state_count;
    while (lo < hi) {
        i = lo + (hi-lo)/2;
        cmp = compare(key,&f->state[i].key);
        if (!cmp) {
            *value = f->state[i].value;
            return CVM_OK;
        }
        if (cmp > 0) lo = i+1;
        else hi = i;
    }
    if (!sparse) return CVM_MISSING;
    *value = num(0).as.f;
    return CVM_OK;
}

static CvmError span(const Cvm *v, const CvmValue *args, CvmSpan *r)
{
    CvmAddr a, b;
    if (args[0].kind != CVM_PTR || args[1].kind != CVM_PTR) return CVM_HINT;
    a = args[0].as.p;
    b = args[1].as.p;
    if ((size_t)a.seg >= v->count || a.seg != b.seg || a.off > b.off ||
        b.off > cvm_size(v,b.seg)) return CVM_ADDRESS;
    r->begin = a;
    r->end = b;
    while (a.off < b.off) {
        if (a.seg ? v->segments[a.seg].data[a.off].kind != CVM_FELT :
            cvm_read(v,a).kind != CVM_FELT) return CVM_HINT;
        ++a.off;
    }
    return CVM_OK;
}

static CvmError info(Context *c, Cvm *v, CvmValue *out)
{
    CvmAddr p;
    CvmValue x;
    size_t i, next;
    next = c->host.next_segment;
    if (c->testing) {
        /* Cairo 2.22 runner, empty spans for signature, resource bounds,
         * paymaster, deployment data and proof facts. Block and transaction
         * fields are zero. ExecutionInfo starts at offset 22. */
        if (next >= v->count) return CVM_LIMIT;
        if (v->segments[next].used || v->segments[next].builtin) return CVM_HINT;
        for (i = 0; i < 22; ++i) {
            x = (i == 3 || i == 4 || i == 8 || i == 9 || i == 11 ||
                 i == 12 || (i >= 15 && i <= 18)) ? ptr(next,0) : num(0);
            TRY(cvm_write(v,ptr(next,i).as.p,x));
        }
        *out = ptr(next,22);
        TRY(cvm_write(v,ptr(next,22).as.p,ptr(next,19)));
        TRY(cvm_write(v,ptr(next,23).as.p,ptr(next,0)));
        x.kind = CVM_FELT;
        x.as.f = c->f->caller;
        TRY(cvm_write(v,ptr(next,24).as.p,x));
        x.as.f = c->f->contract;
        TRY(cvm_write(v,ptr(next,25).as.p,x));
        x.as.f = c->f->selector;
        TRY(cvm_write(v,ptr(next,26).as.p,x));
        ++c->host.next_segment;
        return CVM_OK;
    }
    if (next > v->count || v->count-next < 3) return CVM_LIMIT;
    for (i = next; i < next+3; ++i)
        if (v->segments[i].used || v->segments[i].builtin ||
            v->segments[i].arena_info) return CVM_HINT;
    *out = ptr(next+2,0);
    p = out->as.p;
    TRY(cvm_write(v,p,ptr(next,0)));
    ++p.off;
    TRY(cvm_write(v,p,ptr(next+1,0)));
    ++p.off;
    x.kind = CVM_FELT;
    x.as.f = c->f->caller;
    TRY(cvm_write(v,p,x));
    ++p.off;
    x.as.f = c->f->contract;
    TRY(cvm_write(v,p,x));
    ++p.off;
    x.as.f = c->f->selector;
    TRY(cvm_write(v,p,x));
    c->host.next_segment += 3;
    return CVM_OK;
}

static CvmError failure(Context *c, Cvm *v, CvmWord gas, CvmValue *response,
                        const char *message)
{
    CvmValue x;
    size_t next;
    next = c->host.next_segment;
    if (next >= v->count) return CVM_LIMIT;
    if (v->segments[next].used || v->segments[next].builtin) return CVM_HINT;
    x = num(0);
    if (!felt_parse(&x.as.f,message)) return CVM_HINT;
    TRY(cvm_write(v,ptr(next,0).as.p,x));
    ++c->host.next_segment;
    response[0] = num(gas);
    response[1] = num(1);
    response[2] = ptr(next,0);
    response[3] = ptr(next,1);
    return CVM_OK;
}

enum { INFO, READ, WRITE, EMIT, LIBRARY };

/* Big-endian ASCII selector packed into two little-endian limbs. */
static int selector(const CvmValue *x)
{
    const CvmWord *w;
    if (x->kind != CVM_FELT) return -1;
    w = x->as.f.limb;
    if (w[2] || w[3]) return -1;
    if (w[0] == 0x74696f6e496e666fUL && w[1] == 0x4765744578656375UL) return INFO;
    if (w[0] == 0x7261676552656164UL && w[1] == 0x53746fUL) return READ;
    if (w[0] == 0x6167655772697465UL && w[1] == 0x53746f72UL) return WRITE;
    if (w[0] == 0x6d69744576656e74UL && w[1] == 0x45UL) return EMIT;
    if (w[0] == 0x7261727943616c6cUL && w[1] == 0x4c6962UL) return LIBRARY;
    return -1;
}

static CvmError syscall(void *ctx, Cvm *v, CvmAddr a)
{
    static const int widths[] = {2,4,5,6,6};
    CvmSpan args;
    CvmValue response[4];
    const CvmValue *x;
    const Segment *system;
    CvmWord cost;
    Context *c;
    CvmFrame *f;
    CvmEvent *e;
    int op, n, i, domain;
    c = ctx;
    f = c->f;
    if (!SAME(c->system,a) || a.off > (CvmWord)-1-8) return CVM_HINT;
    /* entry() checked the dedicated system segment. A complete request
     * is a contiguous, immutable span until response installation. */
    system = v->segments+a.seg;
    if (a.off >= system->used) return CVM_HINT;
    x = system->data+a.off;
    op = selector(x);
    if (op < 0 || (op == LIBRARY && !c->testing)) return CVM_HINT;
    if ((size_t)widths[op] > system->used-a.off) return CVM_MISSING;
    for (i = 1; i < widths[op]; ++i)
        if (!x[i].kind) return CVM_MISSING;
    a.off += widths[op];
    if (x[1].kind != CVM_FELT || !FITS_WORD(x[1].as.f)) return CVM_HINT;
    cost = op == INFO ? f->info_cost : op == READ ? f->read_cost :
        op == WRITE ? f->write_cost : op == LIBRARY ? 61000 : f->emit_cost;
    domain = 0;
    if (op == READ || op == WRITE) {
        if (x[2].kind != CVM_FELT ||
            x[3].kind != CVM_FELT || (op == WRITE && x[4].kind != CVM_FELT))
            return CVM_HINT;
        domain = !FITS_WORD(x[2].as.f) || x[2].as.f.limb[0];
        if (domain && !c->testing) return CVM_HINT;
    } else if (op == EMIT && x[1].as.f.limb[0] < cost) {
        TRY(span(v,x+2,&args));
        TRY(span(v,x+4,&args));
    } else if (op == LIBRARY) {
        if (x[2].kind != CVM_FELT || x[3].kind != CVM_FELT) return CVM_HINT;
        TRY(span(v,x+4,&args));
    }
    response[0] = num(x[1].as.f.limb[0]-cost);
    response[1] = num(0);
    n = 2;
    if (x[1].as.f.limb[0] < cost) {
        /* No storage effect. The testing runner uses "Syscall out of gas". */
        TRY(failure(c,v,x[1].as.f.limb[0],response,c->testing ?
                    "0x53797363616c6c206f7574206f6620676173" : "0x4f7574206f6620676173"));
        n = 4;
    } else if (domain) {
        /* Unsupported address domain, after charging the syscall. */
        TRY(failure(c,v,x[1].as.f.limb[0]-cost,response,
                    "0x556e737570706f72746564206164647265737320646f6d61696e"));
        n = 4;
    } else if (op == LIBRARY) {
        /* Testing profile has an empty registry: CLASS_HASH_NOT_DECLARED. */
        TRY(failure(c,v,x[1].as.f.limb[0]-cost,response,
                    "0x434c4153535f484153485f4e4f545f4445434c41524544"));
        n = 4;
    } else if (op == INFO) {
        TRY(info(c,v,response+2));
        ++n;
    } else if (op == EMIT) {
        if (f->event_count == f->event_capacity) return CVM_LIMIT;
        e = &f->events[f->event_count];
        TRY(span(v,x+2,&e->keys));
        TRY(span(v,x+4,&e->data));
        ++f->event_count;
    } else {
        if (op == READ) {
            response[2].kind = CVM_FELT;
            TRY(lookup(f,&x[3].as.f,&response[2].as.f,c->testing));
            ++n;
        } else {
            if (f->write_count == f->write_capacity) return CVM_LIMIT;
            /* A write must also be covered by the supplied prestate.
             * Its previous value does not form part of the response. */
            TRY(lookup(f,&x[3].as.f,&response[2].as.f,c->testing));
            f->writes[f->write_count].key = x[3].as.f;
            f->writes[f->write_count++].value = x[4].as.f;
        }
    }
    for (i = 0; i < n; ++i, ++a.off)
        TRY(cvm_write(v,a,response[i]));
    c->system = a;
    ++f->calls;
    return CVM_OK;
}

/* A fresh frame must not take terminal words, witnesses or ready-made
 * syscall responses from its caller. Check the entire initial ABI before
 * letting a hint observe the state. */
static CvmError entry(const Cvm *v, const CvmFrame *f, CvmWord *gas)
{
    const CvmValue *stack;
    CvmValue cost;
    CvmAddr at;
    CvmSpan args;
    size_t i, n, base, arena;
    arena = 0;
    n = f->builtin_count;
    if (f->initial.pc.seg || f->initial.pc.off >= v->program->count ||
        f->initial.fp != n+6 || f->initial.ap != n+6 ||
        cvm_size(v,1) != n+6 ||
        (size_t)f->system.seg != n+3 || f->system.off ||
        (size_t)f->stop.seg != n+6 || f->stop.off) return CVM_HINT;
    at.seg = 0;
    at.off = v->program->count;
    cost = cvm_read(v,at);
    if (cvm_size(v,0) != at.off+1 || cost.kind != CVM_PTR ||
        (size_t)cost.as.p.seg != n+2 || cost.as.p.off) return CVM_HINT;
    stack = v->segments[1].data;
    for (i = 0; i < n; ++i) {
        base = v->segments[i+2].builtin == CVM_ARENA ? 3 : 0;
        if (base) ++arena;
        if (!v->segments[i+2].builtin || v->segments[i+2].used != base ||
            stack[i].kind != CVM_PTR || (size_t)stack[i].as.p.seg != i+2 ||
            stack[i].as.p.off != base) return CVM_BUILTIN;
    }
    if (f->next_segment != n+7+arena) return CVM_HINT;
    for (i = n+2; i < v->count; ++i) {
        if (v->segments[i].builtin || (v->segments[i].arena_info && i != n+7) ||
            (i != n+2 && i != n+4 && v->segments[i].used)) return CVM_HINT;
    }
    stack += n;
    if (stack[0].kind != CVM_FELT || !FITS_WORD(stack[0].as.f) ||
        stack[1].kind != CVM_PTR || !SAME(stack[1].as.p,f->system) ||
        stack[4].kind != CVM_PTR || (size_t)stack[4].as.p.seg != n+5 ||
        stack[4].as.p.off || stack[5].kind != CVM_PTR ||
        !SAME(stack[5].as.p,f->stop)) return CVM_HINT;
    TRY(span(v,stack+2,&args));
    if ((size_t)args.begin.seg != n+4 || args.begin.off ||
        args.end.off != v->segments[n+4].used) return CVM_HINT;
    *gas = stack[0].as.f.limb[0];
    return CVM_OK;
}

static CvmError execute(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                        CvmRegs *trace, size_t *done, int fast,
                        int testing, int *panicked, CvmDispatch *d)
{
    Context c;
    CvmAddr a, end;
    CvmValue x[5];
    size_t i, calldata, costs;
    CvmWord gas;
    if (v->assigned_only || f->builtin_count > v->count-2 ||
        f->next_segment < 2+f->builtin_count || f->next_segment > v->count ||
        f->system.seg < 2 || (size_t)f->system.seg >= f->next_segment ||
        (f->state_count && !f->state) || (f->event_capacity && !f->events) ||
        (f->write_capacity && !f->writes) || (f->seed_count && !f->seeds))
        return CVM_HINT;
    c.host.next_segment = f->next_segment;
    c.host.syscall = syscall;
    c.host.context = &c;
    c.system = f->system;
    c.f = f;
    c.testing = testing;
    cvm_reset(v);
    for (i = 0; i < f->seed_count; ++i)
        TRY(cvm_write(v,f->seeds[i].at,f->seeds[i].value));
    TRY(entry(v,f,&gas));
    calldata = v->segments[f->builtin_count+4].used;
    costs = v->segments[f->builtin_count+2].used;
    cvm_start(v,f->initial);
    if (d) {
        d->host.next_segment = f->next_segment;
        d->system = f->system;
    }
    TRY(cvm_run_hinted(v,h,d ? &d->host : &c.host,budget,&f->stop,trace,done,fast));
    if (d) {
        if (d->system.seg != c.system.seg) return CVM_HINT;
        c.system = d->system;
    }
    if (!SAME(v->r.pc,f->stop)) return CVM_LIMIT;
    if (!*done || v->r.fp || v->r.ap != cvm_size(v,1) ||
        c.system.off != cvm_size(v,c.system.seg) ||
        cvm_size(v,f->stop.seg) || cvm_size(v,f->stop.seg-1) ||
        cvm_size(v,0) != v->program->count+1 ||
        v->segments[f->builtin_count+4].used != calldata ||
        v->segments[f->builtin_count+2].used != costs) return CVM_HINT;
    if (v->r.ap < 5+f->builtin_count) return CVM_MISSING;
    a.seg = 1;
    a.off = v->r.ap-5-f->builtin_count;
    for (i = 0; i < f->builtin_count; ++i, ++a.off) {
        TRY(cvm_validate(v,(long)i+2,&end));
        x[0] = cvm_read(v,a);
        if (x[0].kind != CVM_PTR || !SAME(x[0].as.p,end)) return CVM_BUILTIN;
    }
    for (i = 0; i < 5; ++i, ++a.off) x[i] = cvm_read(v,a);
    if (x[2].kind != CVM_FELT || !FITS_WORD(x[2].as.f) ||
        x[2].as.f.limb[0] > 1 || (!panicked && x[2].as.f.limb[0]) ||
        x[0].kind != CVM_FELT || !FITS_WORD(x[0].as.f) ||
        (!panicked && x[0].as.f.limb[0] > gas) ||
        x[1].kind != CVM_PTR || !SAME(x[1].as.p,c.system)) return CVM_HINT;
    TRY(span(v,x+3,&f->result));
    if (panicked) *panicked = (int)x[2].as.f.limb[0];
    f->gas_left = x[0].as.f.limb[0];
    return CVM_OK;
}

CvmError cvm_frame_dispatch(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                       CvmRegs *trace, size_t *done, int fast,
                       int testing, int *panicked, CvmDispatch *d)
{
    CvmError err;
    *done = 0;
    f->write_count = f->event_count = f->calls = 0;
    if (panicked) *panicked = 0;
    err = execute(v,f,h,budget,trace,done,fast,testing,panicked,d);
    if (panicked && *panicked) f->write_count = f->event_count = 0;
    if (err) {
        f->write_count = f->event_count = f->calls = 0;
        f->gas_left = 0;
        memset(&f->result,0,sizeof f->result);
    }
    return err;
}

CvmError cvm_frame_run(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                       CvmRegs *trace, size_t *done, int fast,
                       int testing, int *panicked)
{
    return cvm_frame_dispatch(v,f,h,budget,trace,done,fast,testing,panicked,NULL);
}

CvmError cvm_frame(Cvm *v, CvmFrame *f, const CvmHints *h, size_t budget,
                   CvmRegs *trace, size_t *done, int fast)
{
    return cvm_frame_run(v,f,h,budget,trace,done,fast,0,NULL);
}
