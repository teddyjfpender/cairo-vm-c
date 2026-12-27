#include "execute_internal.h"
#include "internal.h"
#include "crypto.h"
#include "constants.h"

#define LEN(a) (sizeof(a)/sizeof *(a))

static CvmValue number(CvmWord n)
{
    CvmValue x = { CVM_FELT, {{{0,0,0,0}}} };
    x.as.f.limb[0] = n;
    return x;
}

static CvmValue field(Felt v)
{
    CvmValue x;
    x.kind = CVM_FELT;
    x.as.f = v;
    return x;
}

static CvmValue ptr(size_t seg, size_t off)
{
    CvmValue x = { CVM_PTR, {{{0,0,0,0}}} };
    x.as.p.seg = (long)seg;
    x.as.p.off = off;
    return x;
}

static int word(CvmValue x)
{
    return x.kind == CVM_FELT && FITS_WORD(x.as.f);
}

static CvmError stop(BfFrame *f, BfStatus s)
{
    f->e->fault = s;
    return CVM_HINT;
}

static CvmError length(const Cvm *v, const CvmValue *p, size_t *n)
{
    CvmAddr a, b;
    if (p[0].kind != CVM_PTR || p[1].kind != CVM_PTR) return CVM_HINT;
    a = p[0].as.p;
    b = p[1].as.p;
    if ((size_t)a.seg >= v->count || a.seg != b.seg ||
        b.off < a.off || b.off > cvm_size(v,a.seg)) return CVM_ADDRESS;
    *n = b.off-a.off;
    return CVM_OK;
}

static CvmError span(BfFrame *f, Cvm *v, const CvmValue *p,
                     const Felt **data, size_t *n)
{
    size_t i;
    CvmValue x;
    CvmAddr a;
    Felt *out;
    TRY(length(v,p,n));
    out = bf_words(f->e,*n);
    if (!out) return CVM_LIMIT;
    a = p->as.p;
    for (i = 0; i < *n; ++i, ++a.off) {
        x = cvm_read(v,a);
        if (x.kind != CVM_FELT) return CVM_HINT;
        out[i] = x.as.f;
    }
    *data = out;
    return CVM_OK;
}

/* Record exact length, including for empty read-only segments. */
static CvmError segment(BfFrame *f, Cvm *v, const Felt *data,
                        const CvmValue *cells, size_t n, CvmValue *p)
{
    CvmAddr a;
    size_t s;
    s = f->dispatch.host.next_segment++;
    if (s >= v->count || cvm_size(v,(long)s)) return CVM_LIMIT;
    p[0] = ptr(s,0);
    p[1] = ptr(s,n);
    f->sizes[s] = n+1;
    for (a = p->as.p; a.off < n; ++a.off)
        TRY(cvm_write(v,a,cells ? cells[a.off] : field(data[a.off])));
    return CVM_OK;
}

static CvmError failure(BfFrame *f, Cvm *v, CvmValue *out, size_t *n, const char *msg)
{
    Felt code;
    if (!felt_parse(&code,msg)) return CVM_HINT;
    *n = 4;
    out[1] = number(1);
    return segment(f,v,&code,NULL,1,out+2);
}

static int contains(const Felt *set, size_t n, const Felt *x)
{
    size_t i;
    for (i = 0; i < n; ++i) if (BF_EQ(set+i,x)) return 1;
    return 0;
}

static CvmError info(BfFrame *f, Cvm *v, CvmValue *out)
{
    CvmValue tx[19], block[3], context[5], p[2], bounds[9];
    BfExecutor *e;
    const BfTx *t;
    const BfCall *c;
    const BfBlock *b;
    size_t i, n;
    if (f->info) { *out = ptr(f->info,0); return CVM_OK; }
    e = f->e;
    t = &e->input->tx;
    c = e->calls+f->call;
    b = &e->block;
    block[0] = number(e->validating ? b->number/100*100 : b->number);
    block[1] = number(e->validating ? b->timestamp/3600*3600 : b->timestamp);
    block[2] = field(e->validating ? bf_zero : b->sequencer);
    TRY(segment(f,v,NULL,block,3,p));
    context[0] = p[0];
    tx[0] = number(t->version);
    if (t->version == 3 && t->tip <= 0x746a5288000UL &&
        contains(v1_bound_accounts_cairo1,LEN(v1_bound_accounts_cairo1),&c->class_hash))
        tx[0] = number(1);
    tx[0].as.f.limb[2] = t->query;
    tx[1] = field(t->sender);
    tx[2] = field(t->max_fee);
    TRY(segment(f,v,t->signature,NULL,t->signature_len,tx+3));
    tx[5] = field(e->receipt.hash);
    tx[6] = field(b->chain_id);
    tx[7] = field(t->nonce);
    if (t->version == 3 || (e->view && t->kind == 0)) {
        bounds[0] = number(0x4c315f474153UL);
        bounds[1] = number(t->bounds.l1);
        bounds[2] = field(t->max_prices.l1);
        bounds[3] = number(0x4c325f474153UL);
        bounds[4] = number(t->bounds.l2);
        bounds[5] = field(t->max_prices.l2);
        bounds[6] = number(0x4c315f44415441UL);
        bounds[7] = number(t->bounds.data);
        bounds[8] = field(t->max_prices.data);
        n = t->l1_only || contains(data_gas_accounts,LEN(data_gas_accounts),
                                   &c->class_hash) ? 6 : 9;
        TRY(segment(f,v,NULL,bounds,n,tx+8));
        tx[10] = number(t->tip);
        TRY(segment(f,v,t->paymaster_data,NULL,t->paymaster_data_len,tx+11));
        tx[13] = number(t->nonce_da_mode);
        tx[14] = number(t->fee_da_mode);
        TRY(segment(f,v,t->account_deployment_data,NULL,t->account_deployment_data_len,tx+15));
        TRY(segment(f,v,t->proof_facts,NULL,t->proof_facts_len,tx+17));
    } else for (i = 8; i < LEN(tx); ++i) tx[i] = number(0);
    TRY(segment(f,v,NULL,tx,19,p));
    context[1] = p[0];
    context[2] = field(c->caller);
    context[3] = field(c->contract);
    context[4] = field(c->selector);
    TRY(segment(f,v,NULL,context,5,p));
    f->info = (size_t)p[0].as.p.seg;
    *out = p[0];
    return CVM_OK;
}

static CvmError child(BfFrame *f, Cvm *v, BfSyscall op, const CvmValue *x,
                      CvmValue *out, size_t *n)
{
    static const Felt marker = {{0x545f4641494c4544UL,0x4e545259504f494eUL,0x45,0}};
    BfExecutor *e;
    BfCall c, *parent, *result;
    const BfInput *saved;
    BfInput meta;
    BfStatus status;
    const Felt *args;
    Felt *error, old_hash;
    size_t count, at;
    if (x[2].kind != CVM_FELT || x[3].kind != CVM_FELT) return CVM_HINT;
    e = f->e;
    parent = e->calls+f->call;
    memset(&c,0,sizeof c);
    c.parent = f->call;
    c.gas = out[0].as.f.limb[0];
    c.kind = CVM_EXTERNAL;
    c.caller = parent->contract;
    c.selector = x[3].as.f;
    c.contract = x[2].as.f;
    TRY(span(f,v,x+4,&args,&count));
    at = e->receipt.ncalls;
    if (op == BF_SYS_DEPLOY) {
        if (!word(x[6]) || x[6].as.f.limb[0] > 1) return CVM_HINT;
        if (e->validating) return stop(f,BF_REJECTED);
        c.class_hash = x[2].as.f;
        if (!bf_contract_address(&c.contract,x[6].as.f.limb[0] ? &bf_zero : &c.caller,
                                 &x[3].as.f,&c.class_hash,args,count,e->table))
            return CVM_HINT;
        status = bf_deploy(e,c,args,count);
    } else if (op == BF_SYS_LIBRARY_CALL) {
        c.delegate = 1;
        c.class_hash = x[2].as.f;
        c.contract = parent->contract;
        c.caller = parent->caller;
        status = bf_invoke(e,c,args,count);
    } else {
        if (c.contract.limb[3] >> 59) return CVM_ADDRESS;
        if (e->validating && (op == BF_SYS_META_TX_V0 || !BF_EQ(&c.caller,&c.contract)))
            return stop(f,BF_REJECTED);
        if (BF_EQ(&c.selector,&e->execute) != (op == BF_SYS_META_TX_V0))
            return failure(f,v,out,n,"0x496e76616c696420617267756d656e74");
        if (op == BF_SYS_CALL_CONTRACT) status = bf_invoke(e,c,args,count);
        else {
            saved = e->input;
            old_hash = e->receipt.hash;
            memset(&meta,0,sizeof meta);
            meta.points = saved->points;
            meta.pairs = saved->pairs;
            meta.tx.kind = BF_INVOKE;
            meta.tx.query = saved->tx.query;
            meta.tx.sender = c.contract;
            meta.tx.selector = c.selector;
            meta.tx.calldata = args;
            meta.tx.calldata_len = count;
            TRY(span(f,v,x+6,&meta.tx.signature,&meta.tx.signature_len));
            if (!bf_tx_hash(&e->receipt.hash,&meta.tx,&e->block.chain_id,e->table))
                return CVM_HINT;
            c.caller = bf_zero;
            e->input = &meta;
            status = bf_invoke(e,c,args,count);
            e->input = saved;
            e->receipt.hash = old_hash;
        }
    }
    if (status != BF_INCLUDED && status != BF_REVERTED) return stop(f,status);
    result = e->calls+at;
    out[0] = number(result->gas_left);
    if (status == BF_REVERTED) {
        error = bf_words(e,result->count+1);
        if (!error) return CVM_LIMIT;
        if (result->count) memcpy(error,result->result,result->count*sizeof *error);
        error[result->count] = marker;
        out[1] = number(1);
        *n = 4;
        return segment(f,v,error,NULL,result->count+1,out+2);
    }
    *n = op == BF_SYS_DEPLOY ? 5 : 4;
    if (*n == 5) out[2] = field(c.contract);
    return segment(f,v,result->result,NULL,result->count,out+*n-2);
}

static CvmError handle(BfFrame *f, Cvm *v, BfSyscall op, const CvmValue *x,
                       CvmValue *out, size_t *n)
{
    BfExecutor *e;
    BfReceipt *r;
    BfEvent *event;
    BfMessage *message;
    BfVisited *visit;
    BfClass cl;
    Felt value, *contract;
    e = f->e;
    r = &e->receipt;
    contract = &e->calls[f->call].contract;
    switch (op) {
    case BF_SYS_GET_EXECUTION_INFO:
        *n = 3;
        return info(f,v,out+2);
    case BF_SYS_CALL_CONTRACT:
    case BF_SYS_LIBRARY_CALL:
    case BF_SYS_DEPLOY:
    case BF_SYS_META_TX_V0:
        return child(f,v,op,x,out,n);
    case BF_SYS_STORAGE_READ:
    case BF_SYS_STORAGE_WRITE:
        if (x[2].kind != CVM_FELT || !BF_ZERO(&x[2].as.f) || x[3].kind != CVM_FELT ||
            (x[3].as.f.limb[3] >> 59)) return CVM_HINT;
        if (r->nvisited == e->limits.words) return CVM_LIMIT;
        visit = e->visited+r->nvisited++;
        visit->address = *contract;
        visit->key = x[3].as.f;
        if (op == BF_SYS_STORAGE_READ) {
            if (!bf_state_get(e->state,BF_STORAGE,contract,&visit->key,&value))
                return stop(f,BF_LOCAL);
            out[2] = field(value);
            *n = 3;
        } else {
            if (x[4].kind != CVM_FELT) return CVM_HINT;
            if (!bf_state_set(e->state,BF_STORAGE,contract,&visit->key,&x[4].as.f))
                return stop(f,BF_LOCAL);
        }
        return CVM_OK;
    case BF_SYS_GET_BLOCK_HASH:
        if (!word(x[2])) return CVM_HINT;
        if (e->block.number < 10 || x[2].as.f.limb[0] > e->block.number-10) {
            if (e->validating) return stop(f,BF_REJECTED);
            return failure(f,v,out,n,"0x426c6f636b206e756d626572206f7574206f662072616e6765");
        }
        if (!bf_state_get(e->state,BF_STORAGE,&bf_one,&x[2].as.f,&value))
            return stop(f,BF_LOCAL);
        out[2] = field(value);
        *n = 3;
        return CVM_OK;
    case BF_SYS_GET_CLASS_HASH_AT:
        if (e->validating) return stop(f,BF_REJECTED);
        if (x[2].kind != CVM_FELT || x[2].as.f.limb[3] >> 59) return CVM_HINT;
        if (!bf_state_get(e->state,BF_CLASS_HASH,&x[2].as.f,NULL,&value)) return stop(f,BF_LOCAL);
        out[2] = field(value);
        *n = 3;
        return CVM_OK;
    case BF_SYS_REPLACE_CLASS:
        if (x[2].kind != CVM_FELT) return CVM_HINT;
        if (!bf_state_get(e->state,BF_DECLARED,&x[2].as.f,NULL,&value)) return stop(f,BF_LOCAL);
        if (BF_ZERO(&value)) return stop(f,BF_REJECTED);
        if (!e->resolve(e->ctx,&x[2].as.f,&cl)) return stop(f,BF_LOCAL);
        if (!cl.image) return stop(f,BF_UNSUPPORTED);
        if (!bf_state_set(e->state,BF_CLASS_HASH,contract,NULL,&x[2].as.f)) return stop(f,BF_LOCAL);
        return CVM_OK;
    case BF_SYS_EMIT_EVENT:
        if (r->nevents == e->limits.events) return CVM_LIMIT;
        event = e->events+r->nevents++;
        event->contract = *contract;
        event->call = f->call;
        TRY(span(f,v,x+2,&event->keys,&event->nkeys));
        TRY(span(f,v,x+4,&event->data,&event->ndata));
        if (event->nkeys > 50 || event->ndata > 300) return CVM_LIMIT;
        return CVM_OK;
    case BF_SYS_SEND_MESSAGE_TO_L1:
        if (r->nmessages == e->limits.messages) return CVM_LIMIT;
        if (x[2].kind != CVM_FELT || x[2].as.f.limb[3] || x[2].as.f.limb[2] >> 32)
            return CVM_ADDRESS;
        message = e->messages+r->nmessages++;
        message->from = *contract;
        message->to = x[2].as.f;
        message->call = f->call;
        return span(f,v,x+3,&message->payload,&message->count);
    default:
        return bf_crypto(f,v,op,x,out,n);
    }
}

static BfSyscall identify(const Felt *tag, size_t *width)
{
    size_t i, j, n;
    const char *name;
    Felt encoded;
    for (i = 0; i < LEN(packets); ++i)
        if (BF_EQ(tag,&packets[i].tag)) {
            *width = packets[i].width;
            return packets[i].op;
        }
    for (i = 0; i < BF_SYS_COUNT; ++i) {
        name = bf_crypto_name((BfSyscall)i,width);
        if (!name) continue;
        n = strlen(name);
        if (n > 31) continue;
        encoded = bf_zero;
        for (j = 0; j < n; ++j)
            encoded.limb[j/8] |= (unsigned long)(unsigned char)name[n-1-j] << (8*(j%8));
        if (BF_EQ(tag,&encoded)) return (BfSyscall)i;
    }
    return BF_SYS_COUNT;
}

CvmError bf_syscall(void *ctx, Cvm *v, CvmAddr at)
{
    BfFrame *f;
    BfExecutor *e;
    BfSyscall op;
    BfVmUsage *meter;
    const CvmValue *x;
    CvmValue out[6];
    const Segment *s;
    size_t width, i, n, linear;
    unsigned long gas, debit;
    f = ctx;
    e = f->e;
    if (!SAME(at,f->dispatch.system) || (size_t)at.seg >= v->count || at.seg < 1)
        return CVM_ADDRESS;
    s = v->segments+at.seg;
    if (at.off >= s->used) return CVM_MISSING;
    x = s->data+at.off;
    if (x->kind != CVM_FELT) return CVM_HINT;
    op = identify(&x->as.f,&width);
    if (op == BF_SYS_COUNT) return stop(f,BF_UNSUPPORTED);
    if (width < 2 || s->used-at.off < width || !word(x[1])) return CVM_HINT;
    for (i = 2; i < width; ++i) if (x[i].kind == CVM_EMPTY) return CVM_MISSING;
    linear = 0;
    if (op == BF_SYS_DEPLOY || op == BF_SYS_META_TX_V0) {
        TRY(length(v,x+4,&linear));
    } else if (op == BF_SYS_SEND_MESSAGE_TO_L1) {
        TRY(length(v,x+3,&linear));
    }
    meter = e->calls[f->call].sierra || e->receipt.phase == BF_TRANSFER ||
            op == BF_SYS_KECCAK ? NULL : &e->receipt.usage.vm;
    if (bf_fee_syscall(meter,op,linear,&debit)) return CVM_LIMIT;
    if (e->receipt.phase != BF_TRANSFER && op != BF_SYS_KECCAK &&
        bf_fee_syscall(&e->receipt.primitives,op,linear,NULL)) return CVM_LIMIT;
    gas = x[1].as.f.limb[0];
    out[0] = number(gas);
    out[1] = number(0);
    n = 2;
    if (gas < debit) {
        TRY(failure(f,v,out,&n,"0x4f7574206f6620676173"));
    } else {
        out[0] = number(gas-debit);
        /* Match SierraGasRevertTracker at the syscall boundary. The
         * compiler already subtracted the base syscall charge. */
        if (e->calls[f->call].sierra) e->revert_gas = gas-debit;
        TRY(handle(f,v,op,x,out,&n));
    }
    if (n > LEN(out)) return CVM_HINT;
    at.off += width;
    for (i = 0; i < n; ++i, ++at.off) TRY(cvm_write(v,at,out[i]));
    f->dispatch.system = at;
    ++e->receipt.syscalls;
    return CVM_OK;
}
