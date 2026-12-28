/* One contract call on cairo-vm-c. The library decodes syscalls, charges them,
 * keeps the call stack and undoes failed calls. This file answers its questions
 * from the block state, says what its statuses mean for a transaction, and
 * copies its receipt. The mapping of statuses is in README.md. */
#include "execute_internal.h"
#include "constants.h"
#include "fee_internal.h"
#include <openssl/rand.h>
#include <stdlib.h>

#define LEN(a) (sizeof(a)/sizeof *(a))

const Felt bf_zero = {{0,0,0,0}}, bf_one = {{1,0,0,0}};
/* Blockifier entry_point.rs FAULTY_CLASS_HASH, refused under version zero. */
static const Felt blocked = {{0x88092cd306f3993fUL,0xd717e7bb9a92bb24UL,0xd53f53f214b81292UL,0x1a7820094feaf82UL}};

static Felt number(unsigned long n)
{
    Felt x;
    x = bf_zero;
    x.limb[0] = n;
    return x;
}

Felt *bf_words(BfExecutor *e, size_t count)
{
    if (count > e->limits.words-e->used) return NULL;
    e->used += count;
    return e->arena+e->used-count;
}

static const Felt *keep(BfExecutor *e, const Felt *from, size_t count)
{
    Felt *to;
    to = bf_words(e,count);
    if (to && count) memcpy(to,from,count*sizeof *to);
    return to;
}

void bf_rules(BfExecutor *e)
{
    CvmRules *r;
    CvmPrice *p;
    const BfSchedule *v = e->schedule;
    const BfSysRow *row;
    size_t i;
    r = &e->rules;
    memset(r,0,sizeof *r);
    r->syscall_prepaid = r->entry = 10000;
    r->steps_call_gas = 10000000000UL;
    r->builtins = v->builtins;
    for (i = 0; i < LEN(priced); ++i) {
        p = e->prices+i;
        row = &v->sys[priced[i]];
        p->base = row->unavailable ? CVM_NO_PRICE : row->debit+r->syscall_prepaid;
        p->item = row->debit_arg;
        if (priced[i] == BF_SYS_KECCAK) p->item = v->sys[BF_SYS_KECCAK_ROUND].debit;
        if (!p->item && (priced[i] == BF_SYS_DEPLOY || priced[i] == BF_SYS_META_TX_V0 ||
                        priced[i] == BF_SYS_SEND_MESSAGE_TO_L1)) p->item = CVM_FREE;
    }
    r->syscalls = e->prices;
    r->syscall_count = LEN(priced);
    r->max_depth = e->limits.depth;
    r->max_event_keys = v->max_keys;
    r->max_event_data = v->max_data;
    r->max_events = v->max_events;
    r->block_hash_lag = 10;
    r->validate_block_unit = v->block_unit;
    r->validate_time_unit = v->time_unit;
    r->call_execute = v->block_execute ? CVM_FORBIDDEN : CVM_ALLOWED;
    r->validate_deploy = v->block_validate_deploy ? CVM_FORBIDDEN : CVM_ALLOWED;
    r->any_l1_address = CVM_FORBIDDEN;
}

/* ---- Questions of the library ------------------------------------------- */

static int stop(BfExecutor *e, BfStatus fault)
{
    e->fault = fault;
    return fault == BF_LOCAL ? CVM_HOST_FAIL : CVM_HOST_CANNOT;
}

static int storage(void *ctx, const Felt *contract, const Felt *key, Felt *value)
{
    BfExecutor *e = ctx;
    return bf_state_get(e->state,BF_STORAGE,contract,key,value) ? CVM_HOST_OK : stop(e,BF_LOCAL);
}

static int class_hash(void *ctx, const Felt *contract, Felt *hash)
{
    BfExecutor *e = ctx;
    if (!bf_state_get(e->state,BF_CLASS_HASH,contract,NULL,hash)) return stop(e,BF_LOCAL);
    if (!BF_ZERO(hash)) {
        if (!keep(e,hash,1)) return stop(e,BF_LIMIT);
        ++e->nknown;
    }
    return CVM_HOST_OK;
}

static int contains(const Felt *set, size_t n, const Felt *x)
{
    size_t i;
    for (i = 0; i < n; ++i) if (BF_EQ(set+i,x)) return 1;
    return 0;
}

static BfStatus load(BfExecutor *e, const Felt *hash, CvmCode *code, int *legacy_root)
{
    BfClass cl;
    int legacy;
    memset(&cl,0,sizeof cl);
    if (e->resolve(e->ctx,hash,&cl) != 1) return BF_LOCAL;
    if (!cl.image) return BF_UNSUPPORTED;
    /* Replay does not own the modern bouncer's migration queue. */
    if (e->replay_only && e->schedule->migrate_hashes && cl.migrate)
        return BF_UNSUPPORTED;
    memset(code,0,sizeof *code);
    code->image = cl.image;
    legacy = cvm_class_legacy(cl.image);
    if (legacy_root) *legacy_root = legacy;
    code->metering = !legacy && cl.sierra && e->schedule->sierra ? CVM_BY_GAS : CVM_BY_STEPS;
    if (e->input->tx.tip <= V1_BOUND_MAX_TIP &&
        (legacy ? contains(v1_bound_accounts_cairo0,e->schedule->accounts[0],hash) :
                  contains(v1_bound_accounts_cairo1,e->schedule->accounts[1],hash)))
        code->shown |= CVM_SHOW_VERSION_1;
    if (!legacy && contains(data_gas_accounts,e->schedule->accounts[2],hash))
        code->shown |= CVM_SHOW_TWO_BOUNDS;
    return BF_INCLUDED;
}

/* The library asks this for calls, deployments and replacements alike. The class
 * of a contract in the state counts as declared. Every other one needs its flag. */
static int class_code(void *ctx, const Felt *hash, CvmCode *code)
{
    BfExecutor *e = ctx;
    BfStatus s;
    Felt declared;
    if (!e->input->tx.version && BF_EQ(hash,&blocked)) return stop(e,BF_UNSUPPORTED);
    if (!contains(e->known,e->nknown,hash)) {
        if (!bf_state_get(e->state,BF_DECLARED,hash,NULL,&declared)) return stop(e,BF_LOCAL);
        if (BF_ZERO(&declared)) return CVM_HOST_NONE;
    }
    s = load(e,hash,code,NULL);
    return s == BF_INCLUDED ? CVM_HOST_OK : stop(e,s);
}

static int block_hash(void *ctx, CvmWord height, Felt *hash)
{
    Felt key;
    key = number(height);
    return storage(ctx,&bf_one,&key,hash);
}

static int meta_tx(void *ctx, const CvmMetaTx *meta, CvmTxInfo *info)
{
    BfExecutor *e = ctx;
    BfTx t;
    memset(&t,0,sizeof t);
    t.kind = BF_INVOKE;
    t.query = info->version.limb[2];
    t.sender = meta->contract;
    t.selector = meta->selector;
    t.calldata = meta->args;
    t.calldata_len = meta->count;
    t.signature = meta->signature;
    t.signature_len = meta->signature_count;
    return bf_tx_hash(&info->hash,&t,&e->block.chain_id) ? CVM_HOST_OK : stop(e,BF_LOCAL);
}

static int secp(void *ctx, const CvmSecp *question, CvmSecpPoint *out)
{
    BfExecutor *e = ctx;
    int answer;
    answer = bf_secp(&e->curves,question,out);
    return answer == CVM_HOST_FAIL ? stop(e,BF_LOCAL) : answer;
}

/* ---- The request --------------------------------------------------------- */

static CvmBound bound(unsigned long name, unsigned long amount, Felt price)
{
    CvmBound b;
    b.resource = number(name);
    b.max_amount = number(amount);
    b.max_price = price;
    return b;
}

static void show(const BfExecutor *e, CvmTxInfo *info, CvmBound bounds[3])
{
    const BfTx *t;
    t = &e->input->tx;
    memset(info,0,sizeof *info);
    info->version = number(t->version);
    info->version.limb[2] = t->query;
    info->account = t->sender;
    info->max_fee = t->max_fee;
    info->signature = t->signature;
    info->signature_count = t->signature_len;
    info->hash = e->receipt.hash;
    info->chain_id = e->block.chain_id;
    info->nonce = t->nonce;
    if (t->version != 3 && !e->view) return;
    bounds[0] = bound(0x4c315f474153UL,t->bounds.l1,t->max_prices.l1);          /* L1_GAS */
    bounds[1] = bound(0x4c325f474153UL,t->bounds.l2,t->max_prices.l2);          /* L2_GAS */
    bounds[2] = bound(0x4c315f44415441UL,t->bounds.data,t->max_prices.data);    /* L1_DATA */
    info->bounds = bounds;
    info->bound_count = t->l1_only ? 2 : 3;
    info->tip = number(t->tip);
    info->paymaster = t->paymaster_data;
    info->paymaster_count = t->paymaster_data_len;
    info->nonce_da_mode = number(t->nonce_da_mode);
    info->fee_da_mode = number(t->fee_da_mode);
    info->deployment = t->account_deployment_data;
    info->deployment_count = t->account_deployment_data_len;
    info->proof_facts = t->proof_facts;
    info->proof_fact_count = t->proof_facts_len;
}

/* ---- The receipt ---------------------------------------------------------- */

/* What the status of a call means here. Only the first three are verdicts. */
static BfStatus judge(BfExecutor *e, const CvmReceipt *out)
{
    const CvmFailure *f;
    f = &out->failure;
    switch (out->status) {
    case CVM_RETURNED: return BF_INCLUDED;
    case CVM_PANICKED: return BF_REVERTED;
    case CVM_ENDED:
        /* Fifty is the depth of the protocol. A lower one is the caller's bound. */
        return f->reason == CVM_WHY_DEPTH && e->limits.depth < 50 ? BF_LIMIT : BF_REJECTED;
    case CVM_UNSUPPORTED:
        if (e->fault != BF_INCLUDED) return e->fault;
        if (f->reason == CVM_WHY_LIMIT) {
            e->receipt.vm_error = f->error;
            return f->field ? BF_LIMIT : BF_LOCAL;      /* no field: out of memory */
        }
        if (f->reason == CVM_WHY_HINT || f->reason == CVM_WHY_RETURN) {
            e->receipt.vm_error = f->error;
            return BF_VM_ERROR;
        }
        return BF_UNSUPPORTED;
    case CVM_HOST_FAILED: return BF_LOCAL;
    default: return BF_INVALID;
    }
}

/* Grow only on demand. All frame pointers refer to the fixed word arena.
 * Do not allocate or count Sierra memory holes on the compact path. */
static void *reserve(void *old, size_t *cap, size_t want, size_t size)
{
    size_t n;
    void *p;
    if (want <= *cap) return old;
    if (want > (size_t)-1/size/2) return NULL;
    n = 2*want;
    p = realloc(old,n*size);
    if (p) *cap = n;
    return p;
}

static BfStatus copy_detail(BfExecutor *e, const CvmReceipt *out, size_t base)
{
    size_t i, n;
    BfFrame *frames, *d;
    CvmAccess *log;
    const CvmCall *c;
    if (out->access_count > e->limits.words-e->naccess) return BF_LIMIT;
    n = e->naccess+out->access_count;
    log = reserve(e->accesses,&e->access_cap,n,sizeof *log);
    if (n && !log) return BF_LOCAL;
    e->accesses = log;
    for (i = 0; i < out->access_count; ++i) {
        CvmAccess *a = log+e->naccess++;
        *a = out->accesses[i];
        if (a->call >= out->calls) return BF_UNSUPPORTED;
        a->call += base;
    }
    frames = reserve(e->frames,&e->frame_cap,base+out->calls,sizeof *frames);
    if (base+out->calls && !frames) return BF_LOCAL;
    e->frames = frames;
    for (i = 0; i < out->calls; ++i) {
        c = cvm_call_at(e->worker,i);
        d = frames+base+i;
        if (c->own.builtin_count != LEN(d->own.builtins) ||
            c->own.syscall_count > LEN(d->sys)) return BF_UNSUPPORTED;
        d->count = c->count;
        d->args = keep(e,c->args,c->count);
        if (!d->args) return BF_LIMIT;
        d->initial_gas = c->gas_given;
        d->via = c->parent == CVM_NO_CALL ? 0 : c->via;
        d->undone = c->undone;
        d->panicked = c->status == CVM_PANICKED;
        d->own.steps = c->own.steps;
        d->own.holes = c->own.holes;
        d->own.blake = c->own.blakes;
        memcpy(d->own.builtins,c->own.builtins,sizeof d->own.builtins);
        d->nsys = c->own.syscall_count;
        memcpy(d->sys,c->own.syscalls,d->nsys*sizeof *d->sys);
        memset(d->sys+d->nsys,0,(LEN(d->sys)-d->nsys)*sizeof *d->sys);
    }
    return BF_INCLUDED;
}

static int copy_calls(BfExecutor *e, const CvmReceipt *out)
{
    BfReceipt *r;
    const CvmCall *from;
    BfCall *to;
    size_t i, k, base;
    r = &e->receipt;
    base = r->ncalls;
    if (out->calls > e->limits.calls-base) return 0;
    for (i = 0; i < out->calls; ++i) {
        from = cvm_call_at(e->worker,i);
        to = e->calls+r->ncalls++;
        memset(to,0,sizeof *to);
        to->caller = from->caller;
        to->contract = from->contract;
        to->selector = from->kind == CVM_CONSTRUCTOR ? e->constructor : from->selector;
        to->class_hash = from->class_hash;
        to->kind = from->kind;
        to->gas = from->gas_given;
        to->gas_left = from->gas_given-from->gas_used;
        to->parent = from->parent == CVM_NO_CALL ? BF_ROOT : base+from->parent;
        to->steps = from->own.steps;
        to->count = from->result_count;
        to->result = keep(e,from->result,from->result_count);
        if (!to->result) return 0;
        to->phase = r->phase;
        to->failed = from->status != CVM_RETURNED;
        to->delegate = from->parent != CVM_NO_CALL &&
            (from->via == CVM_SYS_LIBRARY_CALL || from->via == CVM_SYS_DELEGATE_CALL ||
             from->via == CVM_SYS_DELEGATE_L1_HANDLER || from->via == CVM_SYS_LIBRARY_CALL_L1_HANDLER);
        to->sierra = from->metering == CVM_BY_GAS;
        r->steps += to->steps;
        for (k = 0; k < from->own.syscall_count; ++k) r->syscalls += from->own.syscalls[k].count;
    }
    return 1;
}

/* A failed call has changed nothing, but its first write to a slot has read it.
 * The Starknet OS needs that value, so ask for it too. */
static BfStatus copy_accesses(BfExecutor *e, const CvmReceipt *out)
{
    BfReceipt *r;
    BfVisited *visit;
    const CvmAccess *a;
    BfSpace space;
    const Felt *key;
    Felt old;
    size_t i;
    r = &e->receipt;
    for (i = 0; i < out->access_count; ++i) {
        a = out->accesses+i;
        if (a->kind == CVM_ACCESS_READ || a->kind == CVM_ACCESS_WRITE) {
            if (r->nvisited == e->limits.words) return BF_LIMIT;
            visit = e->visited+r->nvisited++;
            visit->address = a->contract;
            visit->key = a->key;
        }
        if (a->kind != CVM_ACCESS_WRITE && a->kind != CVM_ACCESS_DEPLOY &&
            a->kind != CVM_ACCESS_REPLACE) {
            if (a->apply) return BF_UNSUPPORTED;
            continue;
        }
        space = a->kind == CVM_ACCESS_WRITE ? BF_STORAGE : BF_CLASS_HASH;
        key = a->kind == CVM_ACCESS_WRITE ? &a->key : NULL;
        if (a->apply ? !bf_state_set(e->state,space,&a->contract,key,&a->value) :
                       !bf_state_get(e->state,space,&a->contract,key,&old)) return BF_LOCAL;
    }
    return BF_INCLUDED;
}

static int copy_logs(BfExecutor *e, const CvmReceipt *out, size_t base)
{
    BfReceipt *r;
    BfEvent *event;
    BfMessage *message;
    size_t i;
    r = &e->receipt;
    if (out->event_count > e->limits.events-r->nevents ||
        out->message_count > e->limits.messages-r->nmessages) return 0;
    for (i = 0; i < out->event_count; ++i) {
        event = e->events+r->nevents++;
        event->contract = out->events[i].contract;
        event->call = base+out->events[i].call;
        event->nkeys = out->events[i].key_count;
        event->ndata = out->events[i].data_count;
        event->keys = keep(e,out->events[i].keys,event->nkeys);
        event->data = keep(e,out->events[i].data,event->ndata);
        if (!event->keys || !event->data) return 0;
    }
    for (i = 0; i < out->message_count; ++i) {
        message = e->messages+r->nmessages++;
        message->from = out->messages[i].contract;
        message->to = out->messages[i].to;
        message->call = base+out->messages[i].call;
        message->count = out->messages[i].count;
        message->payload = keep(e,out->messages[i].payload,message->count);
        if (!message->payload) return 0;
    }
    return 1;
}

/* What the Starknet OS adds for the syscalls of a run. The library counts the
 * rounds of Keccak as items. The per-frame base charge is added separately. */
static void add_syscalls(const BfSchedule *v, BfVmUsage *total, const CvmResources *run)
{
    const BfSysRow *row;
    BfSyscall op;
    unsigned long count, items;
    size_t i;
    for (i = 0; i < run->syscall_count; ++i) {
        count = run->syscalls[i].count;
        if (!count) continue;
        op = i < LEN(priced) ? priced[i] : deprecated[i-LEN(priced)];
        items = run->syscalls[i].items;
        if (op == BF_SYS_KECCAK) {
            op = BF_SYS_KECCAK_ROUND;
            count = items;
            items = 0;
        }
        if (!count) continue;
        row = &v->sys[op];
        total->steps += count*row->steps + items*row->steps_arg;
        total->holes += count*row->holes;
        total->builtins[CVM_RANGE128] += count*row->range;
        total->builtins[CVM_PEDERSEN] += count*row->pedersen + items*row->pedersen_arg;
        total->builtins[CVM_BITWISE] += count*row->bitwise;
        total->builtins[CVM_KECCAK] += count*row->keccak;
    }
}

/* Counts stay far below 2^64: the worker bounds the steps of a call. */
static BfStatus add_resources(BfExecutor *e, const CvmReceipt *out)
{
    BfVmUsage *vm, *all;
    size_t i, before;
    all = &e->receipt.primitives;
    vm = &e->receipt.usage.vm;
    if (out->total.builtin_count > LEN(vm->builtins) ||
        out->total.syscall_count > CVM_SYS_WITH_LEGACY ||
        out->by_steps.syscall_count > CVM_SYS_WITH_LEGACY) return BF_UNSUPPORTED;
    before = vm->steps;
    vm->steps += out->by_steps.steps;
    vm->holes += out->by_steps.holes;
    vm->blake += out->by_steps.blakes;
    add_syscalls(e->schedule,vm,&out->by_steps);
    /* The OS charges a single base per usage map containing Keccak.
     * One map belongs to one frame, even with multiple successful requests. */
    if (out->total.syscalls[CVM_SYS_KECCAK].count) {
        for (i = 0; i < out->calls; ++i) {
            const CvmCall *frame = cvm_call_at(e->worker,i);
            if (!frame->own.syscalls[CVM_SYS_KECCAK].count) continue;
            if (frame->metering == CVM_BY_STEPS) bf_fee_syscall_at(e->schedule,vm,BF_SYS_KECCAK,0,NULL);
            bf_fee_syscall_at(e->schedule,all,BF_SYS_KECCAK,0,NULL);
        }
    }
    if (e->validating) e->validation_steps += vm->steps-before;
    all->blake += out->total.blakes;
    add_syscalls(e->schedule,all,&out->total);
    for (i = 0; i < out->total.builtin_count; ++i) {
        unsigned long factor = i == CVM_ARENA && e->schedule->arena_cells ? 3 : 1;
        all->builtins[i] += factor*out->total.builtins[i];
        /* Before 0.13.2 arena instances were priced as three cells. */
        if (i == CVM_ARENA) vm->steps += 10*factor*out->by_steps.builtins[i];
        else vm->builtins[i] += out->by_steps.builtins[i];
    }
    return BF_INCLUDED;
}

/* A faulty class below MetaTxV0 is refused there, although it may run in the
 * version 3 transaction around it. The library asks for a class only once. */
static int blocked_below_meta(const BfExecutor *e)
{
    const CvmCall *c, *up;
    size_t i;
    for (i = 0; (c = cvm_call_at(e->worker,i)) != NULL; ++i) {
        if (!BF_EQ(&c->class_hash,&blocked)) continue;
        for (up = c; up->parent != CVM_NO_CALL; up = cvm_call_at(e->worker,up->parent))
            if (up->via == CVM_SYS_META_TX_V0) return 1;
    }
    return 0;
}

const BfFailure *bf_failure(const BfExecutor *e)
{
    return e && (e->failure.text || e->failure.status != CVM_RETURNED || e->failure.phase == BF_POSTCHECK ||
                 e->failure.phase == BF_VALIDATE)
        ? &e->failure : NULL;
}

/* The next request (often a fee transfer) invalidates the VM call records.
 * Format now, while the full stack and the refused target are available. */
static void remember_failure(BfExecutor *e, const CvmRequest *q, const CvmReceipt *out)
{
    BfFailure *f = &e->failure;
    f->phase = e->receipt.phase;
    f->status = out->status;
    f->first_call = e->receipt.ncalls;
    f->detail = out->failure;
    if (f->phase == BF_VALIDATE && out->status == CVM_PANICKED)
        f->length = bf_validation_text(e->failure_text,sizeof e->failure_text,
                                       e->worker,e->legacy_root);
    else f->length = bf_revert_text(e->failure_text,sizeof e->failure_text,e->worker,q,out,e->schedule->strip_frames);
    f->text = f->length ? e->failure_text : NULL;
}

static BfStatus collect(BfExecutor *e, const CvmReceipt *out)
{
    BfStatus status, s;
    size_t base;
    status = judge(e,out);
    if (status != BF_INCLUDED && status != BF_REVERTED && status != BF_REJECTED) return status;
    if (blocked_below_meta(e)) return BF_UNSUPPORTED;
    base = e->receipt.ncalls;
    if (!copy_calls(e,out)) return BF_LIMIT;
    if (e->scratch && e->scratch->full) {
        s = copy_detail(e,out,base);
        if (s != BF_INCLUDED) return s;
    }
    if (status == BF_REJECTED) {
        e->gas_left = out->failure.gas_left;
        e->steps_taken = out->failure.steps;
        s = copy_accesses(e,out);
        return s == BF_INCLUDED ? status : s;
    }
    e->gas_left = out->gas_left;
    e->steps_taken = out->by_steps.steps;
    s = copy_accesses(e,out);
    if (s == BF_INCLUDED && !copy_logs(e,out,base)) s = BF_LIMIT;
    /* Blockifier leaves the fee transfer out of all resources. */
    if (s == BF_INCLUDED && e->receipt.phase != BF_TRANSFER) s = add_resources(e,out);
    return s == BF_INCLUDED ? status : s;
}

BfStatus bf_invoke(BfExecutor *e, BfCall call, const Felt *args, size_t count)
{
    CvmCallbacks host;
    CvmRequest q;
    CvmReceipt out;
    CvmBlockInfo block;
    CvmTxInfo tx;
    CvmBound bounds[3];
    BfReceipt *r;
    BfStatus status;
    Felt compiled;
    size_t i, base;
    r = &e->receipt;
    e->gas_left = call.gas;
    e->steps_taken = 0;
    if (!bf_state_get(e->state,BF_CLASS_HASH,&call.contract,NULL,&call.class_hash)) return BF_LOCAL;
    if (BF_ZERO(&call.class_hash)) return BF_REJECTED;
    if (!e->input->tx.version && BF_EQ(&call.class_hash,&blocked)) return BF_REJECTED;
    memset(&q,0,sizeof q);
    status = load(e,&call.class_hash,&q.code,&e->legacy_root);
    if (status != BF_INCLUDED) return status;
    if (!e->legacy_root && (e->input->tx.kind == BF_DEPLOY ||
        (e->input->tx.kind == BF_INVOKE && !e->input->tx.version && BF_ZERO(&e->input->tx.max_fee))))
        return BF_REJECTED;
    /* Random points of a contract and the order of its dictionaries come from
     * this seed, so nobody may predict it. Neither shows in a receipt. */
    if (RAND_bytes(q.seed,sizeof q.seed) != 1) return BF_LOCAL;
    memset(&host,0,sizeof host);
    host.context = e;
    host.storage = storage;
    host.class_hash = class_hash;
    host.class_code = class_code;
    host.block_hash = block_hash;
    host.deploy_address = cvm_deploy_address;
    host.meta_tx = meta_tx;
    host.secp = secp;
    block.number = e->block.number;
    block.timestamp = e->block.timestamp;
    block.sequencer = e->block.sequencer;
    q.rules = &e->rules;
    if (!e->schedule->enable_reverts) q.flags |= CVM_ABORT_INNER_FAILURE;
    q.host = &host;
    q.class_hash = call.class_hash;
    q.mode = e->validating ? CVM_VALIDATE : CVM_EXECUTE;
    q.kind = call.kind;
    q.selector = call.selector;
    q.caller = call.caller;
    q.contract = call.contract;
    q.args = args;
    q.count = count;
    /* An allowance that is used up is a verdict, but a zero in the request is
     * none. One is too little for an entry point and for a second step. */
    q.gas = call.gas ? call.gas : 1;
    q.steps = call.steps ? call.steps : 1;
    q.block = &block;
    if (!BF_ZERO(&e->block.chain_id)) {
        show(e,&tx,bounds);
        q.tx = &tx;
    }
    e->known = e->arena+e->used;
    e->nknown = 0;
    base = r->ncalls;
    cvm_worker_call(e->worker,&q,&out);
    /* Calls with many array arguments can exhaust 128 segments (e.g.
     * mainnet 20061022/2). Retry once before any receipt is collected.
     * VM writes are private. Restore the only host scratch changed by
     * class lookups. An explicit bf_create limit must always be honored. */
    if (out.status == CVM_UNSUPPORTED && e->grow && e->fault == BF_INCLUDED &&
        out.failure.reason == CVM_WHY_LIMIT && out.failure.field &&
        !strcmp(out.failure.field,"limits.segments")) {
        CvmWorker *larger;
        CvmLimits limits = e->limits.vm;
        limits.segments = 512;
        limits.bytes = 1UL << 34;
        if (cvm_worker_create(e->grow,&limits,&larger)) return BF_LOCAL;
        cvm_worker_destroy(e->worker);
        e->worker = larger;
        e->grow = NULL;
        e->used = (size_t)(e->known-e->arena);
        e->nknown = 0;
        cvm_worker_call(e->worker,&q,&out);
    }
    if (out.status != CVM_RETURNED) remember_failure(e,&q,&out);
    e->used = (size_t)(e->known-e->arena);
    status = collect(e,&out);
    if (status != BF_INCLUDED && status != BF_REVERTED && status != BF_REJECTED) return status;
    e->gas_left = BF_MIN(e->gas_left,call.gas);
    e->steps_taken = BF_MIN(e->steps_taken,call.steps);
    if (r->ncalls != base) {
        e->calls[base].gas = call.gas;
        e->calls[base].gas_left = e->gas_left;
    }
    /* Each class that ran is an initial read of the OS, even when the payload
     * never asks for it. */
    for (i = base; i < r->ncalls; ++i)
        if (!bf_state_get(e->state,BF_COMPILED_HASH,&e->calls[i].class_hash,NULL,&compiled))
            return BF_LOCAL;
    return status;
}

BfStatus bf_deploy(BfExecutor *e, BfCall call, const Felt *args, size_t count)
{
    Felt old, declared;
    if (!bf_state_get(e->state,BF_CLASS_HASH,&call.contract,NULL,&old)) return BF_LOCAL;
    if (!BF_ZERO(&old) || BF_ZERO(&call.class_hash) || BF_ZERO(&call.contract)) return BF_REJECTED;
    if (e->input->tx.kind != BF_DEPLOY) {
        if (!bf_state_get(e->state,BF_DECLARED,&call.class_hash,NULL,&declared)) return BF_LOCAL;
        if (BF_ZERO(&declared)) return BF_REJECTED;
    }
    if (!bf_state_set(e->state,BF_CLASS_HASH,&call.contract,NULL,&call.class_hash)) return BF_LOCAL;
    call.kind = CVM_CONSTRUCTOR;
    call.selector = e->constructor;
    return bf_invoke(e,call,args,count);
}
