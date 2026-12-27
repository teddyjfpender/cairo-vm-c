/* Syscalls: read a packet, charge for it, act and write the answer. */
#include <string.h>
#include "worker.h"

#define RATE 17                 /* words in one round of Keccak */

/* Request layouts. f: any felt. a: an address or storage key, below 2^251.
 * z: the storage domain, zero. h: half of a 256-bit number. b: 0 or 1.
 * n: 64-bit number. p: a pointer. k: two pointers. s: a span of felts, copied
 * for the receipt. A capital S has the items that the price counts. */
static const struct { const char *name, *layout; } table[CVM_SYS_COUNT] = {
    {"CallContract", "afs"},
    {"Deploy", "ffSb"},
    {"EmitEvent", "ss"},
    {"GetBlockHash", "n"},
    {"GetClassHashAt", "a"},
    {"GetExecutionInfo", ""},
    {"Keccak", "k"},
    {"LibraryCall", "ffs"},
    {"MetaTxV0", "afSs"},
    {"ReplaceClass", "f"},
    {"Secp256k1Add", "pp"},
    {"Secp256k1GetPointFromX", "hhb"},
    {"Secp256k1GetXy", "p"},
    {"Secp256k1Mul", "phh"},
    {"Secp256k1New", "hhhh"},
    {"Secp256r1Add", "pp"},
    {"Secp256r1GetPointFromX", "hhb"},
    {"Secp256r1GetXy", "p"},
    {"Secp256r1Mul", "phh"},
    {"Secp256r1New", "hhhh"},
    {"SendMessageToL1", "fS"},
    {"Sha256ProcessBlock", "pp"},
    {"Sha512ProcessBlock", "pp"},
    {"StorageRead", "za"},
    {"StorageWrite", "zaf"}
};

/* sn_keccak("__execute__") */
static const Felt execute = {{
    0x5e85627ee876e5adUL, 0xb056fef9bb7357acUL, 0x0f4031e42be28da9UL, 0x015d40a3d6ca2ac3UL}};

static const CvmU256 primes[2] = {
    {{0xfffffffefffffc2fUL, ~0UL, ~0UL, ~0UL}},
    {{~0UL, 0xffffffffUL, 0, 0xffffffff00000001UL}}
};

typedef struct {
    const CvmValue *x;          /* the packet after selector and gas */
    const Felt *data[2];        /* its spans */
    size_t count[2];
} Request;

typedef struct {
    CvmWord gas;                /* left after the charge */
    int failed;                 /* the caller can catch this */
    int count;                  /* cells after gas and flag */
    CvmValue cells[4];
} Answer;

void cvm_syscall_names(Felt names[CVM_SYS_COUNT])
{
    int i;
    for (i = 0; i < CVM_SYS_COUNT; ++i) cvm_text(names+i,table[i].name);
}

static CvmError malformed(Frame *f)
{
    return cvm_stop(f->w,CVM_WHY_ARGUMENT,CVM_OPERAND);
}

static void add_felt(Answer *a, const Felt *x)
{
    a->cells[a->count].kind = CVM_FELT;
    a->cells[a->count++].as.f = *x;
}

static void add_half(Answer *a, CvmWord low, CvmWord high)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = low;
    x.limb[1] = high;
    add_felt(a,&x);
}

static void add_pointer(Answer *a, size_t seg, size_t off)
{
    a->cells[a->count].kind = CVM_PTR;
    a->cells[a->count].as.p.seg = (long)seg;
    a->cells[a->count++].as.p.off = off;
}

/* A fresh plain segment with room for n cells. */
static CvmError segment(Frame *f, size_t n, size_t *index)
{
    const Segment *s;
    size_t next;
    next = f->host.next_segment;
    if (next >= f->vm->count) return cvm_stop(f->w,CVM_WHY_LIMIT,CVM_LIMIT);
    s = f->vm->segments+next;
    if (n > s->cap) return cvm_stop(f->w,CVM_WHY_LIMIT,CVM_LIMIT);
    if (s->used || s->builtin || s->arena_info) return cvm_stop(f->w,CVM_WHY_HINT,CVM_HINT);
    ++f->host.next_segment;
    *index = next;
    return CVM_OK;
}

/* The answer ends in a span with these felts and then, if marker is given,
 * this one. The OS touches the whole result of a successful call, so nobody
 * may add to it. */
static CvmError add_span(Frame *f, Answer *a, const Felt *data, size_t n,
                         const char *marker, int whole)
{
    Segment *s;
    size_t i, seg = 0;
    TRY(segment(f,n+(marker != NULL),&seg));
    s = f->vm->segments+seg;
    for (i = 0; i < n; ++i) {
        s->data[i].kind = CVM_FELT;
        s->data[i].as.f = data[i];
    }
    if (marker) {
        s->data[i].kind = CVM_FELT;
        cvm_text(&s->data[i++].as.f,marker);
    }
    s->used = i;
    if (whole) {
        s->cap = i;
        f->machine->touch.whole[seg] = 1;
    }
    add_pointer(a,seg,0);
    add_pointer(a,seg,i);
    return CVM_OK;
}

static CvmError fail(Frame *f, Answer *a, const char *why)
{
    a->failed = 1;
    a->count = 0;
    return add_span(f,a,NULL,0,why,0);
}

/* The cells between two pointers, checked to exist. Not their kinds. */
static int cells(const Frame *f, const CvmValue *x, const CvmValue **data, size_t *n)
{
    const Segment *s;
    CvmAddr a, b;
    if (x[0].kind != CVM_PTR || x[1].kind != CVM_PTR) return 0;
    a = x[0].as.p;
    b = x[1].as.p;
    if ((size_t)a.seg >= f->vm->count || a.seg != b.seg || a.off > b.off) return 0;
    *n = b.off-a.off;
    s = f->vm->segments+a.seg;
    if (b.off > s->used) return 0;
    if (a.seg) *data = s->data+a.off;
    else if (b.off <= f->vm->program->count) *data = f->vm->program->image+a.off;
    else return 0;
    return 1;
}

/* Exactly n numbers below 2^bits from a pointer on. */
static int numbers(const Frame *f, const CvmValue *x, CvmWord *out, size_t n, int bits)
{
    const CvmValue *data;
    CvmValue ends[2];
    size_t got;
    if (x->kind != CVM_PTR || x->as.p.off > ULONG_MAX-n) return 0;
    ends[0] = ends[1] = *x;
    ends[1].as.p.off += n;
    if (!cells(f,ends,&data,&got)) return 0;
#if defined(CVM_USE_SIMD) && defined(__AVX2__)
    {
        /* Only inspect a union payload after its felt tag is known.
         * OR preserves every out-of-range bit for SHA-256 (32-bit)
         * and SHA-512 (64-bit), the only two callers.
         * On failure only the private SHA scratch buffer was touched. */
        typedef CvmWord Limbs __attribute__((vector_size(32)));
        Limbs all = {0}, word;
        size_t i;
        for (i = 0; i < n; ++i) {
            if (data[i].kind != CVM_FELT) return 0;
            memcpy(&word,data[i].as.f.limb,sizeof word);
            all |= word;
            out[i] = word[0];
        }
        return !(all[1] | all[2] | all[3]) && (bits == 64 || !(all[0] >> 32));
    }
#else
    for (; n--; ++data, ++out) {
        if (data->kind != CVM_FELT || !FITS_WORD(data->as.f) ||
            (bits < 64 && data->as.f.limb[0] >> bits)) return 0;
        *out = data->as.f.limb[0];
    }
    return 1;
#endif
}

/* Check the packet against its layout. Copy the spans. */
static CvmError parse(Frame *f, const char *layout, Request *r)
{
    const CvmValue *x, *data;
    const Felt *v;
    Felt *copy;
    size_t i, n;
    int spans, good;
    data = NULL;
    spans = 0;
    for (x = r->x; *layout; ++layout, ++x) {
        if (*layout == 'p') {
            if (x->kind != CVM_PTR) return malformed(f);
            continue;
        }
        if (*layout == 'k') {
            if (x[0].kind != CVM_PTR || x[1].kind != CVM_PTR) return malformed(f);
            ++x;
            continue;
        }
        if (*layout == 's' || *layout == 'S') {
            /* Two equal felts are how Starknet writes an empty span. */
            if (x[0].kind == CVM_FELT && cvm_equal(x,x+1)) n = 0;
            else if (!cells(f,x,&data,&n)) return malformed(f);
            copy = cvm_words(f->w,n);
            if (!copy) return CVM_LIMIT;
            for (i = 0; i < n; ++i) {
                if (data[i].kind != CVM_FELT) return malformed(f);
                copy[i] = data[i].as.f;
            }
            r->data[spans] = copy;
            r->count[spans++] = n;
            ++x;
            continue;
        }
        if (x->kind != CVM_FELT) return malformed(f);
        v = &x->as.f;
        switch (*layout) {
        case 'a': good = !(v->limb[3] >> 59); break;
        case 'z': good = FITS_WORD(*v) && !v->limb[0]; break;
        case 'b': good = FITS_WORD(*v) && v->limb[0] < 2; break;
        case 'n': good = FITS_WORD(*v); break;
        case 'h': good = !(v->limb[3] | v->limb[2]); break;
        default: good = 1;
        }
        if (!good) return malformed(f);
    }
    return CVM_OK;
}

/* ---- Calls ------------------------------------------------------------- */

static int validating(const Frame *f)
{
    return (f->w->request->flags & CVM_VALIDATE) != 0;
}

/* Run t with all gas that is left and hand its result to the caller. */
static CvmError nested(Frame *f, Target *t, Answer *a)
{
    const CvmCall *c;
    CvmError err;
    size_t i = 0;
    TRY(cvm_count_steps(f));
    t->gas = a->gas;
    t->via = (CvmWord)f->sys;
    err = cvm_invoke(f->w,f,t,&i);
    if (err) return err;
    c = f->w->calls+i;
    a->gas -= c->gas_used;
    if (c->status == CVM_RETURNED) return add_span(f,a,c->result,c->result_count,NULL,1);
    if (t->kind == CVM_CONSTRUCTOR) return cvm_stop(f->w,CVM_WHY_CONSTRUCTOR,CVM_HINT);
    a->failed = 1;
    return add_span(f,a,c->result,c->result_count,"ENTRYPOINT_FAILED",0);
}

static CvmError call_contract(Frame *f, const Request *r, Answer *a)
{
    static const Felt none = {{0,0,0,0}};
    const CvmCall *c;
    Target t;
    c = f->w->calls+f->call;
    memset(&t,0,sizeof t);
    t.kind = CVM_EXTERNAL;
    t.caller = c->contract;
    t.contract = r->x[0].as.f;
    t.selector = r->x[1].as.f;
    t.args = r->data[0];
    t.count = r->count[0];
    TRY(cvm_class_at(f->w,&t.contract,&t.class_hash));
    if (validating(f) && !cvm_same(&t.contract,&c->contract))
        return cvm_stop(f->w,CVM_WHY_VALIDATE,CVM_HINT);
    if ((f->w->request->rules->flags & CVM_NO_DIRECT_EXECUTE) &&
        cvm_same(&t.selector,&execute)) return fail(f,a,"Invalid argument");
    if (cvm_same(&t.class_hash,&none)) return cvm_stop(f->w,CVM_WHY_NO_CONTRACT,CVM_HINT);
    return nested(f,&t,a);
}

static CvmError library_call(Frame *f, const Request *r, Answer *a)
{
    const CvmCall *c;
    Target t;
    c = f->w->calls+f->call;
    memset(&t,0,sizeof t);
    t.kind = CVM_EXTERNAL;
    t.caller = c->caller;
    t.contract = c->contract;
    t.class_hash = r->x[0].as.f;
    t.selector = r->x[1].as.f;
    t.args = r->data[0];
    t.count = r->count[0];
    return nested(f,&t,a);
}

static CvmError deploy(Frame *f, const Request *r, Answer *a)
{
    static const Felt none = {{0,0,0,0}};
    const CvmCallbacks *host;
    const CvmCode *code;
    CvmDeploy d;
    Target t;
    Felt old;
    CvmWorker *w;
    w = f->w;
    host = w->host;
    if (validating(f) && (w->request->rules->flags & CVM_NO_VALIDATE_DEPLOY))
        return cvm_stop(w,CVM_WHY_VALIDATE,CVM_HINT);
    memset(&d,0,sizeof d);
    memset(&t,0,sizeof t);
    t.kind = CVM_CONSTRUCTOR;
    t.caller = w->calls[f->call].contract;
    if (!r->x[4].as.f.limb[0]) d.deployer = t.caller;
    d.class_hash = t.class_hash = r->x[0].as.f;
    d.salt = r->x[1].as.f;
    d.args = t.args = r->data[0];
    d.count = t.count = r->count[0];
    if (!host || !host->deploy_address) return cvm_stop(w,CVM_WHY_NO_CALLBACK,CVM_HINT);
    TRY(cvm_answer(w,host->deploy_address(host->context,&d,&t.contract),0));
    if (!felt_valid(&t.contract) || t.contract.limb[3] >> 59)
        return cvm_stop(w,CVM_WHY_HOST_FAIL,CVM_HINT);
    TRY(cvm_class_at(w,&t.contract,&old));
    if (!cvm_same(&old,&none)) return cvm_stop(w,CVM_WHY_ADDRESS_TAKEN,CVM_HINT);
    TRY(cvm_code_of(w,&t.class_hash,&code));
    TRY(cvm_set_class(w,f->call,CVM_ACCESS_DEPLOY,&t.contract,&t.class_hash));
    add_felt(a,&t.contract);
    return nested(f,&t,a);
}

static CvmError meta_tx(Frame *f, const Request *r, Answer *a)
{
    static const Felt none = {{0,0,0,0}};
    const CvmCallbacks *host;
    CvmTxInfo info;
    CvmMetaTx m;
    Target t;
    CvmWorker *w;
    w = f->w;
    host = w->host;
    if (validating(f)) return cvm_stop(w,CVM_WHY_VALIDATE,CVM_HINT);
    if (!cvm_same(&r->x[1].as.f,&execute)) return fail(f,a,"Invalid argument");
    if (!host || !host->meta_tx) return cvm_stop(w,CVM_WHY_NO_CALLBACK,CVM_HINT);
    memset(&m,0,sizeof m);
    memset(&t,0,sizeof t);
    memset(&info,0,sizeof info);
    m.contract = r->x[0].as.f;
    m.selector = r->x[1].as.f;
    m.args = r->data[0];
    m.count = r->count[0];
    m.signature = r->data[1];
    m.signature_count = r->count[1];
    /* Version zero, or its form for a simulation: 2^128. */
    if (f->tx) {
        info.version.limb[2] = f->tx->version.limb[2] & 1;
        info.chain_id = f->tx->chain_id;
    }
    info.account = m.contract;
    info.signature = m.signature;
    info.signature_count = m.signature_count;
    TRY(cvm_answer(w,host->meta_tx(host->context,&m,&info),0));
    if (!cvm_tx_valid(&info)) return cvm_stop(w,CVM_WHY_HOST_FAIL,CVM_HINT);
    t.kind = CVM_EXTERNAL;
    t.contract = m.contract;
    t.selector = m.selector;
    t.args = m.args;
    t.count = m.count;
    t.tx = &info;
    TRY(cvm_class_at(w,&t.contract,&t.class_hash));
    if (cvm_same(&t.class_hash,&none)) return cvm_stop(w,CVM_WHY_NO_CONTRACT,CVM_HINT);
    return nested(f,&t,a);
}

/* ---- Information ------------------------------------------------------- */

static void put(Segment *s, const Felt *x)
{
    s->data[s->used].kind = CVM_FELT;
    s->data[s->used++].as.f = *x;
}

static void put_word(Segment *s, CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    put(s,&x);
}

static void put_pointer(Segment *s, size_t seg, size_t off)
{
    s->data[s->used].kind = CVM_PTR;
    s->data[s->used].as.p.seg = (long)seg;
    s->data[s->used++].as.p.off = off;
}

/* Copy an array and leave its span at *slot. NULL stays two zeros. */
static void put_array(Segment *s, size_t seg, const Felt *data, size_t n, CvmValue *slot)
{
    size_t i;
    slot[0].kind = slot[1].kind = data ? CVM_PTR : CVM_FELT;
    if (!data) return;
    slot[0].as.p.seg = slot[1].as.p.seg = (long)seg;
    slot[0].as.p.off = s->used;
    for (i = 0; i < n; ++i) put(s,data+i);
    slot[1].as.p.off = s->used;
}

/* One read-only segment holds everything: block, arrays, transaction, and the
 * struct with pointers to them. */
static CvmError execution_info(Frame *f, Answer *a)
{
    static const CvmTxInfo zeros;
    const CvmBlockInfo *block;
    const CvmRules *rules;
    const CvmTxInfo *tx;
    const CvmCall *c;
    Segment *s;
    CvmValue spans[5][2];
    size_t i, n, seg = 0, limit;
    if (f->info) {
        add_pointer(a,f->info,f->vm->segments[f->info].used-5);
        return CVM_OK;
    }
    c = f->w->calls+f->call;
    rules = f->w->request->rules;
    block = f->w->request->block;
    tx = f->tx ? f->tx : &zeros;
    limit = f->w->limits.cells;
    if (tx->signature_count > limit || tx->bound_count > limit || tx->paymaster_count > limit ||
        tx->deployment_count > limit || tx->proof_fact_count > limit)
        return cvm_stop(f->w,CVM_WHY_LIMIT,CVM_LIMIT);
    n = 3+tx->signature_count+3*tx->bound_count+tx->paymaster_count+
        tx->deployment_count+tx->proof_fact_count;
    TRY(segment(f,n+19+5,&seg));
    s = f->vm->segments+seg;
    memset(spans,0,sizeof spans);
    if (!block) for (i = 0; i < 3; ++i) put_word(s,0);
    else if (!validating(f)) {
        put_word(s,block->number);
        put_word(s,block->timestamp);
        put(s,&block->sequencer);
    } else {
        put_word(s,block->number-(rules->validate_block_unit ?
                                  block->number%rules->validate_block_unit : 0));
        put_word(s,block->timestamp-(rules->validate_time_unit ?
                                     block->timestamp%rules->validate_time_unit : 0));
        put_word(s,0);
    }
    put_array(s,seg,tx->signature,tx->signature_count,spans[0]);
    spans[1][0].kind = spans[1][1].kind = tx->bounds ? CVM_PTR : CVM_FELT;
    if (tx->bounds) {
        spans[1][0].as.p.seg = spans[1][1].as.p.seg = (long)seg;
        spans[1][0].as.p.off = s->used;
        for (i = 0; i < tx->bound_count; ++i) {
            put(s,&tx->bounds[i].resource);
            put(s,&tx->bounds[i].max_amount);
            put(s,&tx->bounds[i].max_price);
        }
        spans[1][1].as.p.off = s->used;
    }
    put_array(s,seg,tx->paymaster,tx->paymaster_count,spans[2]);
    put_array(s,seg,tx->deployment,tx->deployment_count,spans[3]);
    put_array(s,seg,tx->proof_facts,tx->proof_fact_count,spans[4]);
    n = s->used;
    put(s,&tx->version);
    put(s,&tx->account);
    put(s,&tx->max_fee);
    s->data[s->used++] = spans[0][0];
    s->data[s->used++] = spans[0][1];
    put(s,&tx->hash);
    put(s,&tx->chain_id);
    put(s,&tx->nonce);
    s->data[s->used++] = spans[1][0];
    s->data[s->used++] = spans[1][1];
    put(s,&tx->tip);
    s->data[s->used++] = spans[2][0];
    s->data[s->used++] = spans[2][1];
    put(s,&tx->nonce_da_mode);
    put(s,&tx->fee_da_mode);
    s->data[s->used++] = spans[3][0];
    s->data[s->used++] = spans[3][1];
    s->data[s->used++] = spans[4][0];
    s->data[s->used++] = spans[4][1];
    put_pointer(s,seg,0);
    put_pointer(s,seg,n);
    put(s,&c->caller);
    put(s,&c->contract);
    put(s,&c->selector);
    s->cap = s->used;
    f->machine->touch.whole[seg] = 1;
    f->info = seg;
    add_pointer(a,seg,s->used-5);
    return CVM_OK;
}

static CvmError block_hash(Frame *f, CvmWord number, Answer *a)
{
    const CvmBlockInfo *block;
    CvmWord now, lag;
    Felt hash;
    block = f->w->request->block;
    now = block ? block->number : 0;
    lag = f->w->request->rules->block_hash_lag;
    if (now < lag || number > now-lag) {
        if (validating(f)) return cvm_stop(f->w,CVM_WHY_VALIDATE,CVM_HINT);
        return fail(f,a,"Block number out of range");
    }
    TRY(cvm_block_hash(f->w,f->call,number,&hash));
    add_felt(a,&hash);
    return CVM_OK;
}

/* ---- Hashes and curves ------------------------------------------------- */

static CvmError keccak(Frame *f, const Request *r, CvmWord item, CvmUsage *usage, Answer *a)
{
    const CvmValue *data;
    CvmWord lanes[25];
    CvmPrice price;
    size_t i, n, rounds;
    if (!cells(f,r->x,&data,&n)) return malformed(f);
    for (i = 0; i < n; ++i)
        if (data[i].kind != CVM_FELT || !FITS_WORD(data[i].as.f)) return malformed(f);
    if (n%RATE) return fail(f,a,"Invalid input length");
    rounds = n/RATE;
    price.base = 0;
    price.item = item;
    if (!cvm_pay(&a->gas,&price,0,rounds)) return fail(f,a,"Out of gas");
    memset(lanes,0,sizeof lanes);
    for (; n; n -= RATE, data += RATE) {
        for (i = 0; i < RATE; ++i) lanes[i] ^= data[i].as.f.limb[0];
        cvm_keccak_f(lanes);
    }
    ++usage->count;
    usage->items += rounds;
    add_half(a,lanes[0],lanes[1]);
    add_half(a,lanes[2],lanes[3]);
    return CVM_OK;
}

/* All states of one kind go into one segment, one after another. */
static CvmError sha(Frame *f, const Request *r, int wide, Answer *a)
{
    CvmWord state[8], block[16];
    Segment *s;
    int i, bits;
    bits = wide ? 64 : 32;
    if (!numbers(f,r->x+1,block,16,bits) || !numbers(f,r->x,state,8,bits)) return malformed(f);
    if (wide) cvm_sha512_block(state,block);
    else cvm_sha256_block(state,block);
    if (!f->sha[wide]) TRY(segment(f,8,f->sha+wide));
    s = f->vm->segments+f->sha[wide];
    if (s->cap-s->used < 8) return cvm_stop(f->w,CVM_WHY_LIMIT,CVM_LIMIT);
    add_pointer(a,f->sha[wide],s->used);
    for (i = 0; i < 8; ++i) put_word(s,state[i]);
    return CVM_OK;
}

static int below(const CvmU256 *a, const CvmU256 *b)
{
    int i;
    for (i = 3; i >= 0; --i)
        if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i];
    return 0;
}

static CvmU256 wide(const CvmValue *x)
{
    CvmU256 n;
    n.limb[0] = x[0].as.f.limb[0];
    n.limb[1] = x[0].as.f.limb[1];
    n.limb[2] = x[1].as.f.limb[0];
    n.limb[3] = x[1].as.f.limb[1];
    return n;
}

/* Contracts hold points as pointers into one segment without cells, six per
 * point of either curve. Only pointers that were handed out are good. */
static const CvmSecpPoint *find_point(const Frame *f, const CvmValue *x, int curve)
{
    const KnownPoint *p;
    if (!f->secp || (size_t)x->as.p.seg != f->secp || x->as.p.off%6 ||
        x->as.p.off/6 >= f->points) return NULL;
    p = f->w->points+f->first_point+x->as.p.off/6;
    return p->curve == curve ? &p->at : NULL;
}

static CvmError add_point(Frame *f, int curve, const CvmSecpPoint *at, Answer *a)
{
    KnownPoint *p;
    if (f->w->point_count == f->w->limits.points)
        return cvm_stop(f->w,CVM_WHY_LIMIT,CVM_LIMIT);
    if (!f->secp) TRY(segment(f,0,&f->secp));
    p = f->w->points+f->w->point_count++;
    p->at = *at;
    p->curve = curve;
    add_pointer(a,f->secp,6*f->points++);
    return CVM_OK;
}

static CvmError secp(Frame *f, const Request *r, Answer *a)
{
    const CvmCallbacks *host;
    const CvmSecpPoint *p;
    CvmSecpPoint out;
    CvmSecp q;
    CvmWord any;
    int op, code, optional;
    memset(&q,0,sizeof q);
    memset(&out,0,sizeof out);
    q.curve = f->sys >= CVM_SYS_SECP256R1_ADD ? CVM_SECP256R1 : CVM_SECP256K1;
    op = f->sys-(q.curve == CVM_SECP256R1 ? CVM_SYS_SECP256R1_ADD-CVM_SYS_SECP256K1_ADD : 0);
    optional = op == CVM_SYS_SECP256K1_NEW || op == CVM_SYS_SECP256K1_GET_POINT_FROM_X;
    any = 1;
    if (optional) {
        q.a.x = wide(r->x);
        if (op == CVM_SYS_SECP256K1_NEW) {
            q.op = CVM_SECP_NEW;
            q.a.y = wide(r->x+2);
            any = q.a.x.limb[0] | q.a.x.limb[1] | q.a.x.limb[2] | q.a.x.limb[3] |
                q.a.y.limb[0] | q.a.y.limb[1] | q.a.y.limb[2] | q.a.y.limb[3];
        } else {
            q.op = CVM_SECP_FROM_X;
            q.odd = (int)r->x[2].as.f.limb[0];
        }
        if (!below(&q.a.x,primes+q.curve) || !below(&q.a.y,primes+q.curve))
            return fail(f,a,"Invalid argument");
    } else {
        p = find_point(f,r->x,q.curve);
        if (!p) return malformed(f);
        q.a = *p;
        if (op == CVM_SYS_SECP256K1_GET_XY) {
            add_half(a,p->x.limb[0],p->x.limb[1]);
            add_half(a,p->x.limb[2],p->x.limb[3]);
            add_half(a,p->y.limb[0],p->y.limb[1]);
            add_half(a,p->y.limb[2],p->y.limb[3]);
            return CVM_OK;
        }
        if (op == CVM_SYS_SECP256K1_ADD) {
            q.op = CVM_SECP_ADD;
            p = find_point(f,r->x+1,q.curve);
            if (!p) return malformed(f);
            q.b = *p;
        } else {
            q.op = CVM_SECP_MUL;
            q.scalar = wide(r->x+1);
        }
    }
    if (any) {
        host = f->w->host;
        if (!host || !host->secp) return cvm_stop(f->w,CVM_WHY_NO_CALLBACK,CVM_HINT);
        code = host->secp(host->context,&q,&out);
        TRY(cvm_answer(f->w,code,optional));
        if (code == CVM_HOST_NONE) {
            add_half(a,1,0);
            add_half(a,0,0);
            return CVM_OK;
        }
        if (!below(&out.x,primes+q.curve) || !below(&out.y,primes+q.curve))
            return cvm_stop(f->w,CVM_WHY_HOST_FAIL,CVM_HINT);
    }
    if (optional) add_half(a,0,0);
    return add_point(f,q.curve,&out,a);
}

/* ---- Dispatch ---------------------------------------------------------- */

static CvmError emit(Frame *f, const Request *r)
{
    const CvmRules *rules;
    rules = f->w->request->rules;
    if (f->w->emitted >= rules->max_events || r->count[0] > rules->max_event_keys ||
        r->count[1] > rules->max_event_data) return cvm_stop(f->w,CVM_WHY_EVENT,CVM_LIMIT);
    return cvm_add_event(f->w,f->call,r->data[0],r->count[0],r->data[1],r->count[1]);
}

static CvmError act(Frame *f, const Request *r, CvmWord item, CvmUsage *usage, Answer *a)
{
    const CvmCode *code;
    const Felt *x;
    Felt value;
    CvmWorker *w;
    w = f->w;
    x = &r->x[0].as.f;
    switch (f->sys) {
    case CVM_SYS_STORAGE_READ:
        TRY(cvm_storage_read(w,f->call,&r->x[1].as.f,&value));
        add_felt(a,&value);
        return CVM_OK;
    case CVM_SYS_STORAGE_WRITE:
        return cvm_storage_write(w,f->call,&r->x[1].as.f,&r->x[2].as.f);
    case CVM_SYS_EMIT_EVENT: return emit(f,r);
    case CVM_SYS_GET_EXECUTION_INFO: return execution_info(f,a);
    case CVM_SYS_CALL_CONTRACT: return call_contract(f,r,a);
    case CVM_SYS_LIBRARY_CALL: return library_call(f,r,a);
    case CVM_SYS_DEPLOY: return deploy(f,r,a);
    case CVM_SYS_META_TX_V0: return meta_tx(f,r,a);
    case CVM_SYS_REPLACE_CLASS:
        TRY(cvm_code_of(w,x,&code));
        return cvm_set_class(w,f->call,CVM_ACCESS_REPLACE,&w->calls[f->call].contract,x);
    case CVM_SYS_GET_CLASS_HASH_AT:
        if (validating(f)) return cvm_stop(w,CVM_WHY_VALIDATE,CVM_HINT);
        TRY(cvm_class_at(w,x,&value));
        add_felt(a,&value);
        return cvm_log_access(w,f->call,CVM_ACCESS_CLASS_HASH,x,NULL,&value);
    case CVM_SYS_GET_BLOCK_HASH: return block_hash(f,x->limb[0],a);
    case CVM_SYS_SEND_MESSAGE_TO_L1:
        if (!(w->request->rules->flags & CVM_L1_ADDRESS_ANY_FELT) &&
            (x->limb[3] || x->limb[2] >> 32)) return malformed(f);
        return cvm_add_message(w,f->call,x,r->data[0],r->count[0]);
    case CVM_SYS_KECCAK: return keccak(f,r,item,usage,a);
    case CVM_SYS_SHA256_PROCESS_BLOCK: return sha(f,r,0,a);
    case CVM_SYS_SHA512_PROCESS_BLOCK: return sha(f,r,1,a);
    default: return secp(f,r,a);
    }
}

/* Write gas, flag and the rest behind the request. */
static CvmError respond(Frame *f, const Answer *a)
{
    CvmValue out[6];
    Segment *s;
    int i, n;
    memset(out,0,2*sizeof *out);
    out[0].kind = out[1].kind = CVM_FELT;
    out[0].as.f.limb[0] = a->gas;
    out[1].as.f.limb[0] = (CvmWord)a->failed;
    n = a->count+2;
    for (i = 2; i < n; ++i) out[i] = a->cells[i-2];
    s = f->vm->segments+f->system.seg;
    if (s->used == f->system.off && s->cap-s->used >= (size_t)n) {
        memcpy(s->data+s->used,out,(size_t)n*sizeof *out);
        s->used += (size_t)n;
        f->system.off = s->used;
        return CVM_OK;
    }
    /* The program has written ahead. It must have guessed right. */
    for (i = 0; i < n; ++i, ++f->system.off) TRY(cvm_write(f->vm,f->system,out[i]));
    return CVM_OK;
}

static int select_syscall(const CvmEngine *e, const Felt *x)
{
    int i;
    for (i = 0; i < CVM_SYS_COUNT; ++i)
        if (e->names[i].limb[0] == x->limb[0] && cvm_same(e->names+i,x)) return i;
    return -1;
}

CvmError cvm_answer_syscall(void *frame, Cvm *v, CvmAddr at)
{
    const CvmRules *rules;
    const CvmPrice *price;
    const CvmValue *x;
    const Segment *s;
    const char *p;
    CvmUsage *usage;
    CvmWorker *w;
    Request r;
    Answer a;
    Frame *f;
    size_t width, words, items;
    f = frame;
    w = f->w;
    rules = w->request->rules;
    if (!SAME(at,f->system)) return malformed(f);
    s = v->segments+at.seg;
    if (at.off >= s->used) return malformed(f);
    x = s->data+at.off;
    if (x->kind != CVM_FELT) return malformed(f);
    f->sys = select_syscall(w->engine,&x->as.f);
    if (f->sys < 0 || (size_t)f->sys >= rules->syscall_count ||
        !rules->syscalls[f->sys].base) {
        if (w->status == CVM_RETURNED) w->failure.syscall = x->as.f;
        return cvm_stop(w,CVM_WHY_SYSCALL,CVM_HINT);
    }
    price = rules->syscalls+f->sys;
    usage = &w->counts[f->call].syscalls[f->sys];
    if (f->sys != CVM_SYS_KECCAK) ++usage->count;
    p = table[f->sys].layout;
    width = 2;
    for (; *p; ++p) width += *p == 's' || *p == 'S' || *p == 'k' ? 2 : 1;
    if (s->used-at.off < width || x[1].kind != CVM_FELT || !FITS_WORD(x[1].as.f))
        return malformed(f);
    r.x = x+2;
    words = w->word_count;
    TRY(parse(f,table[f->sys].layout,&r));
    f->system.off += width;
    memset(&a,0,sizeof a);
    a.gas = x[1].as.f.limb[0];
    p = strchr(table[f->sys].layout,'S');
    items = p ? r.count[0] : 0;
    if (!cvm_pay(&a.gas,price,rules->syscall_prepaid,items)) {
        w->word_count = words;
        TRY(fail(f,&a,"Out of gas"));
    } else {
        usage->items += items;
        if (w->calls[f->call].metering == CVM_BY_GAS) w->gas_left = a.gas;
        TRY(act(f,&r,price->item,usage,&a));
    }
    f->sys = -1;
    return respond(f,&a);
}
