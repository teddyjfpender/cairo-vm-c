/* Bounded host for serial contract calls over one local state. */
#include "routes.h"
#include "route_journal.h"
#include "../../src/internal.h"
#include <stdlib.h>
#include <string.h>

#define MAX_SLOTS 8192
#define MAX_WRITES 512
#define MAX_EVENTS 64
#define MAX_VALUES 128
#define MAX_MACHINES 32
#define MAX_OUTPUT 2048
#define MAX_SEGMENTS 64
#define MAX_DEPTH 12
#define MAX_CALLS 128
#define HOT_ENTRIES 256
#define MAX_STEPS 200000

typedef struct {
    const RouteContract *contract;
    const RouteEntry *entry;
} Resolved;

typedef struct {
    const CvmProgram *code;
    const RouteEntry *entry;
    Cvm *v;
    int active;
} Instance;

struct RouteVM {
    const RouteContract *contracts;
    const RouteTx *tx;
    size_t count;
    const CvmPedersenTable *table;
    CvmCache *cache;
    CvmWord gas;
    const CvmCurveTable *curve;
    CvmBases *bases;
    Bucket data[MAX_SLOTS], original[MAX_SLOTS];
    size_t changed, changes[MAX_SLOTS];
    Resolved hot[HOT_ENTRIES];
    RouteSlot writes[MAX_WRITES];
    Undo undo[MAX_WRITES];
    RouteEvent events[MAX_EVENTS];
    RouteReturn results[MAX_CALLS];
    Felt output[MAX_OUTPUT];
    size_t consumed;
    Felt panic[MAX_VALUES];
    size_t panic_count;
    CvmWord panic_gas;
    int panicked;
    RouteReceipt log;
    RouteMessages *messages; /* Non-NULL only inside route_execute_effects. */
    Instance machines[MAX_MACHINES];
#ifdef CVM_CAPTURE
    int (*observe)(const Cvm *, const RouteContract *, const RouteEntry *, size_t, size_t);
#endif
};

#ifdef CVM_CAPTURE
/* Untimed build only. Inspect the untraced engine before a successful
 * nested call releases its VM. A failed observation aborts the transaction. */
void route_observe(RouteVM *r, int (*observer)(const Cvm *, const RouteContract *,
                                             const RouteEntry *, size_t, size_t))
{
    r->observe = observer;
}
#endif

typedef struct {
    RouteVM *vm;
    CvmHost host;
    const RouteCall *call;
    CvmAddr system;
    size_t depth;
} Frame;

typedef struct { Felt values[MAX_VALUES]; size_t count; CvmWord gas; } Result;

static int equal(const Felt *a, const Felt *b)
{
    return !memcmp(a->limb,b->limb,sizeof a->limb);
}

static CvmError locate(const RouteVM *r, const Felt *address, const Felt *key,
                       size_t *index)
{
    size_t i, j;
    const Bucket *b;
    j = (key->limb[0] ^ (address->limb[0]*2654435761UL)) % MAX_SLOTS;
    for (i = 0; i < MAX_SLOTS; ++i, j = (j+1) % MAX_SLOTS) {
        b = r->data+j;
        if (!b->used || (equal(&b->slot.address,address) && equal(&b->slot.key,key))) {
            *index = j;
            return CVM_OK;
        }
    }
    return CVM_LIMIT;
}

CvmError route_read(const RouteVM *r, RouteSlot *slot)
{
    size_t i;
    if (!r || !slot) return CVM_OPERAND;
    TRY(locate(r,&slot->address,&slot->key,&i));
    slot->value = r->data[i].slot.value;
    return CVM_OK;
}

static CvmError store(RouteVM *r, const RouteSlot *slot)
{
    size_t i, n;
    Bucket *b;
    n = r->log.written;
    if (n == MAX_WRITES) return CVM_LIMIT;
    TRY(locate(r,&slot->address,&slot->key,&i));
    b = r->data+i;
    /* Linear probing never changes the key of an occupied slot. Saving
     * its prior value and presence suffices even on repeated writes.
     * A newly occupied slot always starts with value zero. */
    if (!b->dirty) {
        b->dirty = 1;
        r->changes[r->changed++] = i;
    }
    if (!b->used) {
        b->slot.address = slot->address;
        b->slot.key = slot->key;
    }
    journal_store(r->data,r->undo,&r->log.written,i,&slot->value);
    r->writes[n] = *slot;
    return CVM_OK;
}

RouteVM *route_new(const RouteContract *contracts, size_t count,
                   const RouteSlot *slots, size_t length,
                   const CvmPedersenTable *table, CvmCache *cache)
{
    RouteVM *r;
    size_t i, j;
    if (!contracts || !count || (length && !slots) || length >= MAX_SLOTS)
        return NULL;
    r = calloc(1,sizeof *r);
    if (!r) return NULL;
    r->contracts = contracts;
    r->count = count;
    r->table = table;
    r->cache = cache;
    r->gas = 1110000000UL;
    for (i = 0; i < length; ++i) {
        if (!felt_valid(&slots[i].address) || !felt_valid(&slots[i].key) ||
            !felt_valid(&slots[i].value) ||
            locate(r,&slots[i].address,&slots[i].key,&j) || r->data[j].used) {
            free(r);
            return NULL;
        }
        r->data[j].slot = slots[i];
        r->data[j].used = 1;
    }
    memcpy(r->original,r->data,sizeof r->data);
    return r;
}

void route_context(RouteVM *r, const RouteTx *tx)
{
    r->tx = tx;
}

const Felt *route_failure(const RouteVM *r, size_t *count)
{
    if (!count) return NULL;
    *count = r ? r->panic_count : 0;
    return *count ? r->panic : NULL;
}

void route_rewind(RouteVM *r)
{
    size_t i;
    /* Each bucket enters the block journal at most once, even if an
     * inner call rolls back and a colliding key later reuses its slot. */
    while (r->changed) {
        i = r->changes[--r->changed];
        r->data[i] = r->original[i];
    }
}

void route_gas(RouteVM *r, CvmWord gas)
{
    r->gas = gas ? gas : 1110000000UL;
}

void route_gas_exact(RouteVM *r, CvmWord gas)
{
    r->gas = gas;
}

int route_panic_gas(const RouteVM *r, CvmWord *gas)
{
    if (!r || !gas || !r->panicked) return 0;
    *gas = r->panic_gas;
    return 1;
}

void route_curve(RouteVM *r, const CvmCurveTable *curve, CvmBases *bases)
{
    size_t i;
    r->curve = curve;
    r->bases = bases;
    for (i = 0; i < MAX_MACHINES; ++i)
        if (r->machines[i].v) cvm_use_curve(r->machines[i].v,curve,bases);
}

void route_free(RouteVM *r)
{
    size_t i;
    if (!r) return;
    for (i = 0; i < MAX_MACHINES; ++i) cvm_free(r->machines[i].v);
    free(r);
}

static Instance *acquire(RouteVM *r, const RouteContract *contract,
                         const RouteEntry *entry)
{
    Instance *m;
    size_t i, caps[MAX_SEGMENTS];
    for (i = 0; i < MAX_MACHINES; ++i) {
        m = r->machines+i;
        if (!m->v) break;
        if (!m->active && m->code == contract->code &&
            m->entry->count == entry->count &&
            !memcmp(m->entry->builtins,entry->builtins,
                    entry->count*sizeof *entry->builtins)) {
            cvm_reset(m->v);
            return m;
        }
    }
    if (i == MAX_MACHINES) return NULL;
    caps[0] = contract->length+1;
    caps[1] = 65536;
    for (i = 2; i < MAX_SEGMENTS; ++i) caps[i] = 2048;
    for (i = 0; i < entry->count; ++i) caps[i+2] = 32768;
    m->v = cvm_new(contract->code,caps,MAX_SEGMENTS,0);
    if (!m->v) return NULL;
    m->entry = entry;
    m->code = contract->code;
    cvm_require_v4(m->v,1);
    cvm_use_table(m->v,r->table);
    cvm_use_cache(m->v,r->cache);
    cvm_use_curve(m->v,r->curve,r->bases);
    for (i = 0; i < entry->count; ++i)
        if (cvm_bind(m->v,(long)i+2,entry->builtins[i])) {
            cvm_free(m->v);
            m->v = NULL;
            return NULL;
        }
    return m;
}

static CvmValue number(CvmWord x)
{
    CvmValue v = { CVM_FELT, {{{0,0,0,0}}} };
    v.as.f.limb[0] = x;
    return v;
}

static CvmValue field(Felt x)
{
    CvmValue v;
    v.kind = CVM_FELT;
    v.as.f = x;
    return v;
}

static CvmValue pointer(size_t seg, size_t offset)
{
    CvmValue v = { CVM_PTR, {{{0,0,0,0}}} };
    v.as.p.seg = (long)seg;
    v.as.p.off = offset;
    return v;
}

static CvmAddr address(size_t seg, size_t offset)
{
    CvmAddr a;
    a.seg = (long)seg;
    a.off = offset;
    return a;
}

static int same(CvmAddr a, CvmAddr b)
{
    return a.seg == b.seg && a.off == b.off;
}

static int word(CvmValue x)
{
    return x.kind == CVM_FELT && !x.as.f.limb[1] &&
           !x.as.f.limb[2] && !x.as.f.limb[3];
}

static CvmError span(Cvm *v, CvmValue first, CvmValue last,
                     Felt *out, size_t limit, size_t *count)
{
    CvmAddr start, end;
    CvmValue x;
    if (first.kind != CVM_PTR || last.kind != CVM_PTR) return CVM_HINT;
    start = first.as.p;
    end = last.as.p;
    if ((size_t)start.seg >= MAX_SEGMENTS || start.seg != end.seg ||
        start.off > end.off || end.off > cvm_size(v,end.seg)) return CVM_ADDRESS;
    if (end.off-start.off > limit) return CVM_LIMIT;
    *count = end.off-start.off;
    if (start.seg) {
        const CvmValue *data;
        data = v->segments[start.seg].data;
        for (; start.off < end.off; ++start.off) {
            if (data[start.off].kind != CVM_FELT) return CVM_HINT;
            *out++ = data[start.off].as.f;
        }
        return CVM_OK;
    }
    /* Program spans may cross the immutable image boundary. */
    while (start.off < end.off) {
        x = cvm_read(v,start);
        if (x.kind != CVM_FELT) return CVM_HINT;
        *out++ = x.as.f;
        ++start.off;
    }
    return CVM_OK;
}

static CvmError invoke(RouteVM *, const RouteCall *, size_t, CvmWord, Result *);
static Resolved *resolve(RouteVM *, const RouteCall *);
static CvmError out_of_gas(Frame *, Cvm *, CvmWord, CvmValue *);

/* The compiler has already paid the syscall base. Success and panic
 * both return the child's checked counter, including any entry refund. */
static CvmError sierra_child(Frame *f, const RouteCall *child, int stage, CvmWord gas,
                            Result *result, CvmValue *failed)
{
    static const Felt marker = {{0x545f4641494c4544UL,0x4e545259504f494eUL,0x45,0}};
    static const Felt exhausted = {{0x74206f6620676173UL,0x4f75UL,0,0}};
    CvmError error;
    RouteVM *r;
    Mark m;
    r = f->vm;
    if (stage == 1) {
        /* The handler ran but pre-execution failed. Unknown targets
         * are outside this bounded profile, even at insufficient gas. */
        if (!resolve(r,child)) return CVM_MISSING;
        result->values[0] = exhausted;
        result->count = 1;
        result->gas = gas;
    } else {
        m = checkpoint(r->log.written,r->log.emitted,r->log.returned,
                       r->consumed,r->messages->count);
        error = invoke(r,child,f->depth+1,gas,result);
        if (!catch_child(error == CVM_ASSERT,&r->panicked,&r->panic_count,m,
                         r->data,r->undo,&r->log.written,&r->log.emitted,&r->log.returned,
                         &r->consumed,&r->messages->count)) return error;
    }
    if (result->count >= MAX_VALUES) return CVM_LIMIT;
    result->values[result->count++] = marker;
    *failed = number(1);
    return CVM_OK;
}

static CvmError call_contract(Frame *f, Cvm *v, const CvmValue *x, CvmValue *out)
{
    Felt args[MAX_VALUES];
    RouteCall child;
    Result result;
    size_t i, seg;
    if (x[2].kind != CVM_FELT || x[3].kind != CVM_FELT) return CVM_HINT;
    child.caller = f->call->address;
    child.address = x[2].as.f;
    child.selector = x[3].as.f;
    child.args = args;
    TRY(span(v,x[4],x[5],args,MAX_VALUES,&child.count));
    if (f->vm->messages) {
        CvmWord gas = 0;
        int stage;
        if (child.address.limb[3] >> 59) return CVM_ADDRESS;
        stage = route_budget(x[1].as.f.limb[0],&gas);
        if (!stage) return out_of_gas(f,v,gas,out);
        TRY(sierra_child(f,&child,stage,gas,&result,out+1));
    } else {
        TRY(invoke(f->vm,&child,f->depth+1,x[1].as.f.limb[0],&result));
    }
    seg = f->host.next_segment++;
    if (seg >= MAX_SEGMENTS || cvm_size(v,(long)seg)) return CVM_LIMIT;
    for (i = 0; i < result.count; ++i)
        TRY(cvm_write(v,address(seg,i),field(result.values[i])));
    out[0] = number(result.gas);
    out[2] = pointer(seg,0);
    out[3] = pointer(seg,result.count);
    return CVM_OK;
}

static CvmError out_of_gas(Frame *f, Cvm *v, CvmWord gas, CvmValue *out)
{
    static const Felt message = {{0x74206f6620676173UL, 0x4f75UL, 0, 0}};
    size_t seg;
    seg = f->host.next_segment++;
    if (seg >= v->count) return CVM_LIMIT;
    TRY(cvm_write(v,address(seg,0),field(message)));
    out[0] = number(gas);
    out[1] = number(1);
    out[2] = pointer(seg,0);
    out[3] = pointer(seg,1);
    return CVM_OK;
}

static CvmError info(Frame *f, Cvm *v, CvmValue *out)
{
    size_t seg, i;
    const RouteTx *tx;
    Felt version;
    tx = f->vm->tx;
    seg = f->host.next_segment;
    if (seg > MAX_SEGMENTS-3) return CVM_LIMIT;
    TRY(cvm_write(v,address(seg+2,0),pointer(seg,0)));
    TRY(cvm_write(v,address(seg+2,1),pointer(seg+1,0)));
    TRY(cvm_write(v,address(seg+2,2),field(f->call->caller)));
    TRY(cvm_write(v,address(seg+2,3),field(f->call->address)));
    TRY(cvm_write(v,address(seg+2,4),field(f->call->selector)));
    f->host.next_segment += 3;
    if (tx) {
        if (seg+3 >= MAX_SEGMENTS || tx->count > MAX_VALUES ||
            (tx->count && !tx->signature)) return CVM_LIMIT;
        version = equal(&tx->sender,&f->call->address) ? tx->sender_version : tx->version;
        TRY(cvm_write(v,address(seg+1,0),field(version)));
        TRY(cvm_write(v,address(seg+1,1),field(tx->sender)));
        TRY(cvm_write(v,address(seg+1,2),number(0)));
        TRY(cvm_write(v,address(seg+1,3),pointer(seg+3,0)));
        TRY(cvm_write(v,address(seg+1,4),pointer(seg+3,tx->count)));
        TRY(cvm_write(v,address(seg+1,5),field(tx->hash)));
        TRY(cvm_write(v,address(seg+1,6),field(tx->chain_id)));
        TRY(cvm_write(v,address(seg+1,7),field(tx->nonce)));
        for (i = 0; i < tx->count; ++i)
            TRY(cvm_write(v,address(seg+3,i),field(tx->signature[i])));
        ++f->host.next_segment;
    }
    out[2] = pointer(seg+2,0);
    return CVM_OK;
}

static CvmError emit(Frame *f, Cvm *v, const CvmValue *x)
{
    RouteEvent *event;
    size_t count, i = 0;
    if (!reserve_item(&f->vm->log.emitted,MAX_EVENTS,&i)) return CVM_LIMIT;
    event = &f->vm->events[i];
    event->address = f->call->address;
    TRY(span(v,x[2],x[3],event->cells,ROUTE_EVENT_CELLS,&event->keys));
    TRY(span(v,x[4],x[5],event->cells+event->keys,
             ROUTE_EVENT_CELLS-event->keys,&count));
    event->total = event->keys+count;
    return CVM_OK;
}

static CvmError send_l1(Frame *f, Cvm *v, const CvmValue *x, CvmValue *out,
                        size_t *count)
{
    RouteMessages *log;
    RouteMessage *item;
    Felt payload[ROUTE_EVENT_CELLS];
    CvmWord gas, debit;
    size_t n, i = 0;
    log = f->vm->messages;
    if (x[2].kind != CVM_FELT) return CVM_HINT;
    TRY(span(v,x[3],x[4],payload,ROUTE_EVENT_CELLS,&n));
    gas = x[1].as.f.limb[0];
    debit = message_debit(n);
    if (gas < debit) {
        *count = 4;
        return out_of_gas(f,v,gas,out);
    }
    /* L2 to Ethereum. The L3 destination rule is different. */
    if (x[2].as.f.limb[3] || x[2].as.f.limb[2] >> 32) return CVM_ADDRESS;
    if (!reserve_item(&log->count,log->capacity,&i)) return CVM_LIMIT;
    item = &log->data[i];
    item->from = f->call->address;
    item->to = x[2].as.f;
    item->count = n;
    memcpy(item->payload,payload,n*sizeof *payload);
    out[0] = number(gas-debit);
    return CVM_OK;
}

static CvmError syscall(void *ctx, Cvm *v, CvmAddr a)
{
    Frame *f;
    const CvmValue *x;
    Segment *system;
    CvmValue out[4], partial[6];
    RouteSlot slot;
    size_t i, n, count;
    CvmWord low, high, cost;
    enum { INFO, READ, WRITE, EVENT, CALL, SEND } op;

    f = ctx;
    /* The request is in the non-program system segment. Nested calls
     * always use a different machine, so this borrow remains valid
     * until the response is written. */
    if (!same(f->system,a) || a.seg < 1 || (size_t)a.seg >= v->count)
        return CVM_HINT;
    system = v->segments+a.seg;
    if (a.off >= system->used) return CVM_HINT;
    x = system->data+a.off;
    if (x[0].kind != CVM_FELT || x[0].as.f.limb[2] || x[0].as.f.limb[3])
        return CVM_HINT;
    low = x[0].as.f.limb[0];
    high = x[0].as.f.limb[1];
    if (low == 0x74696f6e496e666fUL && high == 0x4765744578656375UL)
        op = INFO;
    else if (low == 0x7261676552656164UL && high == 0x53746fUL) op = READ;
    else if (low == 0x6167655772697465UL && high == 0x53746f72UL) op = WRITE;
    else if (low == 0x6d69744576656e74UL && high == 0x45UL) op = EVENT;
    else if (low == 0x436f6e7472616374UL && high == 0x43616c6cUL) op = CALL;
    else if (low == 0x73616765546f4c31UL && high == 0x53656e644d6573UL &&
             f->vm->messages) op = SEND;
    else return CVM_HINT;
    n = op == INFO ? 2 : op == READ ? 4 : (op == WRITE || op == SEND) ? 5 : 6;
    /* A malformed/truncated packet follows normal missing-cell
     * diagnostics, including errors from earlier operands. */
    if (system->used-a.off < n) {
        memset(partial,0,sizeof partial);
        memcpy(partial,x,(system->used-a.off)*sizeof *x);
        x = partial;
    }
    cost = op == INFO ? 1240 : op == READ ? 14070 : op == WRITE ? 49970 : 0;
    if (!word(x[1])) return CVM_HINT;
    a.off += n;
    if (x[1].as.f.limb[0] < cost) {
        /* Blockifier answers with unchanged gas, a failure flag and the
         * single word 'Out of gas' in a new segment. The request has no
         * other effect. The contract decides what to do with it. */
        if ((op == READ || op == WRITE) &&
            (!word(x[2]) || x[2].as.f.limb[0] || x[3].kind != CVM_FELT ||
             (op == WRITE && x[4].kind != CVM_FELT))) return CVM_HINT;
        TRY(out_of_gas(f,v,x[1].as.f.limb[0],out));
        count = 4;
        goto respond;
    }
    out[0] = number(x[1].as.f.limb[0]-cost);
    out[1] = number(0);
    count = 2;
    if (op == INFO) {
        TRY(info(f,v,out));
        count = 3;
    } else if (op == CALL) {
        TRY(call_contract(f,v,x,out));
        count = 4;
    } else if (op == EVENT) {
        TRY(emit(f,v,x));
    } else if (op == SEND) {
        TRY(send_l1(f,v,x,out,&count));
    } else {
        if (!word(x[2]) || x[2].as.f.limb[0] || x[3].kind != CVM_FELT)
            return CVM_HINT;
        slot.address = f->call->address;
        slot.key = x[3].as.f;
        if (op == READ) {
            TRY(route_read(f->vm,&slot));
            out[2] = field(slot.value);
            count = 3;
        } else {
            if (x[4].kind != CVM_FELT) return CVM_HINT;
            slot.value = x[4].as.f;
            TRY(store(f->vm,&slot));
        }
    }
respond:
    /* Host-generated responses are canonical: gas, zero, a pointer,
     * or a storage value previously checked on insertion. Append only
     * into a fresh plain suffix. For existing cells or limits retain
     * ordinary checked writes and their precise diagnostics. */
    if (system->used == a.off && count <= system->cap-system->used &&
        !system->builtin && !v->assigned_only) {
        memcpy(system->data+a.off,out,count*sizeof *out);
        a.off += count;
        system->used = a.off;
    } else {
        for (i = 0; i < count; ++i, ++a.off) TRY(cvm_write(v,a,out[i]));
    }
    f->system = a;
    ++f->vm->log.syscalls;
    return CVM_OK;
}

static CvmError run(Frame *f, Cvm *v, const RouteContract *contract,
                    const RouteEntry *entry, CvmWord gas, Result *out)
{
    static const CvmWord prices[] = {4050,583,4085,491,230,604};
    CvmRegs regs;
    CvmAddr p, stop;
    CvmValue x;
    CvmWord panicked;
    size_t n, i, steps, ap;
    CvmError error;
    RouteReturn *item;
    Segment *stack, *costs, *input;

    n = entry->count;
    f->system = address(3+n,0);
    f->host.next_segment = 7+n;
    f->host.syscall = syscall;
    f->host.context = f;
    stop = address(6+n,0);
    TRY(cvm_write(v,address(0,contract->length),pointer(2+n,0)));
    /* acquire() supplies a fresh or reset machine. Seed the three plain
     * segments in bulk before dispatch. Validate external calldata in
     * full before publishing any cells. */
    stack = v->segments+1;
    costs = v->segments+2+n;
    input = v->segments+4+n;
    if (stack->used || costs->used || input->used || stack->builtin ||
        costs->builtin || input->builtin || v->assigned_only) return CVM_HINT;
    if (stack->cap < n+6 || costs->cap < 6 || input->cap < f->call->count)
        return CVM_LIMIT;
    for (i = 0; i < f->call->count; ++i)
        if (!felt_valid(&f->call->args[i])) return CVM_OPERAND;
    for (i = 0; i < 6; ++i) costs->data[i] = number(prices[i]);
    for (i = 0; i < n; ++i) stack->data[i] = pointer(2+i,0);
    stack->data[n] = number(gas);
    stack->data[n+1] = pointer(3+n,0);
    stack->data[n+2] = pointer(4+n,0);
    stack->data[n+3] = pointer(4+n,f->call->count);
    stack->data[n+4] = pointer(5+n,0);
    stack->data[n+5] = pointer(6+n,0);
    for (i = 0; i < f->call->count; ++i)
        input->data[i] = field(f->call->args[i]);
    costs->used = 6;
    stack->used = n+6;
    input->used = f->call->count;
    regs.pc = address(0,entry->pc);
    regs.ap = regs.fp = n+6;
    cvm_start(v,regs);
    steps = 0;
    error = cvm_run_hinted(v,contract->hints,&f->host,65536,&stop,NULL,&steps,1);
    if (steps > MAX_STEPS-f->vm->log.steps) return CVM_LIMIT;
    f->vm->log.steps += steps;
    if (error) return error;
    regs = cvm_regs(v);
    if (!same(regs.pc,stop)) return CVM_LIMIT;
    ap = regs.ap;
    if (!steps || regs.fp || ap < n+5 || ap != cvm_size(v,1) ||
        cvm_size(v,0) != contract->length+1 || cvm_size(v,(long)n+2) != 6 ||
        cvm_size(v,(long)n+3) != f->system.off ||
        cvm_size(v,(long)n+4) != f->call->count ||
        cvm_size(v,(long)n+5) || cvm_size(v,stop.seg)) return CVM_ADDRESS;
    for (i = 0; i < n; ++i) {
        TRY(cvm_validate(v,(long)i+2,&p));
        x = cvm_read(v,address(1,ap-5-n+i));
        if (x.kind != CVM_PTR || !same(x.as.p,p)) return CVM_BUILTIN;
    }
    x = cvm_read(v,address(1,ap-3));
    if (!word(x) || x.as.f.limb[0] > 1) return CVM_HINT;
    panicked = x.as.f.limb[0];
    x = cvm_read(v,address(1,ap-5));
    /* Both branches can refund part of the entry precharge. Bound the
     * counter by the gross amount without wrapping at ULONG_MAX. */
    if (!word(x) || !valid_counter(gas,x.as.f.limb[0])) return CVM_HINT;
    out->gas = x.as.f.limb[0];
    x = cvm_read(v,address(1,ap-4));
    if (x.kind != CVM_PTR || !same(x.as.p,f->system)) return CVM_HINT;
    TRY(span(v,cvm_read(v,address(1,ap-2)),cvm_read(v,address(1,ap-1)),
             out->values,MAX_VALUES,&out->count));
    if (panicked) {
        f->vm->panicked = 1;
        f->vm->panic_gas = out->gas;
        f->vm->panic_count = out->count;
        memcpy(f->vm->panic,out->values,out->count*sizeof *out->values);
        return CVM_ASSERT;
    }
#ifdef CVM_CAPTURE
    if (f->vm->observe &&
        !f->vm->observe(v,contract,entry,steps,f->host.next_segment)) return CVM_HINT;
#endif
    if (out->count > MAX_OUTPUT - f->vm->consumed) return CVM_LIMIT;
    i = 0;
    if (!reserve_item(&f->vm->log.returned,MAX_CALLS,&i)) return CVM_LIMIT;
    item = &f->vm->results[i];
    item->caller = f->call->caller;
    item->address = f->call->address;
    item->selector = f->call->selector;
    item->gas = out->gas;
    item->steps = steps;
    item->count = out->count;
    item->data = f->vm->output + f->vm->consumed;
    memcpy(f->vm->output+f->vm->consumed,out->values,out->count*sizeof *out->values);
    f->vm->consumed += out->count;
    return CVM_OK;
}

/* Cache identities only, never results or transaction state. Deployed
 * descriptors remain immutable while borrowed. The low words select
 * a candidate, both complete felts must agree before using it. */
static Resolved *resolve(RouteVM *r, const RouteCall *call)
{
    const RouteContract *contract;
    Resolved *hit;
    size_t i, hash;
    hash = (call->address.limb[0]*2654435761UL ^ call->selector.limb[0]) % HOT_ENTRIES;
    hit = r->hot+hash;
    if (hit->contract && equal(&hit->contract->address,&call->address) &&
        equal(&hit->entry->selector,&call->selector))
        return hit;
    for (i = 0; i < r->count; ++i)
        if (equal(&call->address,&r->contracts[i].address)) break;
    if (i == r->count) return NULL;
    contract = &r->contracts[i];
    if (!contract->entries || !contract->hints) return NULL;
    for (i = 0; i < contract->count; ++i)
        if (equal(&call->selector,&contract->entries[i].selector)) break;
    if (i == contract->count) return NULL;
    hit->contract = contract;
    hit->entry = &contract->entries[i];
    return hit;
}

static CvmError invoke(RouteVM *r, const RouteCall *call, size_t depth,
                       CvmWord gas, Result *result)
{
    const RouteContract *contract;
    const RouteEntry *entry;
    Instance *m;
    Frame f;
    const Resolved *found;
    CvmError error;

    if (depth >= MAX_DEPTH || r->log.calls >= MAX_CALLS || call->count > MAX_VALUES)
        return CVM_LIMIT;
    if ((call->count && !call->args) || !felt_valid(&call->caller))
        return CVM_OPERAND;
    found = resolve(r,call);
    if (!found) return CVM_MISSING;
    contract = found->contract;
    entry = found->entry;
    if (entry->count > ROUTE_BUILTINS || entry->pc >= contract->length)
        return CVM_ADDRESS;
    m = acquire(r,contract,entry);
    if (!m) return CVM_LIMIT;
    f.vm = r;
    f.call = call;
    f.depth = depth;
    if (r->tx && r->tx->points)
        TRY(cvm_hint_points(m->v,r->tx->witnesses,r->tx->points));
    m->active = 1;
    ++r->log.calls;
    error = run(&f,m->v,contract,entry,gas,result);
    m->active = 0;
    if (r->tx && r->tx->points) cvm_hint_points(m->v,NULL,0);
    return error;
}

CvmError route_execute(RouteVM *r, const RouteCall *calls, size_t count,
                       RouteReceipt *receipt)
{
    CvmError error;
    Result result;
    size_t i;
    static const Mark origin = {0,0,0,0,0};
    if (r) r->panicked = r->panic_count = 0;
    if (!receipt) return CVM_OPERAND;
    memset(receipt,0,sizeof *receipt);
    if (!r || (count && !calls)) return CVM_OPERAND;
    memset(&r->log,0,sizeof r->log);
    r->log.events = r->events;
    r->log.writes = r->writes;
    r->log.results = r->results;
    r->consumed = 0;
    error = CVM_OK;
    for (i = 0; i < count; ++i) {
        error = invoke(r,calls+i,0,r->gas,&result);
        if (error) {
            /* Includes writes made by the failing frame, its children,
             * and earlier successful calls in this same transaction. */
            restore_effects(r->data,r->undo,&r->log.written,&r->log.emitted,
                            &r->log.returned,&r->consumed,
                            r->messages ? &r->messages->count : NULL,origin);
            break;
        }
    }
    *receipt = r->log;
    return error;
}

CvmError route_execute_effects(RouteVM *r, const RouteCall *calls, size_t count,
                               RouteReceipt *receipt, RouteMessages *messages)
{
    CvmError error;
    if (messages) messages->count = 0;
    if (!r || !messages || r->gas > ULONG_MAX-10000 ||
        (messages->capacity && !messages->data) ||
        messages->capacity > (size_t)-1/sizeof *messages->data) {
        if (receipt) memset(receipt,0,sizeof *receipt);
        if (r) r->panicked = r->panic_count = 0;
        return CVM_OPERAND;
    }
    r->messages = messages;
    error = route_execute(r,calls,count,receipt);
    r->messages = NULL;
    return error;
}
