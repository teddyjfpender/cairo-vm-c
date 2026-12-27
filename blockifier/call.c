/* Resolve against current state. Workers cache immutable class/entry
 * identities, never results, nonces or state reads. */
#include "execute_internal.h"
#include "crypto.h"
#include "internal.h"
#include <stdlib.h>
#include <openssl/rand.h>

const Felt bf_zero = {{0,0,0,0}}, bf_one = {{1,0,0,0}};

Felt *bf_words(BfExecutor *e, size_t count)
{
    if (count > e->limits.words-e->used) return NULL;
    e->used += count;
    return e->arena+e->used-count;
}

static BfWorker *acquire(BfExecutor *e, const CvmClass *image, const CvmEntry *entry)
{
    BfWorker *slot, *p;
    size_t i, n;
    n = e->limits.workers;
    slot = NULL;
    for (i = 0; i < n; ++i) {
        p = e->pool+i;
        if (p->busy) continue;
        if (p->image == image && p->entry == entry) return p;
        if (!p->worker) { slot = p; break; }
    }
    if (!slot) {
        for (i = 0; i < n; ++i) {
            p = e->pool + e->evict++ % n;
            if (!p->busy) { slot = p; break; }
        }
    }
    if (!slot) return NULL;
    cvm_worker_destroy(slot->worker);
    slot->worker = NULL;
    slot->image = NULL;
    slot->entry = NULL;
    if (!slot->sizes) {
        slot->sizes = calloc(e->limits.vm.segments,sizeof *slot->sizes);
        if (!slot->sizes) return NULL;
    }
    if (cvm_worker_create(image,entry->kind,&entry->selector,CVM_PROFILE_LEAF,
                          &e->limits.vm,&slot->worker)) return NULL;
    slot->image = image;
    slot->entry = entry;
    return slot;
}

static CvmError check_segments(void *ctx, const CvmWitness *w)
{
    static const size_t width[] = {1,1,1,1,5,3,6,7,16,3,2,7,7};
    BfFrame *f;
    size_t i;
    CvmBuiltin b;
    f = ctx;
    if (f->e->receipt.phase != BF_TRANSFER)
        f->e->receipt.primitives.blake += w->memory->blake_instances;
    for (i = 0; i < w->segments; ++i) {
        b = w->memory->segments[i].builtin;
        if (f->sizes[i] && cvm_size(w->memory,(long)i) != f->sizes[i]-1)
            return CVM_HINT;
        if (b && f->e->receipt.phase != BF_TRANSFER)
            f->e->receipt.primitives.builtins[b] += cvm_size(w->memory,(long)i)/width[b]
                                                  - (b == CVM_ARENA);
    }
    if (f->e->calls[f->call].sierra || f->e->receipt.phase == BF_TRANSFER) return CVM_OK;
    return bf_measure(w->memory,f->initial,w->steps,f->sizes,&f->e->receipt.usage.vm);
}

/* Generate public RandomEcPoint hints only when requested by the
 * program. Match the Cairo runner's 31-byte sampler. Entropy failures
 * are local faults. Explicit witness tapes stay strict and never refill. */
static int sample_point(void *ctx, Felt *xy)
{
    BfFrame *f;
    unsigned char bytes[31];
    size_t i, tries;
    f = ctx;
    for (tries = 0; tries < 128; ++tries) {
        if (RAND_bytes(bytes,sizeof bytes) != 1) break;
        xy[0] = bf_zero;
        for (i = 0; i < sizeof bytes; ++i)
            xy[0].limb[i/8] |= (unsigned long)bytes[i] << (8*(i%8));
        if (cvm_curve_y(xy+1,xy)) return 1;
    }
    f->e->fault = BF_LOCAL;
    return 0;
}

static BfStatus run(BfExecutor *e, size_t at, const CvmClass *image,
                    const CvmEntry *entry, const Felt *args, size_t count)
{
    CvmRequest request;
    CvmReceipt output;
    CvmError err;
    BfFrame f;
    BfWorker *w;
    BfCall *call;
    Felt *data;
    size_t i, remaining, limit;
    call = e->calls+at;
    w = acquire(e,image,entry);
    if (!w) return BF_LIMIT;
    memset(&f,0,sizeof f);
    f.e = e;
    f.call = at;
    f.dispatch.host.syscall = bf_syscall;
    f.dispatch.sample_point = sample_point;
    f.dispatch.host.context = &f;
    f.initial.pc.off = entry->pc;
    f.initial.ap = f.initial.fp = entry->count+6;
    f.sizes = w->sizes;
    memset(f.sizes,0,e->limits.vm.segments*sizeof *f.sizes);
    f.sizes[entry->count+2] = 8;
    f.sizes[entry->count+4] = count+1;
    memset(&request,0,sizeof request);
    request.caller = call->caller;
    request.contract = call->contract;
    request.gas = call->sierra ? call->gas : 10000000000UL;
    request.points = e->input->points;
    request.pairs = e->input->pairs;
    limit = e->limits.vm.steps;
    if (e->view) limit = BF_MIN(limit,1000000UL);
    remaining = limit-e->receipt.steps;
    if (e->validating) remaining = BF_MIN(remaining,1000000UL-e->validation_steps);
    request.steps = remaining;
    request.args = args;
    request.count = count;
    w->busy = 1;
    ++e->depth;
    err = cvm_worker_dispatch(w->worker,&request,&output,&f.dispatch);
    --e->depth;
    w->busy = 0;
    if (!err) err = cvm_witness_export(w->worker,check_segments,&f);
    bf_crypto_free(&f);
    call->steps = output.steps;
    if (output.steps > limit-e->receipt.steps ||
        (e->validating && output.steps > 1000000UL-e->validation_steps)) return BF_LIMIT;
    e->receipt.steps += output.steps;
    if (e->validating) e->validation_steps += output.steps;
    if (err) {
        if (e->fault != BF_INCLUDED) return e->fault;
        e->receipt.vm_error = err;
        return err == CVM_LIMIT ? BF_LIMIT : BF_VM_ERROR;
    }
    call->count = output.result.end.off-output.result.begin.off;
    data = bf_words(e,call->count);
    if (!data) return BF_LIMIT;
    call->result = data;
    for (i = 0; i < call->count; ++i)
        if (cvm_result_word(w->worker,i,data+i)) return BF_VM_ERROR;
    call->gas_left = call->sierra ? output.gas_left : call->gas;
    call->failed = output.panicked;
    return output.panicked ? BF_REVERTED : BF_INCLUDED;
}

BfStatus bf_invoke(BfExecutor *e, BfCall call, const Felt *args, size_t count)
{
    /* Blockifier entry_point.rs FAULTY_CLASS_HASH. Check the resolved
     * class for every frame of a version zero transaction. */
    static const Felt blocked = {{0x88092cd306f3993fUL,0xd717e7bb9a92bb24UL,0xd53f53f214b81292UL,0x1a7820094feaf82UL}};
    static const Felt missing = {{0x4f545f464f554e44UL,0x59504f494e545f4eUL,0x454e5452UL,0}};
    static const Felt exhausted = {{0x74206f6620676173UL,0x4f75UL,0,0}};
    BfClass cl;
    BfReceipt *r;
    BfStatus status;
    const CvmEntry *entries, *entry;
    Felt hash, declared;
    size_t i, total, at, ev, msg;
    r = &e->receipt;
    if (e->depth >= e->limits.depth || r->ncalls == e->limits.calls) return BF_LIMIT;
    if (!bf_state_get(e->state,BF_CLASS_HASH,&call.contract,NULL,&hash)) return BF_LOCAL;
    if (BF_ZERO(&hash)) return BF_REJECTED;
    if (!call.delegate) call.class_hash = hash;
    else {
        if (!bf_state_get(e->state,BF_DECLARED,&call.class_hash,NULL,&declared)) return BF_LOCAL;
        if (BF_ZERO(&declared)) return BF_REJECTED;
    }
    if (!e->input->tx.version && BF_EQ(&call.class_hash,&blocked)) return BF_REJECTED;
    if (!e->resolve(e->ctx,&call.class_hash,&cl)) return BF_LOCAL;
    if (!cl.image) return BF_UNSUPPORTED;
    /* A resolved class causes an OS initial read even when the payload
     * never calls GetClassHashAt or writes a declaration. */
    if (!bf_state_get(e->state,BF_COMPILED_HASH,&call.class_hash,NULL,&declared))
        return BF_LOCAL;
    call.sierra = cl.sierra && (call.parent == BF_ROOT || e->calls[call.parent].sierra);
    call.phase = r->phase;
    call.gas_left = call.gas;
    entries = cvm_class_entries(cl.image,&total);
    entry = NULL;
    for (i = 0; i < total; ++i)
        if (call.kind == entries[i].kind && BF_EQ(&call.selector,&entries[i].selector)) {
            entry = entries+i;
            break;
        }
    at = r->ncalls++;
    e->calls[at] = call;
    if (!entry && call.kind == CVM_CONSTRUCTOR)
        return count ? BF_REJECTED : BF_INCLUDED;
    if (!entry || (call.sierra && call.gas < CVM_PRECHARGE)) {
        e->calls[at].result = entry ? &exhausted : &missing;
        e->calls[at].count = e->calls[at].failed = 1;
        return BF_REVERTED;
    }
    ev = r->nevents;
    msg = r->nmessages;
    if (!bf_state_begin(e->state)) return BF_LOCAL;
    status = run(e,at,cl.image,entry,args,count);
    if (status == BF_INCLUDED) bf_state_commit(e->state);
    else {
        bf_state_rollback(e->state);
        r->nevents = ev;
        r->nmessages = msg;
    }
    return status;
}

BfStatus bf_deploy(BfExecutor *e, BfCall call, const Felt *args, size_t count)
{
    Felt old, declared;
    BfStatus s;
    if (!bf_state_get(e->state,BF_CLASS_HASH,&call.contract,NULL,&old) ||
        !bf_state_get(e->state,BF_DECLARED,&call.class_hash,NULL,&declared)) return BF_LOCAL;
    if (!BF_ZERO(&old) || BF_ZERO(&declared) || BF_ZERO(&call.contract)) return BF_REJECTED;
    if (!bf_state_begin(e->state)) return BF_LOCAL;
    call.kind = CVM_CONSTRUCTOR;
    call.selector = e->constructor;
    s = BF_LOCAL;
    if (bf_state_set(e->state,BF_CLASS_HASH,&call.contract,NULL,&call.class_hash))
        s = bf_invoke(e,call,args,count);
    if (s == BF_INCLUDED) bf_state_commit(e->state);
    else bf_state_rollback(e->state);
    return s;
}
