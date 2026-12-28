#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "worker.h"
#include "circuit.h"
#include "dict.h"

CvmWord cvm_abi_version(void) { return CVM_ABI_VERSION; }

CVM_COLD
void cvm_engine_destroy(CvmEngine *e)
{
    if (!e) return;
    cvm_pedersen_table_free(e->pedersen);
    cvm_curve_table_free(e->curve);
    free(e);
}

CVM_COLD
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
    cvm_syscall_names(e->names);
    *out = e;
    return CVM_OK;
}

int cvm_engine_pedersen(const CvmEngine *engine, Felt *out, const Felt in[2])
{
    return engine && out && in && cvm_pedersen_fast(out,in,engine->pedersen);
}

int cvm_engine_pedersen_many(const CvmEngine *engine, Felt *out,
                             const Felt *pairs, size_t count)
{
    return engine && cvm_pedersen_many(out,pairs,count,engine->pedersen);
}

void cvm_class_destroy(CvmClass *c)
{
    if (!c) return;
    cvm_hints_free(c->hints);
    cvm_program_free(c->program);
    free(c->legacy);
    free(c->entries);
    free(c->messages);
    free(c);
}

int cvm_same(const Felt *a, const Felt *b)
{
    return !((a->limb[0] ^ b->limb[0]) | (a->limb[1] ^ b->limb[1]) |
             (a->limb[2] ^ b->limb[2]) | (a->limb[3] ^ b->limb[3]));
}

int cvm_zero(const Felt *x)
{
    return !(x->limb[0] | x->limb[1] | x->limb[2] | x->limb[3]);
}

void cvm_text(Felt *out, const char *s)
{
    int i;
    memset(out,0,sizeof *out);
    for (; *s; ++s) {
        for (i = 3; i; --i) out->limb[i] = out->limb[i] << 8 | out->limb[i-1] >> 56;
        out->limb[0] = out->limb[0] << 8 | (unsigned char)*s;
    }
}

/* The order in which Starknet hands builtins to an entry point. Zero for a
 * builtin that contracts do not have. */
static int rank(CvmBuiltin b)
{
    static const unsigned char ranks[] = {0,0,2,7,3,1,5,4,0,6,0,8,9};
    return (unsigned)b < sizeof ranks ? ranks[b] : 0;
}

static CvmError refuse(CvmClassError *wrong, const char *what, size_t index,
                       CvmWord pc, const char *reason, CvmError error)
{
    wrong->what = what;
    wrong->index = index;
    wrong->pc = pc;
    wrong->reason = reason;
    return error;
}

CVM_COLD
static CvmError check_entry(const CvmEntry *entries, size_t i, size_t words,
                            CvmClassError *wrong)
{
    const CvmEntry *e;
    const char *reason;
    CvmError error;
    size_t j;
    e = entries+i;
    error = CVM_OPERAND;
    if (e->pc >= words) reason = "it lies outside the code";
    else if (!felt_valid(&e->selector)) reason = "its selector is not a felt";
    else if (e->kind < CVM_EXTERNAL || e->kind > CVM_L1_HANDLER)
        reason = "it is not external, constructor or l1_handler";
    else if (e->count > CVM_ENTRY_BUILTINS) {
        reason = "it has too many builtins";
        error = CVM_LIMIT;
    } else {
        for (j = 0; j < i; ++j)
            if (entries[j].kind == e->kind && cvm_same(&entries[j].selector,&e->selector))
                return refuse(wrong,"entry",i,e->pc,
                              "an earlier entry has its kind and selector",CVM_IDENTITY);
        for (j = 0; j < e->count; ++j)
            if (!rank(e->builtins[j]) ||
                (j && rank(e->builtins[j]) <= rank(e->builtins[j-1])))
                return refuse(wrong,"entry",i,e->pc,"its builtins are unknown to "
                              "contracts or not in Starknet's order",CVM_BUILTIN);
        return CVM_OK;
    }
    return refuse(wrong,"entry",i,e->pc,reason,error);
}

CVM_COLD
CvmError cvm_class_compile(const CvmEngine *e, const Felt *code, size_t words,
                           const CvmHint *hints, size_t hint_count,
                           const CvmEntry *entries, size_t count,
                           CvmClass **out, CvmClassError *wrong)
{
    CvmClassError unused;
    CvmClass *c;
    const char *reason;
    size_t i;
    if (!wrong) wrong = &unused;
    memset(wrong,0,sizeof *wrong);
    wrong->reason = "a required argument is missing";
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (!e || !words || !code || !entries || !count || (hint_count && !hints))
        return CVM_OPERAND;
    wrong->reason = "the class is too large, or there is no memory for it";
    if (words > 0x7ffffffeUL || count > (size_t)-1/sizeof *entries ||
        hint_count > (size_t)-1/sizeof *hints) return CVM_LIMIT;
    for (i = 0; i < count; ++i) TRY(check_entry(entries,i,words,wrong));
    for (i = 0; i < words; ++i)
        if (!VALID_WORD(code+i))
            return refuse(wrong,"code",i,i,"the word is not a felt",CVM_OPERAND);
    reason = cvm_hints_refused(hints,hint_count,words,&i);
    if (reason) {
        wrong->name = cvm_hint_name(hints[i].kind);
        return refuse(wrong,"hint",i,hints[i].pc,reason,CVM_HINT);
    }
    c = calloc(1,sizeof *c);
    if (!c) return CVM_LIMIT;
    c->engine = e;
    c->count = count;
    c->program = cvm_class_program(code,words);
    /* Bounds, shape and ordering were checked against the shorter,
     * original code above. The appended RET cannot acquire a hint. */
    c->entries = malloc(count*sizeof *entries);
    if (!c->program || !c->entries ||
        !(c->hints = cvm_plan_hints(c->program,hints,hint_count))) {
        cvm_class_destroy(c);
        return CVM_LIMIT;
    }
    memcpy(c->entries,entries,count*sizeof *entries);
    wrong->reason = NULL;
    *out = c;
    return CVM_OK;
}

/* ---- Workers ------------------------------------------------------------ */

CVM_COLD
static void free_machine(Machine *m)
{
    if (!m) return;
    cvm_free(m->vm);
    free(m->rows);
    free(m->scopes);
    free(m->signatures);
    free(m->touch.seen);
    free(m->touch.count);
    free(m->touch.whole);
    free(m);
}

CVM_COLD
void cvm_worker_destroy(CvmWorker *w)
{
    size_t i;
    if (!w) return;
    for (i = 0; i < CVM_DEPTHS; ++i) free_machine(w->machines[i]);
    cvm_cache_free(w->cache);
    cvm_bases_free(w->bases);
    free(w->caps);
    free(w->table);
    free(w->slots);
    free(w->undo);
    free(w->accesses);
    free(w->events);
    free(w->messages);
    free(w->words);
    free(w->classes);
    free(w->points);
    free(w->calls);
    free(w->counts);
    free(w);
}

/* Builtin segments come first, whatever class runs, so any of them fits. Behind
 * the program is one cell and room for what a class writes there, see grow in call.c. */
CVM_COLD
static size_t reserve_caps(CvmWorker *w, size_t count)
{
    const CvmLimits *l = &w->limits;
    size_t cells = l->cells, segments = l->segments, *caps = w->caps, i, wide;
    wide = l->builtin_cells > l->cells ? l->builtin_cells : l->cells;
    caps[0] = count+1+cells;
    caps[1] = l->stack;
    /* `ranges` asks for more segments than these. */
    for (i = 2; i < CVM_CONTRACT_BUILTINS+2; ++i) caps[i] = wide;
    for (; i < segments; ++i) caps[i] = cells;
    /* Each segment may take two cells more, see reservation in store.c. */
    return 5+cells+l->stack + CVM_CONTRACT_BUILTINS*(2+wide)+
        (segments-CVM_CONTRACT_BUILTINS-2)*(2+cells);
}

CVM_COLD
static Machine *new_machine(CvmWorker *w, const CvmProgram *p, size_t depth)
{
    const CvmLimits *l;
    Machine *m;
    size_t cells;
    l = &w->limits;
    if (w->machine_bytes > l->bytes-w->bytes) {
        (void)cvm_over(w,"limits.bytes");
        return NULL;
    }
    m = calloc(1,sizeof *m);
    if (!m) {
        (void)cvm_over(w,NULL);
        return NULL;
    }
    cells = reserve_caps(w,p->count);
    m->vm = cvm_new(p,w->caps,l->segments,7);
    m->rows = malloc(w->row_count*sizeof *m->rows);
    m->touch.seen = calloc(cells,1);
    m->touch.count = calloc(l->segments,sizeof *m->touch.count);
    m->touch.whole = calloc(l->segments,1);
    if (!m->vm || !m->rows || !m->touch.seen || !m->touch.count || !m->touch.whole ||
        cvm_dict_reserve(m->vm,l->dict_keys,l->dict_accesses) ||
        cvm_circuit_reserve(m->vm,l->gates)) {
        free_machine(m);
        (void)cvm_over(w,NULL);
        return NULL;
    }
    cvm_require_v4(m->vm,1);
    cvm_use_table(m->vm,w->engine->pedersen);
    cvm_use_curve(m->vm,w->engine->curve,w->bases);
    cvm_use_cache(m->vm,w->cache);
    w->bytes += w->machine_bytes;
    return w->machines[depth] = m;
}

Machine *cvm_machine(CvmWorker *w, const CvmProgram *p, size_t depth)
{
    return w->machines[depth] ? w->machines[depth] : new_machine(w,p,depth);
}

#define MANY 0x7fffffffUL
#define LIMIT(x,standard,least,most) {"limits." #x, offsetof(CvmLimits,x), standard, least, most}
/* The bounds keep every sum and product in range. */
static const struct { const char *name; size_t at, standard, least, most; } ranges[] = {
    LIMIT(bytes,1UL << 32,1,~0UL),
    LIMIT(steps,1UL << 24,1,MANY),
    LIMIT(calls,1024,1,MANY),
    LIMIT(words,1UL << 20,1,MANY),
    LIMIT(accesses,16384,1,MANY),
    LIMIT(events,4096,1,MANY),
    LIMIT(messages,1024,1,MANY),
    LIMIT(points,4096,1,MANY),
    LIMIT(segments,128,CVM_CONTRACT_BUILTINS+8,1UL << 20),
    LIMIT(stack,65536,64,MANY),
    LIMIT(cells,8192,64,MANY),
    LIMIT(builtin_cells,32768,64,MANY),
    LIMIT(dict_keys,4096,1,MANY),
    LIMIT(dict_accesses,16384,1,MANY),
    LIMIT(gates,4096,1,MANY),
    LIMIT(cache_pairs,4096,1,MANY)
};
ENSURE(every_limit_has_a_range,
       sizeof(CvmLimits) == (sizeof ranges/sizeof *ranges)*sizeof(size_t)+sizeof(CvmWord));

const CvmLimits cvm_large_limits = {
    1UL << 38, 1UL << 24, 1UL << 14, 1UL << 22, 1UL << 17, 1UL << 13, 1UL << 17, 1UL << 13,
    1UL << 10, 1UL << 24, 1UL << 16, 1UL << 22, 1UL << 18, 1UL << 19, 1UL << 14, 4096, 0
};

/* Fill in the defaults. The name of a limit that is out of range, or NULL. */
CVM_COLD
static const char *choose(CvmLimits *l)
{
    size_t i, x;
    for (i = 0; i < sizeof ranges/sizeof *ranges; ++i) {
        memcpy(&x,(char *)l+ranges[i].at,sizeof x);
        if (!x) x = ranges[i].standard;
        if (x < ranges[i].least || x > ranges[i].most) return ranges[i].name;
        memcpy((char *)l+ranges[i].at,&x,sizeof x);
    }
    if (l->cache_pairs & (l->cache_pairs-1)) return "limits.cache_pairs";
    return l->flags & ~(CVM_WORKER_TRACE | CVM_WORKER_CHECKED) ? "limits.flags" : NULL;
}

const char *cvm_limits_fault(const CvmLimits *limits)
{
    CvmLimits mine;
    if (!limits) return NULL;
    mine = *limits;
    return choose(&mine);
}

CVM_COLD
CvmError cvm_worker_create(const CvmEngine *e, const CvmLimits *limits, CvmWorker **out)
{
    static const CvmLimits zeros;
    CvmLimits *l;
    CvmWorker *w;
    if (!out) return CVM_OPERAND;
    *out = NULL;
    if (!e) return CVM_OPERAND;
    w = calloc(1,sizeof *w);
    if (!w) return CVM_LIMIT;
    l = &w->limits;
    *l = limits ? *limits : zeros;
    w->engine = e;
    if (choose(l)) {
        free(w);
        return CVM_OPERAND;
    }
    w->row_count = l->flags & CVM_WORKER_TRACE ? l->steps : 4096;
    w->max_slots = 64;
    while (w->max_slots < 2*(l->accesses+2*l->calls+2)) w->max_slots *= 2;
    w->caps = malloc(l->segments*sizeof *w->caps);
    /* At most half the probes are occupied. Reserve once, initialize the
     * active prefix in cvm_state_clear, and never allocate on insertion. */
    w->table = malloc((w->max_slots/2)*sizeof *w->table);
    w->slots = malloc(w->max_slots*sizeof *w->slots);
    w->undo = malloc(l->accesses*sizeof *w->undo);
    w->accesses = malloc(l->accesses*sizeof *w->accesses);
    w->events = malloc(l->events*sizeof *w->events);
    w->messages = malloc(l->messages*sizeof *w->messages);
    w->words = malloc(l->words*sizeof *w->words);
    w->classes = malloc((l->calls+1)*sizeof *w->classes);
    w->points = malloc(l->points*sizeof *w->points);
    w->calls = malloc(l->calls*sizeof *w->calls);
    w->counts = malloc((l->calls+2)*sizeof *w->counts);
    w->cache = cvm_cache_new(l->cache_pairs);
    /* One bounded second-chance table for all call depths. The immutable
     * engine stays shareable, and a direct engine still uses no tables. */
    if (e->curve) w->bases = cvm_bases_new(32);
    if (!w->caps || !w->table || !w->slots || !w->undo ||
        !w->accesses || !w->events ||
        !w->messages || !w->words || !w->classes || !w->points || !w->calls ||
        !w->counts || !w->cache || (e->curve && !w->bases)) {
        cvm_worker_destroy(w);
        return CVM_LIMIT;
    }
    /* A repeated storage selector or address can be useful even when
     * the entire pair is new. Reserve at most 17 KiB per large worker.
     * Smaller reservations and allocation failure retain prefix reuse. */
    if (e->pedersen && l->cache_pairs >= 1024)
        (void)cvm_cache_components(w->cache,64);
    w->machine_bytes = reserve_caps(w,0)*(sizeof(CvmValue)+1)+w->row_count*sizeof(CvmRegs)+
        cvm_dict_bytes(l->dict_keys,l->dict_accesses)+cvm_circuit_bytes(l->gates);
    *out = w;
    return CVM_OK;
}

/* The hash of n felts: fold them from zero with Pedersen and then take n. */
static int hash_list(const CvmPedersenTable *table, const Felt *x, size_t n, Felt *out)
{
    static const Felt zero = {{0,0,0,0}};
    Felt pair[2];
    size_t i;
    pair[0] = zero;
    for (i = 0; i <= n; ++i) {
        pair[1] = zero;
        if (i < n) pair[1] = x[i];
        else pair[1].limb[0] = n;
        if (!cvm_pedersen_fast(pair,pair,table)) return 0;
    }
    *out = pair[0];
    return 1;
}

/* Pedersen hash of the prefix, deployer, salt, class and hash of the
 * arguments, modulo 2^251 - 256. */
CVM_COLD
int cvm_deploy_with_table(const CvmPedersenTable *table, const CvmDeploy *d, Felt *contract)
{
    static const Felt bound = {{0xffffffffffffff00UL,~0UL,~0UL,0x07ffffffffffffffUL}};
    Felt parts[5], hash;
    size_t k;
    if (!d || !contract || (d->count && !d->args) ||
        d->count > (size_t)-1/sizeof *d->args) return CVM_HOST_FAIL;
    cvm_text(parts,"STARKNET_CONTRACT_ADDRESS");
    parts[1] = d->deployer;
    parts[2] = d->salt;
    parts[3] = d->class_hash;
    if (!hash_list(table,d->args,d->count,parts+4) || !hash_list(table,parts,5,&hash))
        return CVM_HOST_FAIL;
    for (k = 3; k && hash.limb[k] == bound.limb[k]; --k) ;
    if (hash.limb[k] >= bound.limb[k]) felt_sub(&hash,&hash,&bound);
    *contract = hash;
    return CVM_HOST_OK;
}

int cvm_deploy_address(void *context, const CvmDeploy *d, Felt *contract)
{
    (void)context;
    return cvm_deploy_with_table(NULL,d,contract);
}

/* ---- Text --------------------------------------------------------------- */

const char *cvm_status_text(CvmStatus status)
{
    static const char *const text[] = {
        "The call succeeded. Apply the accesses marked apply, in order.",
        "The contract failed. result has its reason. Change nothing and charge the fee "
            "from the receipt.",
        "A protocol rule ended the transaction. Change nothing and charge the fee from "
            "failure.",
        "This library gives no verdict on the call. Run it on your other VM.",
        "One of your callbacks failed. Look for the cause there. The call can be repeated.",
        "Nothing ran because the request is wrong. Fix the code that calls this library."
    };
    return (unsigned)status < sizeof text/sizeof *text ? text[status] : "Unknown status.";
}

static const char *const reasons[] = {
    "Nothing stopped the call.",
    "A Cairo instruction failed. failure.error says how and failure.pc where.",
    "The steps-metered calls used up request.steps.",
    "The calls are nested deeper than rules.max_depth.",
    "A contract made a syscall with malformed arguments.",
    "An event is too large, or there are too many events.",
    "A contract called an address where nothing is deployed.",
    "The class is not declared.",
    "Deploy would use an address that already has a contract.",
    "The constructor failed, or there is none to take the arguments.",
    "A contract made a syscall that is forbidden during validation.",
    "The call needs more than this worker's CvmLimits allow. failure.field has the name of "
        "the limit, or is NULL if memory ran out. Raise it or use your other VM.",
    "The contract needs a callback that you left NULL. Provide it or use your other VM.",
    "Your callback answered CVM_HOST_CANNOT. Use your other VM.",
    "The rules have no price for this syscall, or it is unknown. Update the rules or the "
        "library, or use your other VM.",
    "The library cannot serve a hint or builtin of this class. Use your other VM.",
    "The contract needs a random point. Fill request.seed with fresh random bytes.",
    "The program did not return, count gas or keep to its own memory the way compiled "
        "contracts do. Use your other VM.",
    "The class needs a builtin price that rules.builtins does not have. Take the rules of "
        "a newer protocol version, or use your other VM.",
    "The contract asks about its block. Fill request.block and its number, or use your "
        "other VM.",
    "The contract asks about its transaction. Fill request.tx or use your other VM.",
    "request.gas is zero. If you forgot it, fill it in. If the transaction really has no "
        "gas left, use your other VM.",
    "request.steps is zero, but a class that is metered by steps was called. Fill it in, "
        "or use your other VM.",
    "request.selector is zero. If you forgot it, fill it in. If the transaction really "
        "names this entry point, use your other VM.",
    "A callback returned CVM_HOST_FAIL or an unknown code, or it wrote no answer or one "
        "out of range. failure.field has its name.",
    "A field of the request is missing or wrong. failure.field has its name.",
    "A field of the rules is missing or out of range. failure.field has its name and "
        "failure.syscall whose price it is. Start from examples/starknet_0_14_4.h.",
    "The worker is already running a call. Use another worker inside a callback."
};
ENSURE(every_reason_has_a_text,sizeof reasons/sizeof *reasons == CVM_WHY_BUSY+1);

const char *cvm_reason_text(CvmReason reason)
{
    return (unsigned)reason < sizeof reasons/sizeof *reasons ? reasons[reason] : "Unknown reason.";
}
