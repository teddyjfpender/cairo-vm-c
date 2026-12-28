#include "execute_internal.h"
#include "fee_internal.h"
#include <stdlib.h>
#include <stddef.h>
#include <stdio.h>

/* The rule of 3,000 is for validation, execution and the payment of the fee each. */
#define BF_MOST_EVENTS 9000

void bf_limits(BfLimits *l)
{
    if (!l) return;
    memset(l,0,sizeof *l);
    /* A worker of cairo-vm-c takes its own default where this leaves zero. */
    l->vm.segments = 128;
    l->vm.stack = 262144;
    l->vm.cells = 8192;
    l->vm.cache_pairs = 512;
    l->vm.dict_keys = 1024;
    l->vm.dict_accesses = 8192;
    l->vm.gates = 2048;
    l->vm.calls = l->calls = 4096;
    l->vm.accesses = 131072;
    l->depth = 50;
    l->events = 1000;
    l->messages = 1024;
    l->words = 131072;
    l->capacity.transactions = l->capacity.events = ULONG_MAX;
    l->capacity.message_words = l->capacity.steps = ULONG_MAX;
    l->capacity.gas.l1 = l->capacity.gas.l2 = l->capacity.gas.data = ULONG_MAX;
}

void bf_destroy(BfExecutor *e)
{
    if (!e) return;
    if (e->scratch) {
        e->scratch->idle = e;
        memset(e,0,offsetof(BfExecutor,reserved_calls));
        return;
    }
    cvm_worker_destroy(e->worker);
    bf_curves_free(&e->curves);
    free(e->events);
    free(e->messages);
    free(e->calls);
    free(e->arena);
    free(e->visited);
    free(e);
}

static BfExecutor *create(unsigned long abi, const CvmEngine *engine, BfState *state,
                          BfResolve resolve, void *ctx, const BfBlock *b,
                          const BfLimits *l, BfScratch *scratch, int replay);

BfExecutor *bf_create(unsigned long abi, const CvmEngine *engine, BfState *state,
                      BfResolve resolve, void *ctx, const BfBlock *b, const BfLimits *l)
{
    return create(abi,engine,state,resolve,ctx,b,l,NULL,0);
}

/* The bouncer has the rules of new blocks only. */
BfExecutor *bf_create_replay(unsigned long abi, const CvmEngine *engine, BfState *state,
                             BfResolve resolve, void *ctx, const BfBlock *b, const BfLimits *l)
{
    return l && l->bouncer ? NULL : create(abi,engine,state,resolve,ctx,b,l,NULL,1);
}

BfExecutor *bf_create_cached(unsigned long abi, const CvmEngine *engine, BfState *state,
                             BfResolve resolve, void *ctx, const BfBlock *b,
                             const BfLimits *l, BfScratch *scratch)
{
    return create(abi,engine,state,resolve,ctx,b,l,scratch,0);
}

static BfExecutor *create(unsigned long abi, const CvmEngine *engine, BfState *state,
                          BfResolve resolve, void *ctx, const BfBlock *b,
                          const BfLimits *l, BfScratch *scratch, int replay)
{
    BfExecutor *e;
    const BfSchedule *v;
    if (!engine || !state || !resolve || !b || !l || abi != BF_ABI_VERSION ||
        l->calls > (size_t)-1/sizeof *e->calls ||
        l->messages > (size_t)-1/sizeof *e->messages ||
        l->words > (size_t)-1/sizeof *e->visited ||
        l->words > (size_t)-1/sizeof *e->arena ||
        !l->calls || !l->words || !l->depth || l->depth > 50 ||
        cvm_limits_fault(&l->vm) || l->events > BF_MOST_EVENTS || !felt_valid(&b->chain_id) || b->sequencer.limb[3] >> 59 ||
        b->strk.limb[3] >> 59 || b->eth.limb[3] >> 59 || (b->blob != 0 && b->blob != 1))
        return NULL;
    v = bf_block_schedule(b,replay);
    if (!v) return NULL;
    /* A session always starts from bf_limits. Reject an incompatible
     * arena instead of using the caller's bounds on smaller allocations. */
    if (scratch && scratch->idle) {
        e = scratch->idle;
        if (e->cache.engine != engine || e->reserved_calls != l->calls ||
            e->reserved_events != l->events || e->reserved_messages != l->messages ||
            e->reserved_words != l->words ||
            memcmp(&e->reserved_vm,&l->vm,sizeof l->vm)) return NULL;
        scratch->idle = NULL;
        goto attach;
    }
    e = calloc(1,sizeof *e);
    if (!e) return NULL;
    e->reserved_calls = l->calls;
    e->reserved_messages = l->messages;
    e->reserved_events = l->events;
    e->reserved_words = l->words;
    /* Record the requested profile before applying default cell counts
     * or growing an individual worker on its single permitted retry. */
    e->reserved_vm = l->vm;
    if (scratch) e->grow = engine;
    e->limits = *l;
    if (!e->limits.vm.cells) e->limits.vm.cells = 8192;
    /* These append-only arrays are fully assigned before their counts
     * become observable. Avoid clearing the maximum block reservation on
     * each construction, especially when libc reuses a freed large arena. */
    e->calls = malloc(l->calls*sizeof *e->calls);
    e->events = malloc(l->events*sizeof *e->events);
    e->messages = malloc(l->messages*sizeof *e->messages);
    e->arena = malloc(l->words*sizeof *e->arena);
    e->visited = malloc(l->words*sizeof *e->visited);
    if (cvm_worker_create(engine,&e->limits.vm,&e->worker) || !e->calls || (l->events && !e->events) || !e->arena ||
        (l->messages && !e->messages) || !e->visited ||
        !bf_selector(&e->validate,"__validate__") ||
        !bf_selector(&e->validate_deploy,"__validate_deploy__") ||
        !bf_selector(&e->validate_declare,"__validate_declare__") ||
        !bf_selector(&e->execute,"__execute__") ||
        !bf_selector(&e->transfer,"transfer") ||
        !bf_selector(&e->constructor,"constructor")) {
        bf_destroy(e);
        return NULL;
    }
attach:
    e->scratch = scratch;
    e->block = *b;
    e->cache.engine = engine;
    e->limits = *l;
    if (!e->limits.vm.cells) e->limits.vm.cells = 8192;    /* the library's default */
    e->state = state;
    e->resolve = resolve;
    e->ctx = ctx;
    e->schedule = v;
    e->replay_only = replay;
    bf_rules(e);
    return e;
}

BfWeight bf_weight(const BfExecutor *e)
{
    BfWeight empty;
    memset(&empty,0,sizeof empty);
    return e ? e->weight : empty;
}

typedef struct {
    BfFeeSpec spec;
    Felt token, key;
    unsigned long remaining;
    int handler, revertible;
} Transaction;

static int balance(BfExecutor *e, const Transaction *p, Felt *low, Felt *high)
{
    Felt next;
    felt_add(&next,&p->key,&bf_one);
    return bf_state_get(e->state,BF_STORAGE,&p->token,&p->key,low) &&
           bf_state_get(e->state,BF_STORAGE,&p->token,&next,high);
}

/* Rejection text is independent of panic/revert formatting. The longest
 * template below is under 512 bytes, including at most three 66-character
 * addresses or two full 78-digit unsigned integers. No caller strings. */
static BfStatus rejection(BfExecutor *e, int length)
{
    BfFailure *f = &e->failure;
    memset(f,0,sizeof *f);
    f->phase = e->receipt.phase;
    f->status = CVM_RETURNED;
    f->first_call = BF_ROOT;
    if (length > 0 && (size_t)length < sizeof e->failure_text) {
        f->text = e->failure_text;
        f->length = (size_t)length;
    }
    return BF_REJECTED;
}

static const char *padded(char out[67], const Felt *x)
{
    sprintf(out,"0x%016lx%016lx%016lx%016lx",
            x->limb[3],x->limb[2],x->limb[1],x->limb[0]);
    return out;
}

static BfStatus invalid_nonce(BfExecutor *e, const Felt *nonce)
{
    const BfTx *t = &e->input->tx;
    char a[67], b[67], c[67];
    return rejection(e,sprintf(e->failure_text,
        "Invalid transaction nonce of contract at address %s. Account nonce: %s; got: %s.",
        padded(a,&t->sender),padded(b,nonce),padded(c,&t->nonce)));
}

/* Unlike a fee, each proof field can use all four limbs. */
static const char *number(char out[79], Felt x)
{
    int i, pos = 78;
    unsigned long carry, shift, part;
    out[pos] = 0;
    do {
        carry = 0;
        for (i = 7; i >= 0; --i) {
            shift = i%2*32;
            part = (carry << 32) | ((x.limb[i/2] >> shift) & 0xffffffffUL);
            x.limb[i/2] &= ~(0xffffffffUL << shift);
            x.limb[i/2] |= (part/10) << shift;
            carry = part%10;
        }
        out[--pos] = (char)('0'+carry);
    } while (!BF_ZERO(&x));
    return out+pos;
}

#define FACTS "Invalid proof facts: "
#define PARSE FACTS "ProofFacts parse error: "

/* AccountTransaction::validate_proof_facts for authenticated archives.
 * bf_cached_matches_archive already checked every felt and the transaction
 * hash, including the complete variable-length proof-facts suffix. Parse
 * before consulting the version's allowlist to preserve error precedence. */
static BfStatus proof_facts(BfExecutor *e, const BfTx *t)
{
    static const Felt snos = {{0x55414c5f534e4f53UL,0x56495254UL,0,0}};
    static const Felt output = {{0x414c5f534e4f5330UL,0x5649525455UL,0,0}};
    const BfSchedule *v = e->schedule;
    const Felt *p = t->proof_facts;
    unsigned long marker, limit, n;
    size_t i;
    Felt stored, config;
    char a[79], b[79], *out = e->failure_text;
    if (t->proof_facts_len < 2)
        return rejection(e,sprintf(out,PARSE "Proof facts must have at least 2 fields, got %lu",
                                    (unsigned long)t->proof_facts_len));
    marker = p[0].limb[0] - 0x50524f4f4630UL;
    if (marker > 2 || (p[0].limb[1] | p[0].limb[2] | p[0].limb[3]))
        return rejection(e,sprintf(out,PARSE "Expected first field to be one of "
            "88314448135728 (PROOF0), 88314448135729 (PROOF1), 88314448135730 (PROOF2), but got %s",
            number(a,p[0])));
    if (!BF_EQ(p+1,&snos))
        return rejection(e,sprintf(out,PARSE "Non-SNOS proofs are not currently supported. "
            "Expected second field to be %s (VIRTUAL_SNOS), but got %s",number(a,snos),number(b,p[1])));
    if (t->proof_facts_len < 7)
        return rejection(e,sprintf(out,PARSE "SNOS proof facts is too small with %lu fields",
                                    (unsigned long)t->proof_facts_len));
    if (!BF_EQ(p+3,&output))
        return rejection(e,sprintf(out,PARSE "Expected SNOS proof facts version to be %s "
            "(VIRTUAL_OS_OUTPUT_VERSION), but got %s",number(a,output),number(b,p[3])));
    if (p[4].limb[1] | p[4].limb[2] | p[4].limb[3])
        return rejection(e,sprintf(out,PARSE "Block number field is not a valid u64: %s",number(a,p[4])));
    if (!(v->proof_versions & (1UL << marker)))
        return rejection(e,sprintf(out,FACTS "Proof version %lu (PROOF%lu) is not allowed "
            "under this protocol version.",p[0].limb[0],marker));
    for (i = 0; i < v->nprograms; ++i)
        if (BF_EQ(p+2,v->programs+i)) break;
    if (i == v->nprograms)
        return rejection(e,sprintf(out,FACTS "Virtual OS program hash %s is not allowed",number(a,p[2])));
    if (e->block.number < e->rules.block_hash_lag)
        return rejection(e,sprintf(out,FACTS "The current block number %lu is below the required "
            "block-hash retention buffer: %lu.",e->block.number,(unsigned long)e->rules.block_hash_lag));
    limit = e->block.number-e->rules.block_hash_lag;
    n = p[4].limb[0];
    if (n > limit)
        return rejection(e,sprintf(out,FACTS "The proof block number %lu is too recent. "
            "The maximum allowed block number is %lu.",n,limit));
    if (BF_ZERO(p+5))
        return rejection(e,sprintf(out,FACTS "Proof block hash is zero for block %lu.",n));
    if (!bf_state_get(e->state,BF_STORAGE,&bf_one,p+4,&stored)) return BF_LOCAL;
    if (!BF_EQ(p+5,&stored))
        return rejection(e,sprintf(out,FACTS "Block hash mismatch for block %lu. "
            "Proof block hash: %s, stored block hash: %s.",n,number(a,p[5]),number(b,stored)));
    if (!bf_virtual_config(&e->cache,&config,&e->block.chain_id,&e->block.strk,v->config_v4))
        return BF_LOCAL;
    if (!BF_EQ(p+6,&config))
        return rejection(e,sprintf(out,FACTS "Virtual OS config hash mismatch. Computed virtual OS "
            "config hash: %s, expected virtual OS config hash: %s.",number(a,config),number(b,p[6])));
    return BF_INCLUDED;
}

#undef PARSE
#undef FACTS

static BfStatus precheck(BfExecutor *e, Transaction *p)
{
    BfReceipt *r;
    const BfTx *t;
    Felt nonce, low, high;
    t = &e->input->tx;
    r = &e->receipt;
    memset(p,0,sizeof *p);
    p->handler = t->kind == BF_L1_HANDLER;
    p->revertible = p->handler || (t->kind == BF_INVOKE && t->version);
    p->spec.mode = bf_tx_fee_mode(t);
    p->spec.prices = t->version == 3 ? e->block.strk_prices : e->block.eth_prices;
    p->spec.bounds = t->bounds;
    p->spec.max_prices = t->max_prices;
    p->spec.blob = e->block.blob;
    p->spec.tip = t->tip;
    p->spec.max_fee = t->max_fee;
    p->token = t->version == 3 ? e->block.strk : e->block.eth;
    p->remaining = p->spec.mode == BF_FEE_ALL ? t->bounds.l2 :
                   e->schedule->execute_gas+e->schedule->validate_gas;
    r->usage.calldata = t->calldata_len+t->proof_facts_len;
    r->usage.signature = t->signature_len;
    r->usage.proof = t->proof_facts_len != 0;
    if (p->handler) {
        p->remaining = e->schedule->handler_bounds.l2;
        r->usage.kind = BF_FEE_L1_HANDLER;
        --r->usage.calldata;
        return BF_INCLUDED;
    }
    if (t->kind == BF_DECLARE && !t->version) {
        r->usage.kind = BF_FEE_DECLARE_V0;
        if (BF_ZERO(&t->max_fee)) return BF_INCLUDED;
    } else {
        r->usage.kind = t->kind == BF_DEPLOY_ACCOUNT ? BF_FEE_DEPLOY_ACCOUNT :
                        t->kind == BF_DECLARE ? BF_FEE_DECLARE : BF_FEE_INVOKE;
    }
    if (t->version) {
        r->phase = BF_NONCE_CHECK;
        if (!bf_state_get(e->state,BF_NONCE,&t->sender,NULL,&nonce)) return BF_LOCAL;
        if (!BF_EQ(&nonce,&t->nonce)) return invalid_nonce(e,&nonce);
        felt_add(&nonce,&nonce,&bf_one);
        if (!bf_state_set(e->state,BF_NONCE,&t->sender,NULL,&nonce)) return BF_LOCAL;
    }
    r->phase = BF_PRECHECK;
    if (!bf_cached_key(&e->cache,&p->key,&t->sender) || !balance(e,p,&low,&high))
        return BF_LOCAL;
    r->fee_status = bf_fee_pre_at(e->schedule,&p->spec,&r->usage,&low,&high);
    if (r->fee_status != BF_FEE_OK) return BF_REJECTED;
    return t->proof_facts_len ? proof_facts(e,t) : BF_INCLUDED;
}

/* How many units of L1 gas a fee pays, up to most. */
static unsigned long units(const Felt *fee, const Felt *price, unsigned long most)
{
    Felt n, cost;
    unsigned long low, mid;
    int i;
    n = bf_zero;
    low = 0;
    while (low < most) {
        n.limb[0] = mid = most-(most-low)/2;
        felt_mul(&cost,price,&n);
        for (i = 3; i && cost.limb[i] == fee->limb[i]; --i) {}
        if (cost.limb[i] <= fee->limb[i]) low = mid;
        else most = mid-1;
    }
    return low;
}

/* EntryPointExecutionContext::max_steps, for classes metered by steps. A step is
 * 100 L2 gas or 1/200 or 1/400 L1 gas. A revertible execution leaves aside what validation
 * took and what the OS needs for the transaction itself. */
static size_t step_limit(const BfExecutor *e, const Transaction *p, BfPhase phase)
{
    const BfFeeSpec *spec;
    BfVmUsage os;
    size_t most, spent, rate = e->schedule->steps_per_l1;
    spec = &p->spec;
    most = phase == BF_VALIDATE || phase == BF_CONSTRUCT ?
           e->schedule->validate_steps : e->schedule->execute_steps;
    if (p->handler) return most;
    if (spec->mode == BF_FEE_ALL) most = BF_MIN(most,spec->bounds.l2/100);
    else if (spec->mode == BF_FEE_L1) most = rate*BF_MIN(most/rate,spec->bounds.l1);
    else most = rate*units(&spec->max_fee,&spec->prices.l1,most/rate);
    if (phase != BF_EXECUTE || !p->revertible) return most;
    if (bf_fee_os_at(e->schedule,&e->receipt.usage,0,&os)) return 0;
    spent = e->validation_steps+os.steps;
    return most > spent ? most-spent : 0;
}

static BfStatus top(BfExecutor *e, Transaction *p, BfPhase phase,
                    Felt selector, const Felt *data, size_t n)
{
    const BfTx *tx;
    BfCall call;
    BfStatus s;
    unsigned long used;
    tx = &e->input->tx;
    memset(&call,0,sizeof call);
    call.selector = selector;
    call.contract = tx->sender;
    call.kind = p->handler ? CVM_L1_HANDLER : CVM_EXTERNAL;
    e->receipt.phase = phase;
    e->validating = phase == BF_VALIDATE || phase == BF_CONSTRUCT;
    call.gas = p->handler ? p->remaining :
        BF_MIN(p->remaining,e->validating ? e->schedule->validate_gas : e->schedule->execute_gas);
    call.steps = step_limit(e,p,phase);
    if (phase == BF_CONSTRUCT) {
        call.class_hash = tx->class_hash;
        s = bf_deploy(e,call,data,n);
    } else s = bf_invoke(e,call,data,n);
    e->validating = 0;
    /* A protocol rule (e.g. an undeployed call target) ends the transaction
     * without a panic result. A paid revert pays for it all the same. No
     * validation, VM or local failure takes this branch. */
    if (s == BF_REJECTED && phase == BF_EXECUTE && p->revertible) s = BF_REVERTED;
    if (s != BF_INCLUDED && s != BF_REVERTED) return s;
    used = call.gas-e->gas_left;
    p->remaining -= used;
    e->receipt.usage.sierra += used;
    return s;
}

static BfStatus validate(BfExecutor *e, Transaction *p)
{
    static const Felt valid = {{0x56414c4944UL,0,0,0}};
    const BfTx *t;
    const Felt *args;
    Felt selector, *deploy;
    BfStatus s;
    size_t at, count;
    t = &e->input->tx;
    if (!t->version) return BF_INCLUDED;
    args = t->calldata;
    count = t->calldata_len;
    selector = e->validate;
    if (t->kind == BF_DEPLOY_ACCOUNT) {
        s = top(e,p,BF_CONSTRUCT,e->constructor,args,count);
        if (s != BF_INCLUDED) return s == BF_REVERTED ? BF_REJECTED : s;
        deploy = bf_words(e,count+2);
        if (!deploy) return BF_LIMIT;
        deploy[0] = t->class_hash;
        deploy[1] = t->salt;
        if (count) memcpy(deploy+2,args,count*sizeof *deploy);
        args = deploy;
        count += 2;
        selector = e->validate_deploy;
    } else if (t->kind == BF_DECLARE) {
        args = &t->class_hash;
        count = 1;
        selector = e->validate_declare;
    }
    at = e->receipt.ncalls;
    s = top(e,p,BF_VALIDATE,selector,args,count);
    if (s != BF_INCLUDED) return s == BF_REVERTED ? BF_REJECTED : s;
    /* The VALID return convention was introduced by Cairo 1. Older
     * Cairo 1 classes also use steps, so metering alone cannot tell. */
    if (!e->legacy_root && (e->calls[at].count != 1 || !BF_EQ(e->calls[at].result,&valid))) {
        BfFailure *f = &e->failure;
        memset(f,0,sizeof *f);
        f->phase = BF_VALIDATE;
        f->status = CVM_RETURNED;
        f->first_call = at;
        f->length = bf_validation_text(e->failure_text,sizeof e->failure_text,e->worker,0);
        f->text = f->length ? e->failure_text : NULL;
        return BF_REJECTED;
    }
    return BF_INCLUDED;
}

static BfStatus declare_class(BfExecutor *e)
{
    const BfTx *t;
    Felt declared;
    BfClass cl;
    t = &e->input->tx;
    e->receipt.phase = BF_EXECUTE;
    if (!bf_state_get(e->state,BF_DECLARED,&t->class_hash,NULL,&declared)) return BF_LOCAL;
    if (BF_ZERO(&t->class_hash)) return BF_REJECTED;
    if (!BF_ZERO(&declared) && (t->version >= 2 || e->schedule->forbid_redeclaration)) {
        char address[67];
        return rejection(e,sprintf(e->failure_text,"Class with hash %s is already declared.",
                                   padded(address,&t->class_hash)));
    }
    memset(&cl,0,sizeof cl);
    if (e->resolve(e->ctx,&t->class_hash,&cl) != 1) return BF_LOCAL;
    if (!cl.image) return BF_UNSUPPORTED;
    if (t->version < 2) {
        /* Cairo 0 declarations never write a compiled class hash. */
        if (!cvm_class_legacy(cl.image)) return BF_REJECTED;
    } else {
        if (!cl.code_bytes) return BF_UNSUPPORTED;
        if (e->replay_only && e->schedule->migrate_hashes && cl.migrate)
            return BF_UNSUPPORTED;
        if (e->replay_only && t->version == 3 && e->schedule->require_v2) {
            if (BF_ZERO(&cl.compiled_hash_v2) || !felt_valid(&cl.compiled_hash_v2))
                return BF_UNSUPPORTED;
            if (!BF_EQ(&cl.compiled_hash_v2,&t->compiled_class_hash)) return BF_REJECTED;
        }
        if (cvm_class_legacy(cl.image) || BF_ZERO(&cl.compiled_hash) ||
            !BF_EQ(&cl.compiled_hash,&t->compiled_class_hash)) return BF_REJECTED;
        if (!bf_state_set(e->state,BF_COMPILED_HASH,&t->class_hash,NULL,&cl.compiled_hash))
            return BF_LOCAL;
    }
    if (!bf_state_set(e->state,BF_DECLARED,&t->class_hash,NULL,&bf_one)) return BF_LOCAL;
    e->receipt.usage.code_bytes = cl.code_bytes;
    return BF_INCLUDED;
}

static BfStatus bill(BfExecutor *e, Transaction *p, Felt *recommended)
{
    BfReceipt *r;
    BfCounts counts;
    int bounds_only;
    BfUsage *u;
    Felt low, high;
    size_t i;
    r = &e->receipt;
    bounds_only = p->handler ||
                  (r->phase == BF_VALIDATE && e->input->tx.kind == BF_INVOKE);
    r->phase = BF_POSTCHECK;
    u = &r->usage;
    if (!e->schedule->comprehensive_diff && !p->handler &&
        bf_state_depth(e->state) > e->tx_depth) {
        if (!bf_split_fee_counts(e->state,e->tx_depth,&p->token,&p->key,&counts))
            return BF_LOCAL;
    } else if (!bf_state_fee_counts(e->state,e->tx_depth,&p->token,
                                    p->handler ? NULL : &p->key,&counts)) return BF_LOCAL;
    u->storage_updates = counts.storage_updates;
    u->class_updates = counts.class_updates;
    u->compiled_updates = counts.compiled_updates;
    u->modified_contracts = counts.modified_contracts;
    u->allocated = counts.allocated;
    u->event_keys = u->event_data = u->payload_words = 0;
    for (i = 0; i < r->nevents; ++i) {
        if (e->schedule->outer_events_only && r->calls[r->events[i].call].parent != BF_ROOT)
            continue;
        u->event_keys += r->events[i].nkeys;
        u->event_data += r->events[i].ndata;
    }
    u->messages = r->nmessages;
    for (i = 0; i < r->nmessages; ++i) u->payload_words += r->messages[i].count;
    r->fee_status = bf_fee_compute_at(e->schedule,&p->spec,u,&r->bill);
    if (r->fee_status != BF_FEE_OK) return BF_INVALID;
    if (!bounds_only && !balance(e,p,&low,&high)) return BF_LOCAL;
    r->fee_status = bf_fee_post_at(e->schedule,&p->spec,&r->bill,bounds_only ? NULL : &low,
                               bounds_only ? NULL : &high,recommended);
    if (r->fee_status == BF_FEE_OK) return BF_INCLUDED;
    if (r->fee_status == BF_FEE_BOUNDS || r->fee_status == BF_FEE_BALANCE) {
        /* The second bill prices the reverted transaction. Preserve the
         * original VM or fee error and the amounts before rollback. */
        if (!bf_failure(e)) {
            BfFailure *f = &e->failure;
            memset(f,0,sizeof *f);
            f->phase = BF_POSTCHECK;
            f->first_call = BF_ROOT;
            f->detail.call = CVM_NO_CALL;
            f->length = bf_fee_post_text(e->schedule,e->failure_text,r->fee_status,&p->spec,&r->bill,
                                         bounds_only ? NULL : &low,bounds_only ? NULL : &high);
            f->text = f->length ? e->failure_text : NULL;
        }
        return p->revertible ? BF_REVERTED : BF_REJECTED;
    }
    return BF_INVALID;
}

/* The handler can target an undeployed contract. This is a paid revert,
 * but there is no VM call. Describe the refused root directly so the same
 * formatter supplies the receipt commitment text as for nested calls. */
static void undeployed_handler(BfExecutor *e, const BfTx *t)
{
    CvmRequest q;
    CvmReceipt stopped;
    BfFailure *f = &e->failure;
    memset(&q,0,sizeof q);
    q.mode = CVM_EXECUTE;
    q.kind = CVM_L1_HANDLER;
    q.rules = &e->rules;
    memset(&stopped,0,sizeof stopped);
    stopped.status = CVM_ENDED;
    stopped.failure.reason = CVM_WHY_NO_CONTRACT;
    stopped.failure.call = CVM_NO_CALL;
    stopped.failure.refused.kind = CVM_L1_HANDLER;
    stopped.failure.refused.contract = t->sender;
    stopped.failure.refused.selector = t->selector;
    f->phase = BF_EXECUTE;
    f->status = stopped.status;
    f->first_call = BF_ROOT;
    f->detail = stopped.failure;
    f->length = bf_revert_text(e->failure_text,sizeof e->failure_text,e->worker,&q,&stopped,e->schedule->strip_frames);
    f->text = f->length ? e->failure_text : NULL;
}

/* The nonce and validation writes belong to the transaction. Only the
 * execute subtree rolls back on a paid revert, including a post-check
 * failure. A reader or VM fault never becomes a paid revert. */
static BfStatus execute(BfExecutor *e, Transaction *p)
{
    const BfTx *t;
    BfReceipt *r, saved;
    BfStatus s, check;
    BfFeeStatus reason;
    Felt recommended, adjusted;
    int post;
    size_t validated, kept;
    unsigned long remaining;
    r = &e->receipt;
    t = &e->input->tx;
    s = validate(e,p);
    if (s != BF_INCLUDED) return s;
    if (t->kind == BF_DECLARE) {
        s = declare_class(e);
        if (s != BF_INCLUDED) return s;
        if (!t->version) {
            /* Declare v0 has no fee transfer, even with a nonzero max fee. */
            r->phase = BF_POSTCHECK;
            r->fee_status = bf_fee_gas_at(e->schedule,&p->spec,&r->usage,&r->bill);
            return r->fee_status == BF_FEE_OK ? BF_INCLUDED : BF_INVALID;
        }
    }
    if (t->kind == BF_DECLARE || t->kind == BF_DEPLOY_ACCOUNT)
        return bill(e,p,&recommended);
    saved = *r;
    kept = e->used;
    remaining = p->remaining;
    validated = e->before_transfer && t->kind == BF_INVOKE ? bf_overlay_size(e->state) : 0;
execute_body:
    if (!bf_state_begin(e->state)) return BF_LOCAL;
    s = top(e,p,BF_EXECUTE,t->version ? e->execute : t->selector,t->calldata,t->calldata_len);
    /* Before committing the execute frame, validate the overlay in
     * first-touch order. If the first conflict came after validation,
     * the prefix is still exact, including its writes and reverted reads.
     * The ordered turn keeps the parent fixed through the one retry. */
    if (validated && e->before_transfer) {
        BfTurn turn = e->before_transfer(e->turn,validated);
        e->before_transfer = NULL;
        if (turn != BF_CURRENT) {
            if (!bf_state_rollback(e->state) || turn != BF_RETRY_EXECUTE ||
                !bf_overlay_discard_suffix(e->state,validated)) return BF_LOCAL;
            *r = saved;
            e->used = kept;
            p->remaining = remaining;
            e->fault = BF_INCLUDED;
            memset(&e->failure,0,sizeof e->failure);
            goto execute_body;
        }
    }
    post = s == BF_INCLUDED;
    if (post) s = bill(e,p,&recommended);
    if (s == BF_INCLUDED) {
        bf_state_commit(e->state);
        if (p->handler && BF_ZERO(&t->paid_fee_on_l1)) return BF_REJECTED;
        return s;
    }
    bf_state_rollback(e->state);
    if (s != BF_REVERTED) return s;
    if (!p->revertible) return BF_REJECTED;
    reason = r->fee_status;
    if (p->handler) {
        if (!bf_failure(e)) {
            Felt class_hash;
            if (!bf_state_get(e->state,BF_CLASS_HASH,&t->sender,NULL,&class_hash)) return BF_LOCAL;
            if (BF_ZERO(&class_hash)) undeployed_handler(e,t);
        }
        /* TransactionReceipt::reverted_l1_handler charges just the inbound
         * payload and OS overhead. The execution summary is empty, including
         * the calls and steps, even when the failure was a postcheck. */
        *r = saved;
    } else {
        r->nevents = saved.nevents;
        r->nmessages = saved.nmessages;
        r->nvisited = saved.nvisited;
        r->primitives = saved.primitives;
        saved.usage.reverted_sierra = r->usage.sierra-saved.usage.sierra;
        saved.usage.reverted_steps = e->steps_taken;
        r->usage = saved.usage;
    }
    check = bill(e,p,&adjusted);
    if (check != BF_INCLUDED && check != BF_REVERTED) return check;
    if (post) r->fee_status = reason;
    r->bill.fee = post ? recommended : adjusted;
    return BF_REVERTED;
}

static BfStatus transfer(BfExecutor *e, const Transaction *p)
{
    BfCall call;
    BfStatus status;
    Felt args[3];
    if (p->handler || BF_ZERO(&e->receipt.bill.fee)) return BF_INCLUDED;
    e->receipt.phase = BF_TRANSFER;
    memset(&call,0,sizeof call);
    call.kind = CVM_EXTERNAL;
    call.gas = 10000000000UL;
    call.steps = step_limit(e,p,BF_TRANSFER);
    call.selector = e->transfer;
    call.contract = p->token;
    call.caller = e->input->tx.sender;
    args[0] = e->block.sequencer;
    args[1] = e->receipt.bill.fee;
    args[2] = bf_zero;
    status = bf_invoke(e,call,args,3);
    return status == BF_REVERTED ? BF_REJECTED : status;
}

static BfStatus admit(BfExecutor *e)
{
    BfWeight next, cap;
    BfReceipt *r;
    BfStatus status;
    r = &e->receipt;
    next = e->weight;
    cap = e->limits.capacity;
#define TAKE(k,n) do { if ((n) > cap.k-next.k) return BF_FULL; next.k += (n); } while (0)
    TAKE(transactions,1);
    TAKE(events,r->nevents);
    TAKE(message_words,r->usage.payload_words);
    TAKE(steps,r->steps);
    TAKE(gas.l1,r->bill.gas.l1);
    TAKE(gas.l2,r->bill.gas.l2);
    TAKE(gas.data,r->bill.gas.data);
#undef TAKE
    if (e->limits.admit) {
        status = e->limits.admit(e->limits.admit_ctx,e->state,e->tx_depth,r);
        if (status != BF_INCLUDED)
            return status == BF_FULL || status == BF_REJECTED ? status : BF_LOCAL;
    }
    if (e->limits.bouncer) {
        status = bf_bouncer_try(e->limits.bouncer,e->state,e->tx_depth,e->schedule,r,
                                e->block.blob,e->resolve,e->ctx);
        if (status != BF_INCLUDED) return status == BF_REVERTED ? BF_LOCAL : status;
    }
    e->weight = next;
    return BF_INCLUDED;
}

/* Whether the transaction commits to no fee at all, as in TransactionInfo::enforce_fee.
 * Blockifier runs such a one without a check of its bounds or balance and without a
 * transfer. This folder cannot. */
static int no_fee(const BfTx *t)
{
    const BfGas *n = &t->bounds;
    const BfPrices *p = &t->max_prices;
    if (t->version < 3) return BF_ZERO(&t->max_fee);
    return (!n->l1 || BF_ZERO(&p->l1)) && (t->l1_only ||
           ((!n->l2 || (BF_ZERO(&p->l2) && !t->tip)) && (!n->data || BF_ZERO(&p->data))));
}

/* A valid envelope that a gateway refuses and Blockifier takes. So a new block with it
 * is not wrong, and only another executor can say what it gives. */
static int unusual(const BfTx *t)
{
    return t->version != 3 || t->l1_only || t->nonce_da_mode || t->fee_da_mode ||
           t->paymaster_data_len || t->account_deployment_data_len || no_fee(t);
}

/* No contract can be at the other addresses, so the validation there always fails. */
static int possible_sender(const BfTx *t)
{
    const unsigned long *a;
    a = t->sender.limb;
    if (t->kind != BF_INVOKE && t->kind != BF_DECLARE) return 1;
    /* ContractAddress::validate, 2 <= sender < 2^251 - 256. */
    if (!(a[1] | a[2] | a[3]) && a[0] < 2) return 0;
    return a[3] < 0x07ffffffffffffffUL ||
           (a[3] == 0x07ffffffffffffffUL &&
            (a[2] != ULONG_MAX || a[1] != ULONG_MAX || a[0] < ULONG_MAX-255UL));
}

/* Before account transactions there was no validation, nonce or fee
 * transfer. Deploy supplied its own class. Both forms execute in normal
 * mode, including constructor syscalls, and any failure rejects the tx. */
static BfStatus before_accounts(BfExecutor *e, const BfTx *t)
{
    BfCall call;
    BfStatus status;
    if (e->limits.bouncer) return BF_UNSUPPORTED;
    memset(&call,0,sizeof call);
    call.contract = t->sender;
    call.selector = t->selector;
    call.kind = CVM_EXTERNAL;
    call.gas = e->schedule->execute_gas;
    call.steps = e->schedule->execute_steps;
    e->receipt.usage.calldata = t->calldata_len;
    e->receipt.usage.signature = t->signature_len;
    if (t->kind == BF_DEPLOY) {
        e->receipt.phase = BF_CONSTRUCT;
        call.class_hash = t->class_hash;
        status = bf_deploy(e,call,t->calldata,t->calldata_len);
    } else {
        e->receipt.phase = BF_EXECUTE;
        status = bf_invoke(e,call,t->calldata,t->calldata_len);
    }
    return status == BF_REVERTED ? BF_REJECTED : status;
}

static BfStatus attempt(BfExecutor *e, BfMode mode, const Felt *expected)
{
    Transaction p;
    BfStatus status, s;
    const BfTx *t;
    int current = 0;
    t = &e->input->tx;
    if (t->query && mode != BF_QUERY) return BF_REJECTED;
    if (mode == BF_CANDIDATE && t->kind == BF_L1_HANDLER) {
        /* The caller authenticates the message on L1. Require payment
         * before any VM work, including a potential revert. The regular
         * hash check below validates the v0 envelope and L1 sender. */
        if (BF_ZERO(&t->paid_fee_on_l1)) return BF_REJECTED;
    } else if (mode == BF_CANDIDATE || mode == BF_PREFLIGHT) {
        if (t->kind == BF_L1_HANDLER || !possible_sender(t)) return BF_REJECTED;
        current = 1;
    }
    /* A transaction hash is not a proof. Only a replay-only handle may
     * consume facts from a previously authenticated block. */
    if (t->proof_facts_len && (!e->replay_only || t->l1_only)) return BF_UNSUPPORTED;
    if (t->proof_facts_len > e->limits.vm.cells) return BF_LIMIT;
    if (t->calldata_len > e->limits.vm.cells || t->signature_len > e->limits.vm.cells ||
        t->paymaster_data_len > e->limits.vm.cells ||
        t->account_deployment_data_len > e->limits.vm.cells) return BF_LIMIT;
    if (expected) {
        if (!bf_cached_matches_archive(&e->cache,expected,t,&e->block.chain_id,e->block.number))
            return BF_REJECTED;
        e->receipt.hash = *expected;
    } else if (!bf_cached_hash(&e->cache,&e->receipt.hash,t,&e->block.chain_id)) return BF_REJECTED;
    /* Only now is it known to be well formed. */
    if (current ? unusual(t) : mode == BF_REPLAY && t->version && t->kind != BF_DEPLOY && no_fee(t))
        return BF_UNSUPPORTED;
    if (t->kind == BF_DEPLOY || (t->kind == BF_INVOKE && !t->version && BF_ZERO(&t->max_fee))) {
        status = before_accounts(e,t);
        if (status != BF_INCLUDED) return status;
    } else {
        status = precheck(e,&p);
        if (status != BF_INCLUDED) return status;
        if (mode == BF_PREFLIGHT && t->kind == BF_INVOKE) {
            Felt recommended;
            status = validate(e,&p);
            if (status != BF_INCLUDED) return status;
            p.revertible = 0;
            return bill(e,&p,&recommended);
        }
        status = execute(e,&p);
        if (status != BF_INCLUDED && status != BF_REVERTED) return status;
        if (e->before_transfer && e->before_transfer(e->turn,0) != BF_CURRENT) return BF_LOCAL;
        s = transfer(e,&p);
        if (s != BF_INCLUDED) return s;
    }
    e->receipt.status = status;
    if (mode == BF_REPLAY || mode == BF_CANDIDATE) {
        e->receipt.phase = BF_CAPACITY;
        s = admit(e);
        if (s != BF_INCLUDED) return s;
    }
    return status;
}

static BfReceipt *start_attempt(BfExecutor *e, const BfInput *input)
{
    BfReceipt *r;
    e->active = 1;
    e->input = input;
    e->used = e->validation_steps = 0;
    e->tx_depth = bf_state_depth(e->state);
    e->fault = BF_INCLUDED;
    r = &e->receipt;
    memset(r,0,sizeof *r);
    r->calls = e->calls;
    r->events = e->events;
    r->messages = e->messages;
    r->visited = e->visited;
    return r;
}

static void clear_failure(BfExecutor *e)
{
    if (e && !e->active) {
        e->failure.status = CVM_RETURNED;
        e->failure.phase = BF_INPUT;
        e->failure.text = NULL;
    }
}

BfStatus bf_view(BfExecutor *e, const Felt *address, const Felt *selector,
                 const Felt *calldata, size_t count, BfReceipt *out)
{
    BfInput input;
    BfCall call;
    BfReceipt *r;
    BfStatus status;
    size_t i;
    clear_failure(e);
    if (!out) return BF_INVALID;
    memset(out,0,sizeof *out);
    out->status = BF_INVALID;
    if (!e || e->active || !address || address->limb[3] >> 59 ||
        !selector || !felt_valid(selector) || (count && !calldata)) return BF_INVALID;
    if (e->replay_only) return out->status = BF_UNSUPPORTED;
    if (count > e->limits.vm.cells || count > (size_t)-1/sizeof *calldata)
        return out->status = BF_LIMIT;
    for (i = 0; i < count; ++i)
        if (!felt_valid(calldata+i)) return BF_INVALID;
    if (!bf_state_begin(e->state)) return out->status = BF_LOCAL;
    /* CurrentTransactionInfo::create_default_unlimited, including the
     * L1 and L1 data prices of 1, L2 price of 0 and L2 DA modes. */
    memset(&input,0,sizeof input);
    input.tx.bounds.l2 = 10000000000UL;
    input.tx.max_prices.l1 = input.tx.max_prices.data = bf_one;
    input.tx.nonce_da_mode = input.tx.fee_da_mode = 1;
    memset(&call,0,sizeof call);
    call.contract = *address;
    call.selector = *selector;
    call.kind = CVM_EXTERNAL;
    call.gas = e->schedule->validate_gas;
    call.steps = e->schedule->validate_steps;
    r = start_attempt(e,&input);
    r->phase = BF_EXECUTE;
    e->view = 1;
    status = bf_invoke(e,call,calldata,count);
    e->view = e->active = 0;
    e->input = NULL;
    bf_state_rollback(e->state);
    if (status == BF_INCLUDED || status == BF_REVERTED) {
        *out = *r;
        out->usage.sierra = call.gas-r->calls[0].gas_left;
    } else {
        out->phase = r->phase;
        out->vm_error = r->vm_error;
    }
    return out->status = status;
}

static BfStatus execute_one(BfExecutor *e, const BfInput *input, BfMode mode,
                            const Felt *expected, BfReceipt *out)
{
    BfStatus s;
    BfReceipt *r;
    clear_failure(e);
    if (!out) return BF_INVALID;
    memset(out,0,sizeof *out);
    out->status = BF_INVALID;
    if (!e || !input || e->active || (unsigned)mode > BF_PREFLIGHT) return BF_INVALID;
    if (e->replay_only && (!expected || mode != BF_REPLAY))
        return out->status = BF_UNSUPPORTED;
    if (!bf_state_begin(e->state)) return out->status = BF_LOCAL;
    r = start_attempt(e,input);
    s = attempt(e,mode,expected);
    e->active = 0;
    e->input = NULL;
    if (s == BF_INCLUDED || s == BF_REVERTED) {
        if (mode == BF_QUERY || mode == BF_PREFLIGHT) bf_state_rollback(e->state);
        else bf_state_commit(e->state);
        *out = *r;
    } else {
        bf_state_rollback(e->state);
        out->phase = r->phase;
        out->fee_status = r->fee_status;
        out->vm_error = r->vm_error;
        out->steps = r->steps;
        out->syscalls = r->syscalls;
        out->hash = r->hash;
    }
    out->status = s;
    return s;
}

BfStatus bf_execute(BfExecutor *e, const BfInput *input, BfMode mode, BfReceipt *out)
{
    return execute_one(e,input,mode,NULL,out);
}

/* The failed attempt has left no write and no weight. The one here runs from the same
 * state and asks for the same values in the same order, only further. */
BfStatus bf_execute_large(BfExecutor *e, const BfInput *input, BfReceipt *out, BfExecutor **large)
{
    const BfFailure *f = &e->failure;
    BfLimits l = e->limits;
    BfStatus s;
    const size_t arrays = 6400, felts = 32768;
    l.vm = cvm_large_limits;
    /* Both many and long arrays would take 17 GB of address space for each depth. Long
     * ones are for the call that needed them. All others get six times as many. */
    if (input->tx.calldata_len < felts && !(f->status == CVM_UNSUPPORTED && f->detail.field &&
                                            !strcmp(f->detail.field,"limits.cells"))) {
        l.vm.segments = arrays;
        l.vm.cells = felts;
    }
    l.vm.bytes = e->large;
    l.calls = l.vm.calls;
    l.events = BF_MOST_EVENTS;
    l.messages = 16384;
    l.words = 1UL << 20;
    *large = create(BF_ABI_VERSION,e->cache.engine,e->state,e->resolve,e->ctx,&e->block,&l,NULL,0);
    if (!*large) return out->status = BF_LIMIT;
    (*large)->weight = e->weight;
    s = bf_execute(*large,input,BF_CANDIDATE,out);
    e->weight = (*large)->weight;
    return s;
}

BfStatus bf_replay(BfExecutor *e, const BfInput *input, const Felt *hash, BfReceipt *out)
{
    Felt expected;
    if (!hash) return execute_one(e,NULL,BF_REPLAY,NULL,out);
    expected = *hash;
    return execute_one(e,input,BF_REPLAY,&expected,out);
}

BfStatus bf_candidate(BfExecutor *e, const BfInput *inputs, size_t count,
                      BfSink sink, void *ctx, size_t *failed)
{
    return bf_candidate_with_reverts(e,inputs,count,sink,NULL,ctx,failed);
}

BfStatus bf_candidate_with_reverts(BfExecutor *e, const BfInput *inputs, size_t count,
                                   BfSink sink, BfRevertSink revert, void *ctx, size_t *failed)
{
    BfWeight prior;
    BfBouncer *b;
    BfExecutor *large;
    BfStatus s;
    BfReceipt receipt;
    size_t i;
    if (!failed) return BF_INVALID;
    *failed = 0;
    if (!e || e->active || (count && !inputs) || count > (size_t)-1/sizeof *inputs)
        return BF_INVALID;
    if (e->replay_only) return BF_UNSUPPORTED;
    prior = e->weight;
    b = e->limits.bouncer;
    if (!bf_state_begin(e->state)) return BF_LOCAL;
    if (b && !bf_bouncer_begin(b)) { bf_state_rollback(e->state); return BF_LOCAL; }
    for (i = 0; i < count; ++i) {
        large = NULL;
        s = bf_execute(e,inputs+i,BF_CANDIDATE,&receipt);
        if (s == BF_LIMIT && e->large) s = bf_execute_large(e,inputs+i,&receipt,&large);
        if (s != BF_INCLUDED && s != BF_REVERTED) {
            bf_destroy(large);
            *failed = i;
            bf_state_rollback(e->state);
            if (b) bf_bouncer_rollback(b);
            e->weight = prior;
            return s;
        }
        e->active = 1;
        if (sink) sink(ctx,i,&receipt);
        if (s == BF_REVERTED && revert) revert(ctx,i,bf_failure(large ? large : e));
        e->active = 0;
        bf_destroy(large);
    }
    bf_state_commit(e->state);
    if (b) bf_bouncer_commit(b);
    *failed = count;
    return BF_INCLUDED;
}
