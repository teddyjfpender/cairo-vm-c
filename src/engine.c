#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "internal.h"
#include "frame_internal.h"
#include "circuit.h"
#include "dict.h"

struct CvmEngine {
    CvmPedersenTable *pedersen;
    CvmCurveTable *curve;
};

struct CvmClass {
    const CvmEngine *engine;
    CvmProgram *program;
    CvmHints *hints;
    CvmEntry *entries;
    size_t count;
};

struct CvmWorker {
    const CvmClass *image;
    const CvmEntry *entry;
    Cvm *vm;
    CvmCache *cache;
    CvmLimits limits;
    CvmSeed *seeds;
    CvmSlot *writes;
    CvmEvent *events;
    CvmRegs *trace;
    CvmWitness witness;
    CvmSpan result;
    int testing;
    size_t arena;
};

CvmWord cvm_abi_version(void) { return CVM_ABI_VERSION; }

void cvm_engine_destroy(CvmEngine *e)
{
    if (!e) return;
    cvm_pedersen_table_free(e->pedersen);
    cvm_curve_table_free(e->curve);
    free(e);
}

CvmError cvm_engine_create(CvmWord version, CvmWord flags, CvmEngine **out)
{
    CvmEngine *e;
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (version != CVM_ABI_VERSION || (flags & ~CVM_ENGINE_TABLES) ||
        sizeof(size_t) != 8 || sizeof(int) != 4 || sizeof(CvmError) != 4 ||
        sizeof(CvmBuiltin) != 4 || sizeof(CvmHintKind) != 4 ||
        sizeof(CvmExprKind) != 4) return CVM_EXTENSION;
    e = calloc(1,sizeof *e);
    if (!e) return CVM_LIMIT;
    if (flags && (!(e->pedersen = cvm_pedersen_table_new()) ||
                  !(e->curve = cvm_curve_table_new()))) {
        cvm_engine_destroy(e);
        return CVM_LIMIT;
    }
    *out = e;
    return CVM_OK;
}

void cvm_class_destroy(CvmClass *c)
{
    if (!c) return;
    cvm_hints_free(c->hints);
    cvm_program_free(c->program);
    free(c->entries);
    free(c);
}

static int same_felt(const Felt *a, const Felt *b)
{
    return !memcmp(a->limb,b->limb,sizeof a->limb);
}

static CvmError check_entry(const CvmEntry *entries, size_t i, size_t words)
{
    const CvmEntry *e;
    size_t j, k;
    CvmBuiltin b;
    e = entries+i;
    if (!felt_valid(&e->selector) || e->pc >= words || e->kind < CVM_EXTERNAL ||
        e->kind > CVM_L1_HANDLER) return CVM_OPERAND;
    if (e->count > CVM_ENTRY_BUILTINS) return CVM_LIMIT;
    for (j = 0; j < i; ++j)
        if (entries[j].kind == e->kind && same_felt(&entries[j].selector,&e->selector))
            return CVM_IDENTITY;
    for (j = 0; j < e->count; ++j) {
        b = e->builtins[j];
        if (b < CVM_RANGE128 || b > CVM_MUL_MOD || b == CVM_ECDSA)
            return CVM_BUILTIN;
        for (k = 0; k < j; ++k) if (e->builtins[k] == b) return CVM_BUILTIN;
    }
    return CVM_OK;
}

CvmError cvm_class_compile(const CvmEngine *e, const Felt *code, size_t words,
                           const CvmHint *hints, size_t hint_count,
                           const CvmEntry *entries, size_t count, CvmClass **out)
{
    CvmClass *c;
    Felt *image;
    size_t i;
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (!e || !words || !code || !entries || !count || (hint_count && !hints))
        return CVM_OPERAND;
    if (words >= (size_t)-1/sizeof(CvmValue) || count > (size_t)-1/sizeof *entries ||
        hint_count > (size_t)-1/sizeof *hints) return CVM_LIMIT;
    for (i = 0; i < count; ++i) TRY(check_entry(entries,i,words));
    for (i = 0; i < words; ++i) if (!felt_valid(code+i)) return CVM_OPERAND;
    for (i = 0; i < hint_count; ++i)
        if (hints[i].kind == CVM_UNKNOWN || (unsigned)hints[i].kind >= CVM_HINT_COUNT ||
            hints[i].pc >= words || (i && hints[i].pc < hints[i-1].pc)) return CVM_HINT;
    c = calloc(1,sizeof *c);
    if (!c) return CVM_LIMIT;
    c->engine = e;
    c->count = count;
    image = calloc(words+1,sizeof *image);
    if (!image) { cvm_class_destroy(c); return CVM_LIMIT; }
    memcpy(image,code,words*sizeof *image);
    image[words].limb[0] = 0x208b7fff7fff7ffeUL;
    c->program = cvm_program(image,words+1);
    free(image);
    c->entries = malloc(count*sizeof *entries);
    if (!c->program || !c->entries ||
        !(c->hints = cvm_hints(c->program,hints,hint_count))) {
        cvm_class_destroy(c);
        return CVM_LIMIT;
    }
    memcpy(c->entries,entries,count*sizeof *entries);
    *out = c;
    return CVM_OK;
}

void cvm_worker_destroy(CvmWorker *w)
{
    if (!w) return;
    cvm_free(w->vm);
    cvm_cache_free(w->cache);
    free(w->trace);
    free(w->events);
    free(w->writes);
    free(w->seeds);
    free(w);
}

/* Frame segments 2..n+1 are positional. Keep arena metadata after
 * the stop segment so it never displaces another builtin or ABI word. */
static void bind_arena(Cvm *v, size_t index, size_t info)
{
    Segment *s;
    s = v->segments+index;
    s->builtin = CVM_ARENA;
    v->segments[info].arena_info = 1;
    s->data[0].kind = CVM_PTR;
    s->data[0].as.p.seg = (long)info;
    s->data[1].kind = s->data[2].kind = CVM_FELT;
    s->used = 3;
}

static CvmError reserve(CvmWorker *w)
{
    const CvmLimits *l;
    const CvmEngine *e;
    size_t *caps, i, n;
    n = w->entry->count;
    l = &w->limits;
    e = w->image->engine;
    for (i = 0; i < n; ++i) if (w->entry->builtins[i] == CVM_ARENA) w->arena = 1;
    if (l->segments < n+7+w->arena || l->stack < n+6 || l->cells < 7 ||
        l->segments > (size_t)-1/sizeof *caps ||
        l->calldata > (size_t)-1/sizeof *w->seeds-26 ||
        l->writes > (size_t)-1/sizeof *w->writes ||
        l->events > (size_t)-1/sizeof *w->events ||
        l->steps > (size_t)-1/sizeof *w->trace) return CVM_LIMIT;
    caps = malloc(l->segments*sizeof *caps);
    if (!caps) return CVM_LIMIT;
    caps[0] = w->image->program->count+1;
    caps[1] = l->stack;
    for (i = 2; i < l->segments; ++i) caps[i] = l->cells;
    caps[n+4] = l->calldata;
    w->vm = cvm_new(w->image->program,caps,l->segments,7);
    free(caps);
    if (!w->vm) return CVM_LIMIT;
    cvm_require_v4(w->vm,1);
    cvm_use_table(w->vm,e->pedersen);
    cvm_use_curve(w->vm,e->curve,NULL);
    if (l->cache_pairs) {
        if (l->cache_pairs & (l->cache_pairs-1)) return CVM_OPERAND;
        w->cache = cvm_cache_new(l->cache_pairs);
        if (!w->cache) return CVM_LIMIT;
        cvm_use_cache(w->vm,w->cache);
    }
    for (i = 0; i < n; ++i) {
        if (w->entry->builtins[i] == CVM_ARENA) bind_arena(w->vm,i+2,n+7);
        else TRY(cvm_bind(w->vm,(long)i+2,w->entry->builtins[i]));
    }
    if (l->dict_keys || l->dict_accesses)
        TRY(cvm_dict_reserve(w->vm,l->dict_keys,l->dict_accesses));
    if (l->gates) TRY(cvm_circuit_reserve(w->vm,l->gates));
    w->seeds = malloc((l->calldata+n+14)*sizeof *w->seeds);
    if (!w->seeds) return CVM_LIMIT;
    if (l->writes && !(w->writes = calloc(l->writes,sizeof *w->writes))) return CVM_LIMIT;
    if (l->events && !(w->events = calloc(l->events,sizeof *w->events))) return CVM_LIMIT;
    if ((l->flags & CVM_WORKER_TRACE) && l->steps &&
        !(w->trace = malloc(l->steps*sizeof *w->trace))) return CVM_LIMIT;
    return CVM_OK;
}

CvmError cvm_worker_create(const CvmClass *c, CvmWord kind, const Felt *selector,
                           CvmWord profile, const CvmLimits *l, CvmWorker **out)
{
    CvmWorker *w;
    CvmError rc;
    size_t i;
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (!c || !l || !selector || !felt_valid(selector)) return CVM_OPERAND;
    if ((l->flags & ~(CVM_WORKER_TRACE | CVM_WORKER_CHECKED)) ||
        (profile != CVM_PROFILE_LEAF && profile != CVM_PROFILE_TEST_222))
        return CVM_EXTENSION;
    for (i = 0; i < c->count; ++i)
        if (c->entries[i].kind == kind && same_felt(&c->entries[i].selector,selector)) break;
    if (i == c->count) return CVM_IDENTITY;
    w = calloc(1,sizeof *w);
    if (!w) return CVM_LIMIT;
    w->image = c;
    w->entry = c->entries+i;
    w->limits = *l;
    w->testing = profile == CVM_PROFILE_TEST_222;
    rc = reserve(w);
    if (rc) { cvm_worker_destroy(w); return rc; }
    *out = w;
    return CVM_OK;
}

void cvm_worker_reset(CvmWorker *w)
{
    if (!w) return;
    cvm_reset(w->vm);
    if (w->cache) cvm_cache_clear(w->cache);
    w->witness.memory = NULL;
}

static void seed(CvmSeed *s, size_t seg, size_t off, long target, CvmWord value)
{
    s->at.seg = (long)seg;
    s->at.off = off;
    if (target < 0) {
        s->value.kind = CVM_FELT;
        s->value.as.f.limb[0] = value;
        s->value.as.f.limb[1] = s->value.as.f.limb[2] = s->value.as.f.limb[3] = 0;
    } else {
        s->value.kind = CVM_PTR;
        s->value.as.p.seg = target;
        s->value.as.p.off = value;
    }
}

static int increasing(const Felt *a, const Felt *b)
{
    int i;
    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i];
    return 0;
}

static CvmError prepare(CvmWorker *w, const CvmRequest *r, CvmFrame *f, int blake)
{
    static const CvmWord prices[] = {4050,583,4085,491,230,604,3334};
    CvmSeed *s;
    size_t i, n;
    if (r->gas < CVM_PRECHARGE || !felt_valid(&r->caller) || !felt_valid(&r->contract) ||
        (r->count && !r->args) || (r->slots && !r->state) || (r->pairs && !r->points))
        return CVM_OPERAND;
    if (r->steps > w->limits.steps || r->count > w->limits.calldata ||
        r->slots > (size_t)-1/sizeof *r->state ||
        r->pairs > (size_t)-1/2/sizeof *r->points) return CVM_LIMIT;
    for (i = 0; i < r->slots; ++i)
        if (!felt_valid(&r->state[i].key) || !felt_valid(&r->state[i].value) ||
            (i && !increasing(&r->state[i-1].key,&r->state[i].key))) return CVM_OPERAND;
    n = w->entry->count;
    s = w->seeds;
    for (i = 0; i < n; ++i)
        seed(s++,1,i,(long)i+2,w->entry->builtins[i] == CVM_ARENA ? 3 : 0);
    seed(s++,1,n,-1,r->gas-CVM_PRECHARGE);
    seed(s++,1,n+1,(long)n+3,0);
    seed(s++,1,n+2,(long)n+4,0);
    seed(s++,1,n+3,(long)n+4,r->count);
    seed(s++,1,n+4,(long)n+5,0);
    seed(s++,1,n+5,(long)n+6,0);
    seed(s++,0,w->image->program->count,(long)n+2,0);
    for (i = 0; i < ((w->testing || blake) ? 7U : 6U); ++i) seed(s++,n+2,i,-1,prices[i]);
    for (i = 0; i < r->count; ++i) {
        if (!felt_valid(r->args+i)) return CVM_OPERAND;
        seed(s,n+4,i,-1,0);
        s++->value.as.f = r->args[i];
    }
    f->seeds = w->seeds;
    f->seed_count = (size_t)(s-w->seeds);
    f->initial.pc.off = w->entry->pc;
    f->initial.ap = f->initial.fp = n+6;
    f->next_segment = n+7+w->arena;
    f->system.seg = (long)n+3;
    f->stop.seg = (long)n+6;
    f->builtin_count = n;
    f->info_cost = w->testing ? 1000 : 1240;
    f->read_cost = w->testing ? 5000 : 14070;
    f->write_cost = w->testing ? 5000 : 49970;
    f->emit_cost = w->testing ? 1000 : 0;
    f->state = r->state;
    f->state_count = r->slots;
    f->caller = r->caller;
    f->contract = r->contract;
    f->selector = w->entry->selector;
    f->writes = w->writes;
    f->write_capacity = w->limits.writes;
    f->events = w->events;
    f->event_capacity = w->limits.events;
    return cvm_hint_points(w->vm,r->points,r->pairs);
}

const CvmPedersenTable *cvm_engine_pedersen(const CvmEngine *e)
{
    return e->pedersen;
}

const CvmEntry *cvm_class_entries(const CvmClass *image, size_t *count)
{
    *count = image->count;
    return image->entries;
}

CvmError cvm_execute_call(CvmWorker *w, const CvmRequest *r, CvmReceipt *out)
{
    return cvm_worker_dispatch(w,r,out,NULL);
}

CvmError cvm_worker_dispatch(CvmWorker *w, const CvmRequest *r,
                             CvmReceipt *out, CvmDispatch *d)
{
    CvmFrame f;
    CvmError rc;
    int panic;
    if (w) w->witness.memory = NULL;
    if (!out) return CVM_OPERAND;
    memset(out,0,sizeof *out);
    if (!w || !r) return CVM_OPERAND;
    memset(&f,0,sizeof f);
    TRY(prepare(w,r,&f,d != NULL));
    w->vm->sample_point = d && !r->pairs ? d->sample_point : NULL;
    w->vm->sample_context = d ? d->host.context : NULL;
    rc = cvm_frame_dispatch(w->vm,&f,w->image->hints,r->steps,w->trace,&out->steps,
                       !(w->limits.flags & CVM_WORKER_CHECKED),w->testing,&panic,d);
    w->vm->sample_point = NULL;
    w->vm->sample_context = NULL;
    (void)cvm_hint_points(w->vm,NULL,0);
    if (!rc && f.gas_left > r->gas) rc = CVM_HINT;
    w->witness.memory = w->vm;
    w->witness.trace = w->trace;
    w->witness.rows = w->trace ? out->steps : 0;
    w->witness.segments = w->limits.segments;
    w->witness.steps = out->steps;
    w->witness.final_regs = cvm_regs(w->vm);
    w->witness.error = rc;
    w->witness.panicked = !rc && panic;
    if (rc) return rc;
    out->syscalls = f.calls;
    out->gas_left = f.gas_left;
    out->panicked = panic;
    out->result = w->result = f.result;
    out->written = f.write_count;
    out->writes = f.write_count ? w->writes : NULL;
    out->emitted = f.event_count;
    out->events = f.event_count ? w->events : NULL;
    return CVM_OK;
}

CvmError cvm_result_word(const CvmWorker *w, size_t i, Felt *out)
{
    CvmAddr a;
    if (!w || !out || !w->witness.memory || w->witness.error) return CVM_OPERAND;
    a = w->result.begin;
    if (i >= w->result.end.off-a.off) return CVM_ADDRESS;
    a.off += i;
    *out = cvm_read(w->vm,a).as.f;
    return CVM_OK;
}

CvmError cvm_witness_export(const CvmWorker *w, CvmSink sink, void *ctx)
{
    if (!w || !sink || !w->witness.memory) return CVM_OPERAND;
    return sink(ctx,&w->witness);
}
