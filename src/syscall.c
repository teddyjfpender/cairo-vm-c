/* Syscalls: read a packet, charge for it, act and write the answer. */
#include <string.h>
#include "info.h"

#define RATE 17                 /* words in one round of Keccak */

/* Request layouts. f: any felt. a: an address or storage key, below 2^251.
 * z: the storage domain, zero. h: half of a 256-bit number. b: 0 or 1.
 * n: 64-bit number. p: a pointer. k: two pointers. s: a span of felts, copied
 * for the receipt. A capital S has the items that the price counts. */
static const struct { const char *name, *layout; } table[] = {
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
ENSURE(every_syscall_has_a_layout,sizeof table/sizeof *table == CVM_SYS_COUNT);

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

static const char *const legacy_names[] = {
    "DelegateCall", "DelegateL1Handler", "GetBlockNumber", "GetBlockTimestamp",
    "GetCallerAddress", "GetContractAddress", "GetSequencerAddress",
    "GetTxInfo", "GetTxSignature", "LibraryCallL1Handler"
};
ENSURE(all_legacy_names,sizeof legacy_names/sizeof *legacy_names+CVM_SYS_COUNT ==
       CVM_SYS_WITH_LEGACY);

CVM_COLD
void cvm_syscall_names(Felt names[CVM_SYS_WITH_LEGACY])
{
    int i;
    for (i = 0; i < CVM_SYS_COUNT; ++i) cvm_text(names+i,table[i].name);
    for (; i < CVM_SYS_WITH_LEGACY; ++i) cvm_text(names+i,legacy_names[i-CVM_SYS_COUNT]);
}

int cvm_syscall_items(size_t sys) { return strpbrk(table[sys].layout,"Sk") != NULL; }

/* The request is wrong in this cell. x is the value at fault, if there is one. */
CVM_COLD
static CvmError malformed(Frame *f, size_t cell, const CvmValue *x)
{
    CvmFailure *failure;
    if (f->w->status == CVM_RETURNED) {
        failure = &f->w->failure;
        failure->cell = cell;
        if (x && x->kind == CVM_FELT) failure->value = x->as.f;
    }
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
    if (next >= f->vm->count) return cvm_over(f->w,"limits.segments");
    s = f->vm->segments+next;
    if (n > s->cap) return cvm_over(f->w,"limits.cells");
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

CVM_COLD
static CvmError fail(Frame *f, Answer *a, const char *why)
{
    a->failed = 1;
    a->count = 0;
    return add_span(f,a,NULL,0,why,0);
}

/* The cells between two pointers, checked to exist. Not their kinds. */
static int cells(Frame *f, const CvmValue *x, const CvmValue **data, size_t *n)
{
    const Segment *s;
    CvmAddr a, b, i;
    if (x[0].kind != CVM_PTR || x[1].kind != CVM_PTR) return 0;
    a = x[0].as.p;
    b = x[1].as.p;
    if ((size_t)a.seg >= f->vm->count || a.seg != b.seg || a.off > b.off) return 0;
    *n = b.off-a.off;
    if (!f->image->legacy && a.seg == PRICES(f))
        for (i = a; i.off < b.off; ++i.off) if (cvm_price_lacks(f,i)) {
            (void)cvm_stop(f->w,CVM_WHY_PRICE,CVM_MISSING);
            return 0;
        }
    s = f->vm->segments+a.seg;
    if (b.off > s->used) return 0;
    if (a.seg) *data = s->data+a.off;
    else if (b.off <= f->vm->program->count) *data = f->vm->program->image+a.off;
    else if (a.off >= f->vm->program->count) *data = s->data+(a.off-f->vm->program->count);
    else {
        /* From the code into what a Cairo 0 class wrote behind it: these do not
         * lie together here. In Cairo 1 a pointer is between them, no felt. */
        if (f->image->legacy) (void)cvm_stop(f->w,CVM_WHY_RETURN,CVM_LIMIT);
        return 0;
    }
    return 1;
}

/* Deprecated arrays are (length, pointer). An empty one may use a null
 * felt instead of a pointer. Reuse the bounded span reader for the rest. */
static int legacy_array(Frame *f, const CvmValue *x, const CvmValue **data, size_t *n)
{
    CvmValue ends[2];
    if (x->kind != CVM_FELT || !FITS_WORD(x->as.f)) return 0;
    if (!x->as.f.limb[0]) { *n = 0; return 1; }
    if (x[1].kind != CVM_PTR) return 0;
    ends[0] = ends[1] = x[1];
    ends[1].as.p.off += x->as.f.limb[0];
    return cells(f,ends,data,n);
}

/* Exactly n numbers below 2^bits from the pointer in argument i on. */
static CvmError numbers(Frame *f, const Request *r, size_t i, CvmWord *out, size_t n, int bits)
{
    const CvmValue *data;
    CvmValue ends[2];
    size_t got;
    ends[0] = ends[1] = r->x[i];
    if (ends[0].kind != CVM_PTR || ends[0].as.p.off > ULONG_MAX-n)
        return malformed(f,i+2,ends);
    ends[1].as.p.off += n;
    if (!cells(f,ends,&data,&got)) return malformed(f,i+2,NULL);
#if defined(CVM_USE_SIMD) && defined(__AVX2__)
    {
        /* Only inspect a union payload after its felt tag is known.
         * OR preserves every out-of-range bit. On any mismatch scan
         * again in order for the exact first malformed cell and value.
         * Only the private SHA scratch buffer has been touched. */
        typedef CvmWord Limbs __attribute__((vector_size(32)));
        Limbs all = {0}, word;
        size_t j;
        for (j = 0; j < n; ++j) {
            if (data[j].kind != CVM_FELT) break;
            memcpy(&word,data[j].as.f.limb,sizeof word);
            all |= word;
            out[j] = word[0];
        }
        if (j == n && !(all[1] | all[2] | all[3]) &&
            (bits == 64 || !(all[0] >> bits))) return CVM_OK;
    }
#endif
    for (; n--; ++data, ++out) {
        if (data->kind != CVM_FELT || !FITS_WORD(data->as.f) ||
            (bits < 64 && data->as.f.limb[0] >> bits)) return malformed(f,i+2,data);
        *out = data->as.f.limb[0];
    }
    return CVM_OK;
}

/* Check the packet against its layout. Copy the spans. */
static CvmError parse(Frame *f, const char *layout, Request *r)
{
    const CvmValue *x, *data;
    const Felt *v;
    Felt *copy;
    size_t i, n, at;
    int spans, good;
    data = NULL;
    spans = 0;
    for (x = r->x; *layout; ++layout, ++x) {
        at = (size_t)(x-r->x)+(f->image->legacy ? 1 : 2);
        if (*layout == 'p') {
            if (x->kind != CVM_PTR) return malformed(f,at,x);
            continue;
        }
        if (*layout == 'k') {
            if (x[0].kind != CVM_PTR) return malformed(f,at,x);
            if (x[1].kind != CVM_PTR) return malformed(f,at+1,x+1);
            ++x;
            continue;
        }
        if (*layout == 's' || *layout == 'S') {
            /* Two equal felts are how Starknet writes an empty span. */
            if (f->image->legacy) {
                if (!legacy_array(f,x,&data,&n)) return malformed(f,at,x);
            } else if (x[0].kind == CVM_FELT && cvm_equal(x,x+1)) n = 0;
            else if (!cells(f,x,&data,&n)) return malformed(f,at,x);
            copy = cvm_words(f->w,n);
            if (!copy) return CVM_LIMIT;
            for (i = 0; i < n; ++i) {
                if (data[i].kind != CVM_FELT) return malformed(f,at,data+i);
                copy[i] = data[i].as.f;
            }
            r->data[spans] = copy;
            r->count[spans++] = n;
            ++x;
            continue;
        }
        if (x->kind != CVM_FELT) return malformed(f,at,x);
        v = &x->as.f;
        switch (*layout) {
        case 'a': good = !(v->limb[3] >> 59); break;
        case 'z': good = FITS_WORD(*v) && !v->limb[0]; break;
        case 'b': good = FITS_WORD(*v) && v->limb[0] < 2; break;
        case 'n': good = FITS_WORD(*v); break;
        case 'h': good = !(v->limb[3] | v->limb[2]); break;
        default: good = 1;
        }
        if (!good) {
            /* Classify only after checking the tag and exact layout.
             * A hole or a pointer must not masquerade as a zero felt. */
            if (f->w->status == CVM_RETURNED) {
                CvmFault *fault = &f->w->fault;
                switch (*layout) {
                case 'z': fault->kind = CVM_FAULT_DOMAIN; break;
                case 'a': fault->kind = CVM_FAULT_KEY; break;
                case 'b': fault->kind = f->sys == CVM_SYS_DEPLOY ?
                              CVM_FAULT_DEPLOY : CVM_FAULT_PARITY; break;
                case 'n': fault->kind = CVM_FAULT_BLOCK; break;
                default: break;
                }
            }
            return malformed(f,at,x);
        }
    }
    return CVM_OK;
}

/* ---- Calls ------------------------------------------------------------- */

static int validating(const Frame *f)
{
    return f->w->request->mode == CVM_VALIDATE;
}

/* A call that this syscall wants. */
static Target target(const Frame *f, CvmWord kind)
{
    Target t;
    memset(&t,0,sizeof t);
    t.kind = kind;
    t.via = (CvmWord)f->sys;
    return t;
}

/* Run t with all gas that is left and hand its result to the caller. */
static CvmError nested(Frame *f, Target *t, Answer *a)
{
    const CvmCall *c;
    CvmWord spent;
    size_t i = 0;
    TRY(cvm_count_steps(f));
    spent = f->w->spent;
    t->gas = a->gas;
    TRY(cvm_invoke(f->w,f,t,&i));
    c = f->w->calls+i;
    a->gas -= c->gas_used;
    /* Starknet notes the counter again after a constructor that has code. */
    if (t->kind == CVM_CONSTRUCTOR && c->metering == CVM_BY_GAS) f->w->gas_left = a->gas;
    a->failed = c->status != CVM_RETURNED;
    if (a->failed && t->kind == CVM_CONSTRUCTOR)
        return cvm_stop(f->w,CVM_WHY_CONSTRUCTOR,CVM_HINT);
    if (a->failed && (f->w->request->flags & CVM_ABORT_INNER_FAILURE))
        return cvm_stop(f->w,CVM_WHY_VM,CVM_ASSERT);
    if (f->image->legacy) {
        /* A deprecated call cannot catch failure. Deploy has two literal
         * zero cells, even when the constructor returned data. */
        if (a->failed) return cvm_stop(f->w,CVM_WHY_VM,CVM_ASSERT);
        if (t->kind == CVM_CONSTRUCTOR) {
            add_half(a,0,0);
            add_half(a,0,0);
        } else {
            TRY(add_span(f,a,c->result,c->result_count,NULL,1));
            a->count -= 2;
            add_half(a,c->result_count,0);
            add_pointer(a,f->host.next_segment-1,0);
        }
    } else {
        TRY(add_span(f,a,c->result,c->result_count,a->failed ? "ENTRYPOINT_FAILED" : NULL,
                     !a->failed));
    }
    f->cut = f->w->spent != spent;
    return CVM_OK;
}

/* No call can start below f. Starknet says so before it misses a contract. */
static int deepest(const Frame *f)
{
    return f->w->calls[f->call].depth == f->w->request->rules->max_depth;
}

static CvmError call_contract(Frame *f, const Request *r, Answer *a)
{
    const CvmCall *c;
    Target t;
    c = f->w->calls+f->call;
    t = target(f,CVM_EXTERNAL);
    t.caller = c->contract;
    t.contract = r->x[0].as.f;
    t.selector = r->x[1].as.f;
    t.args = r->data[0];
    t.count = r->count[0];
    TRY(cvm_class_at(f->w,&t.contract,&t.class_hash));
    if (validating(f) && !cvm_same(&t.contract,&c->contract))
        return cvm_stop(f->w,CVM_WHY_VALIDATE,CVM_HINT);
    if (f->w->request->rules->call_execute == CVM_FORBIDDEN &&
        cvm_same(&t.selector,&execute)) return fail(f,a,"Invalid argument");
    if (cvm_zero(&t.class_hash) && !deepest(f)) return cvm_refuse(f->w,&t,CVM_WHY_NO_CONTRACT);
    return nested(f,&t,a);
}

static CvmError library_call(Frame *f, const Request *r, Answer *a)
{
    const CvmCall *c;
    Target t;
    c = f->w->calls+f->call;
    t = target(f,f->sys == CVM_SYS_LIBRARY_CALL_L1_HANDLER ||
               f->sys == CVM_SYS_DELEGATE_L1_HANDLER ? CVM_L1_HANDLER : CVM_EXTERNAL);
    t.caller = c->caller;
    t.contract = c->contract;
    if (f->sys == CVM_SYS_DELEGATE_CALL || f->sys == CVM_SYS_DELEGATE_L1_HANDLER)
        TRY(cvm_class_at(f->w,&r->x[0].as.f,&t.class_hash));
    else t.class_hash = r->x[0].as.f;
    t.selector = r->x[1].as.f;
    t.args = r->data[0];
    t.count = r->count[0];
    return nested(f,&t,a);
}

static CvmError deploy(Frame *f, const Request *r, Answer *a)
{
    const CvmCallbacks *host;
    const CvmCode *code;
    CvmDeploy d;
    Target t;
    Felt old;
    CvmWorker *w;
    int status;
    w = f->w;
    host = w->host;
    if (validating(f) && w->request->rules->validate_deploy == CVM_FORBIDDEN)
        return cvm_stop(w,CVM_WHY_VALIDATE,CVM_HINT);
    memset(&d,0,sizeof d);
    t = target(f,CVM_CONSTRUCTOR);
    t.caller = w->calls[f->call].contract;
    if (!r->x[4].as.f.limb[0]) d.deployer = t.caller;
    d.class_hash = t.class_hash = r->x[0].as.f;
    d.salt = r->x[1].as.f;
    d.args = t.args = r->data[0];
    d.count = t.count = r->count[0];
    if (!host || !host->deploy_address)
        return cvm_blame(w,"host.deploy_address",CVM_WHY_NO_CALLBACK);
    cvm_unanswered(&t.contract);
    /* The standard rule ignores host context. Use the immutable engine
     * table for its entire hash chain. Every custom rule still receives
     * its original context, and both answers undergo the same checks. */
    if (host->deploy_address == cvm_deploy_address && w->engine->pedersen)
        status = cvm_deploy_with_table(w->engine->pedersen,&d,&t.contract);
    else
        status = host->deploy_address(host->context,&d,&t.contract);
    TRY(cvm_answer(w,"host.deploy_address",status,0));
    if (cvm_zero(&t.contract) || t.contract.limb[3] >> 59)
        return cvm_blame(w,"host.deploy_address",CVM_WHY_HOST_FAIL);
    TRY(cvm_class_at(w,&t.contract,&old));
    if (!cvm_zero(&old)) return cvm_refuse(w,&t,CVM_WHY_ADDRESS_TAKEN);
    TRY(cvm_code_of(w,&t.class_hash,&t,&code));
    TRY(cvm_set_class(w,f->call,CVM_ACCESS_DEPLOY,&t.contract,&t.class_hash));
    add_felt(a,&t.contract);
    return nested(f,&t,a);
}

CVM_COLD
static CvmError meta_tx(Frame *f, const Request *r, Answer *a)
{
    const CvmCallbacks *host;
    CvmTxInfo info;
    CvmMetaTx m;
    Target t;
    CvmWorker *w;
    w = f->w;
    host = w->host;
    if (validating(f)) return cvm_stop(w,CVM_WHY_VALIDATE,CVM_HINT);
    if (!cvm_same(&r->x[1].as.f,&execute)) return fail(f,a,"Invalid argument");
    if (!host || !host->meta_tx) return cvm_blame(w,"host.meta_tx",CVM_WHY_NO_CALLBACK);
    memset(&m,0,sizeof m);
    memset(&info,0,sizeof info);
    m.contract = r->x[0].as.f;
    m.selector = r->x[1].as.f;
    m.args = r->data[0];
    m.count = r->count[0];
    m.signature = r->data[1];
    m.signature_count = r->count[1];
    /* Version zero, or its form for a simulation: 2^128. */
    info.version.limb[2] = f->tx->version.limb[2];
    info.chain_id = f->tx->chain_id;
    info.account = m.contract;
    info.signature = m.signature;
    info.signature_count = m.signature_count;
    cvm_unanswered(&info.hash);
    TRY(cvm_answer(w,"host.meta_tx",host->meta_tx(host->context,&m,&info),0));
    if (cvm_tx_fault(&info) || info.version.limb[0])
        return cvm_blame(w,"host.meta_tx",CVM_WHY_HOST_FAIL);
    t = target(f,CVM_EXTERNAL);
    t.contract = m.contract;
    t.selector = m.selector;
    t.args = m.args;
    t.count = m.count;
    t.tx = &info;
    TRY(cvm_class_at(w,&t.contract,&t.class_hash));
    if (cvm_zero(&t.class_hash) && !deepest(f)) return cvm_refuse(w,&t,CVM_WHY_NO_CONTRACT);
    return nested(f,&t,a);
}

/* ---- Information ------------------------------------------------------- */

/* While validating, a contract must not learn the exact block. */
static CvmBlockInfo shown_block(const Frame *f)
{
    const CvmRules *rules;
    CvmBlockInfo b;
    b = *f->w->request->block;
    if (!validating(f)) return b;
    rules = f->w->request->rules;
    b.number -= b.number%rules->validate_block_unit;
    b.timestamp -= b.timestamp%rules->validate_time_unit;
    memset(&b.sequencer,0,sizeof b.sequencer);
    return b;
}

/* One read-only segment holds everything. It is complete before the contract
 * gets the pointer. */
static CvmError execution_info(Frame *f, Answer *a)
{
    CvmBlockInfo block;
    CvmTxInfo tx;
    Segment *s;
    size_t n;
    if (!f->info) {
        tx = cvm_tx_shown(f->tx,f->shown);
        n = cvm_info_size(&tx,f->w->limits.cells);
        if (!n) return cvm_over(f->w,"limits.cells");
        TRY(segment(f,n,&f->info));
        s = f->vm->segments+f->info;
        block = shown_block(f);
        cvm_info_write(s->data,(long)f->info,&block,&tx,f->w->calls+f->call);
        s->used = s->cap = n;
        f->machine->touch.whole[f->info] = 1;
    }
    add_pointer(a,f->info,CVM_INFO_AT);
    return CVM_OK;
}

/* Has the caller given what this syscall shows to the contract? */
static CvmError given(Frame *f)
{
    if (!f->w->request->block && (f->sys == CVM_SYS_GET_EXECUTION_INFO ||
                                  f->sys == CVM_SYS_GET_BLOCK_HASH))
        return cvm_blame(f->w,"block",CVM_WHY_NO_BLOCK);
    /* Only the first block of a chain has the number zero. */
    if (f->sys == CVM_SYS_GET_BLOCK_HASH && !f->w->request->block->number)
        return cvm_blame(f->w,"block.number",CVM_WHY_NO_BLOCK);
    if (!f->tx && (f->sys == CVM_SYS_GET_EXECUTION_INFO || f->sys == CVM_SYS_META_TX_V0))
        return cvm_blame(f->w,"tx",CVM_WHY_NO_TX);
    return CVM_OK;
}

static CvmError block_hash(Frame *f, CvmWord number, Answer *a)
{
    CvmWord now, lag;
    Felt hash;
    now = f->w->request->block->number;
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
    if (!cells(f,r->x,&data,&n)) return malformed(f,2,NULL);
    for (i = 0; i < n; ++i)
        if (data[i].kind != CVM_FELT || !FITS_WORD(data[i].as.f))
            return malformed(f,2,data+i);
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
    CvmValue x;
    int i, bits;
    bits = wide ? 64 : 32;
    TRY(numbers(f,r,1,block,16,bits));
    TRY(numbers(f,r,0,state,8,bits));
    if (wide) cvm_sha512_block(state,block);
    else cvm_sha256_block(state,block);
    if (!f->sha[wide]) TRY(segment(f,8,f->sha+wide));
    s = f->vm->segments+f->sha[wide];
    if (s->cap-s->used < 8) return cvm_over(f->w,"limits.cells");
    add_pointer(a,f->sha[wide],s->used);
    memset(&x,0,sizeof x);
    x.kind = CVM_FELT;
    for (i = 0; i < 8; ++i) {
        x.as.f.limb[0] = state[i];
        s->data[s->used+i] = x;
    }
    s->used += 8;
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
    if (f->w->point_count == f->w->limits.points) return cvm_over(f->w,"limits.points");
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
        if (!p) return malformed(f,2,NULL);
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
            if (!p) return malformed(f,3,NULL);
            q.b = *p;
        } else {
            q.op = CVM_SECP_MUL;
            q.scalar = wide(r->x+1);
        }
    }
    if (any) {
        host = f->w->host;
        if (!host || !host->secp) return cvm_blame(f->w,"host.secp",CVM_WHY_NO_CALLBACK);
        memset(&out,0xff,sizeof out);   /* no answer yet */
        code = host->secp(host->context,&q,&out);
        TRY(cvm_answer(f->w,"host.secp",code,optional));
        if (code == CVM_HOST_NONE) {
            add_half(a,1,0);
            add_half(a,0,0);
            return CVM_OK;
        }
        if (!below(&out.x,primes+q.curve) || !below(&out.y,primes+q.curve))
            return cvm_blame(f->w,"host.secp",CVM_WHY_HOST_FAIL);
    }
    if (optional) add_half(a,0,0);
    return add_point(f,q.curve,&out,a);
}

/* ---- Dispatch ---------------------------------------------------------- */

/* Is n over this limit of the rules? Then the transaction ends. */
static CvmError within(CvmWorker *w, size_t n, CvmWord most, const char *rule)
{
    if (n <= most) return CVM_OK;
    if (w->status == CVM_RETURNED) w->failure.value.limb[0] = n;
    return cvm_blame(w,rule,CVM_WHY_EVENT);
}

static CvmError emit(Frame *f, const Request *r)
{
    const CvmRules *rules;
    rules = f->w->request->rules;
    TRY(within(f->w,f->w->emitted+1,rules->max_events,"rules.max_events"));
    TRY(within(f->w,r->count[0],rules->max_event_keys,"rules.max_event_keys"));
    TRY(within(f->w,r->count[1],rules->max_event_data,"rules.max_event_data"));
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
    /* No default: the compiler names a syscall that is not listed. */
    switch ((CvmSys)f->sys) {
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
        TRY(cvm_code_of(w,x,NULL,&code));
        if (!f->image->legacy && code->image->legacy)
            return cvm_stop(w,CVM_WHY_ARGUMENT,CVM_OPERAND);
        return cvm_set_class(w,f->call,CVM_ACCESS_REPLACE,&w->calls[f->call].contract,x);
    case CVM_SYS_GET_CLASS_HASH_AT:
        if (validating(f)) return cvm_stop(w,CVM_WHY_VALIDATE,CVM_HINT);
        TRY(cvm_class_at(w,x,&value));
        add_felt(a,&value);
        return cvm_log_access(w,f->call,CVM_ACCESS_CLASS_HASH,x,NULL,&value);
    case CVM_SYS_GET_BLOCK_HASH: return block_hash(f,x->limb[0],a);
    case CVM_SYS_SEND_MESSAGE_TO_L1:
        if (w->request->rules->any_l1_address == CVM_FORBIDDEN &&
            (x->limb[3] || x->limb[2] >> 32)) {
            if (w->status == CVM_RETURNED) w->fault.kind = CVM_FAULT_L1;
            return malformed(f,f->image->legacy ? 1 : 2,r->x);
        }
        return cvm_add_message(w,f->call,x,r->data[0],r->count[0]);
    case CVM_SYS_KECCAK: return keccak(f,r,item,usage,a);
    case CVM_SYS_SHA256_PROCESS_BLOCK: return sha(f,r,0,a);
    case CVM_SYS_SHA512_PROCESS_BLOCK: return sha(f,r,1,a);
    case CVM_SYS_SECP256K1_ADD: case CVM_SYS_SECP256K1_GET_POINT_FROM_X:
    case CVM_SYS_SECP256K1_GET_XY: case CVM_SYS_SECP256K1_MUL: case CVM_SYS_SECP256K1_NEW:
    case CVM_SYS_SECP256R1_ADD: case CVM_SYS_SECP256R1_GET_POINT_FROM_X:
    case CVM_SYS_SECP256R1_GET_XY: case CVM_SYS_SECP256R1_MUL: case CVM_SYS_SECP256R1_NEW:
        return secp(f,r,a);
    case CVM_SYS_COUNT: break;
    }
    return cvm_stop(w,CVM_WHY_SYSCALL,CVM_HINT);
}

/* Write gas, flag and the rest behind the request. */
static CvmError respond(Frame *f, const Answer *a)
{
    CvmValue out[6];
    Segment *s;
    CvmValue *dst;
    int i, n;
    s = f->vm->segments+f->system.seg;
    n = a->count+2;
    dst = out;
    /* A fresh, complete response has no possible conflicts. Emit it
     * in place. Otherwise keep ordered writes and their partial effects. */
    if (s->used == f->system.off && s->cap-s->used >= (size_t)n)
        dst = s->data+s->used;
    memset(dst,0,2*sizeof *dst);
    dst[0].kind = dst[1].kind = CVM_FELT;
    dst[0].as.f.limb[0] = a->gas;
    dst[1].as.f.limb[0] = (CvmWord)a->failed;
    for (i = 2; i < n; ++i) dst[i] = a->cells[i-2];
    if (dst != out) {
        s->used += (size_t)n;
        f->system.off = s->used;
        return CVM_OK;
    }
    /* The program has written ahead. It must have guessed right. */
    for (i = 0; i < n; ++i, ++f->system.off) TRY(cvm_write(f->vm,f->system,out[i]));
    return CVM_OK;
}

static int select_syscall(const CvmEngine *e, const Felt *x, int count)
{
    int i;
    for (i = 0; i < count; ++i)
        if (e->names[i].limb[0] == x->limb[0] && cvm_same(e->names+i,x)) return i;
    return -1;
}

CvmError cvm_answer_syscall(void *frame, Cvm *v, CvmAddr at)
{
    const CvmRules *rules;
    CvmPrice price;
    const CvmValue *x;
    const Segment *s;
    const char *p;
    CvmUsage *usage;
    CvmWorker *w;
    Request r;
    Answer a;
    CvmError err;
    Frame *f;
    size_t width, words, items;
    int pointers;
    f = frame;
    w = f->w;
    rules = w->request->rules;
    if (!SAME(at,f->system)) return malformed(f,0,NULL);
    s = v->segments+at.seg;
    if (at.off >= s->used) return malformed(f,0,NULL);
    x = s->data+at.off;
    if (x->kind != CVM_FELT) return malformed(f,0,NULL);
    f->sys = select_syscall(w->engine,&x->as.f,CVM_SYS_COUNT);
    if (f->sys < 0 || rules->syscalls[f->sys].base == CVM_NO_PRICE) {
        if (w->status == CVM_RETURNED) w->failure.syscall = x->as.f;
        return cvm_stop(w,CVM_WHY_SYSCALL,CVM_HINT);
    }
    price = rules->syscalls[f->sys];
    if (price.item == CVM_FREE) price.item = 0;
    usage = &w->counts[f->call].syscalls[f->sys];
    if (f->sys != CVM_SYS_KECCAK) ++usage->count;
    p = table[f->sys].layout;
    /* SHA and point additions have the same two-pointer packet. */
    pointers = p[0] == 'p' && p[1] == 'p' && p[2] == 0;
    if (pointers) width = 4;
    else {
        width = 2;
        for (; *p; ++p) width += *p == 's' || *p == 'S' || *p == 'k' ? 2 : 1;
    }
    items = s->used-at.off;
    if (items < 2) return malformed(f,1,NULL);
    if (x[1].kind != CVM_FELT) return malformed(f,1,x+1);
    if (!FITS_WORD(x[1].as.f)) {
        if (w->status == CVM_RETURNED) w->fault.kind = CVM_FAULT_GAS;
        return malformed(f,1,x+1);
    }
    if (items < width) return malformed(f,items,NULL);
    /* Compiled code never has more gas than it got. */
    if (x[1].as.f.limb[0] > w->calls[f->call].gas_given)
        return cvm_stop(w,CVM_WHY_RETURN,CVM_HINT);
    r.x = x+2;
    words = w->word_count;
    if (pointers) {
        if (x[2].kind != CVM_PTR) return malformed(f,2,x+2);
        if (x[3].kind != CVM_PTR) return malformed(f,3,x+3);
    } else TRY(parse(f,table[f->sys].layout,&r));
    f->system.off += width;
    memset(&a,0,sizeof a);
    a.gas = x[1].as.f.limb[0];
    p = pointers ? NULL : strchr(table[f->sys].layout,'S');
    items = p ? r.count[0] : 0;
    if (!cvm_pay(&a.gas,&price,rules->syscall_prepaid,items)) {
        w->word_count = words;
        TRY(fail(f,&a,"Out of gas"));
    } else {
        TRY(given(f));
        usage->items += items;
        if (w->calls[f->call].metering == CVM_BY_GAS) w->gas_left = a.gas;
        TRY(act(f,&r,price.item,usage,&a));
    }
    f->sys = -1;
    err = respond(f,&a);
    if (!f->cut) return err;
    /* It ran calls, so the loop has a wrong budget and must end. The loop takes
     * the limit for a failure, but call.c sees f->cut and goes on. */
    if (err) f->cut = 0;
    return err ? err : CVM_LIMIT;
}

/* ---- Cairo 0 packets --------------------------------------------------- */

static const char *legacy_layout(int sys)
{
    switch (sys) {
    case CVM_SYS_STORAGE_READ: return "a";
    case CVM_SYS_STORAGE_WRITE: return "af";
    case CVM_SYS_DELEGATE_CALL: case CVM_SYS_DELEGATE_L1_HANDLER: return "afs";
    case CVM_SYS_LIBRARY_CALL_L1_HANDLER: return "ffs";
    case CVM_SYS_EMIT_EVENT: case CVM_SYS_CALL_CONTRACT: case CVM_SYS_LIBRARY_CALL:
    case CVM_SYS_DEPLOY: case CVM_SYS_REPLACE_CLASS: case CVM_SYS_SEND_MESSAGE_TO_L1:
        return table[sys].layout;
    case CVM_SYS_GET_BLOCK_NUMBER: case CVM_SYS_GET_BLOCK_TIMESTAMP:
    case CVM_SYS_GET_CALLER_ADDRESS: case CVM_SYS_GET_CONTRACT_ADDRESS:
    case CVM_SYS_GET_SEQUENCER_ADDRESS: case CVM_SYS_GET_TX_INFO:
    case CVM_SYS_GET_TX_SIGNATURE: return "";
    default: return NULL;
    }
}

static void legacy_felt(CvmValue *x, const Felt *y)
{
    x->kind = CVM_FELT;
    x->as.f = *y;
}

/* The signature segment is shared between GetTxInfo and GetTxSignature.
 * Version overrides intentionally allocate a fresh info on every request. */
static CvmError legacy_tx(Frame *f, Answer *a)
{
    CvmTxInfo t;
    CvmValue *x;
    Segment *s;
    Felt n = {{0,0,0,0}};
    size_t i, info;
    int override;
    if (!f->tx) return cvm_blame(f->w,"tx",CVM_WHY_NO_TX);
    t = cvm_tx_shown(f->tx,f->shown);
    if (!f->signature_segment) {
        TRY(segment(f,t.signature_count,&f->signature_segment));
        s = f->vm->segments+f->signature_segment;
        for (i = 0; i < t.signature_count; ++i) legacy_felt(s->data+i,t.signature+i);
        s->used = s->cap = t.signature_count;
        f->machine->touch.whole[f->signature_segment] = 1;
    }
    if (f->sys == CVM_SYS_GET_TX_SIGNATURE) {
        add_half(a,t.signature_count,0);
        add_pointer(a,f->signature_segment,0);
        return CVM_OK;
    }
    override = t.version.limb[0] != f->tx->version.limb[0];
    info = f->info;
    if (!info || override) {
        TRY(segment(f,8,&info));
        s = f->vm->segments+info;
        s->used = s->cap = 8;
        f->machine->touch.whole[info] = 1;
        x = s->data;
        legacy_felt(x,&t.version);
        legacy_felt(x+1,&t.account);
        legacy_felt(x+2,&t.max_fee);
        n.limb[0] = t.signature_count;
        legacy_felt(x+3,&n);
        x[4].kind = CVM_PTR;
        x[4].as.p.seg = (long)f->signature_segment;
        x[4].as.p.off = 0;
        legacy_felt(x+5,&t.hash);
        legacy_felt(x+6,&t.chain_id);
        legacy_felt(x+7,&t.nonce);
        if (!override) f->info = info;
    }
    add_pointer(a,info,0);
    return CVM_OK;
}

static CvmError legacy_act(Frame *f, const Request *r, CvmUsage *usage, Answer *a)
{
    CvmBlockInfo b;
    const CvmCall *c;
    CvmWorker *w;
    Felt value;
    w = f->w;
    c = w->calls+f->call;
    switch (f->sys) {
    case CVM_SYS_STORAGE_READ:
        TRY(cvm_storage_read(w,f->call,&r->x[0].as.f,&value));
        add_felt(a,&value);
        break;
    case CVM_SYS_STORAGE_WRITE:
        return cvm_storage_write(w,f->call,&r->x[0].as.f,&r->x[1].as.f);
    case CVM_SYS_GET_CALLER_ADDRESS: add_felt(a,&c->caller); break;
    case CVM_SYS_GET_CONTRACT_ADDRESS: add_felt(a,&c->contract); break;
    case CVM_SYS_GET_BLOCK_NUMBER: case CVM_SYS_GET_BLOCK_TIMESTAMP:
    case CVM_SYS_GET_SEQUENCER_ADDRESS:
        if (validating(f) && f->sys == CVM_SYS_GET_SEQUENCER_ADDRESS)
            return cvm_stop(w,CVM_WHY_VALIDATE,CVM_HINT);
        if (!w->request->block) return cvm_blame(w,"block",CVM_WHY_NO_BLOCK);
        b = shown_block(f);
        if (f->sys == CVM_SYS_GET_SEQUENCER_ADDRESS) add_felt(a,&b.sequencer);
        else add_half(a,f->sys == CVM_SYS_GET_BLOCK_NUMBER ? b.number : b.timestamp,0);
        break;
    case CVM_SYS_GET_TX_INFO: case CVM_SYS_GET_TX_SIGNATURE: return legacy_tx(f,a);
    case CVM_SYS_DELEGATE_CALL: case CVM_SYS_DELEGATE_L1_HANDLER:
    case CVM_SYS_LIBRARY_CALL_L1_HANDLER: return library_call(f,r,a);
    default: return act(f,r,0,usage,a);
    }
    return CVM_OK;
}

CvmError cvm_legacy_syscall(void *frame, Cvm *v, CvmAddr at)
{
    Frame *f;
    CvmWorker *w;
    const Segment *s;
    const CvmValue *x;
    CvmUsage *usage;
    const char *layout, *p;
    Request r;
    Answer a;
    size_t width;
    CvmError err;
    int i;
    f = frame;
    w = f->w;
    if (!SAME(at,f->system)) return malformed(f,0,NULL);
    s = v->segments+at.seg;
    if (at.off >= s->used) return malformed(f,0,NULL);
    x = s->data+at.off;
    if (x->kind != CVM_FELT) return malformed(f,0,NULL);
    f->sys = select_syscall(w->engine,&x->as.f,CVM_SYS_WITH_LEGACY);
    layout = legacy_layout(f->sys);
    if (!layout) {
        w->failure.syscall = x->as.f;
        return cvm_stop(w,CVM_WHY_ARGUMENT,CVM_OPERAND);
    }
    usage = &w->counts[f->call].syscalls[f->sys];
    ++usage->count;
    width = 1;
    for (p = layout; *p; ++p) width += *p == 's' || *p == 'S' ? 2 : 1;
    if (s->used-at.off < width) return malformed(f,s->used-at.off,NULL);
    r.x = x+1;
    TRY(parse(f,layout,&r));
    f->system.off += width;
    if (strchr(layout,'S')) usage->items += r.count[0];
    memset(&a,0,sizeof a);
    TRY(legacy_act(f,&r,usage,&a));
    if (a.failed) return cvm_stop(w,CVM_WHY_VM,CVM_ASSERT);
    f->sys = -1;
    for (i = 0; i < a.count; ++i, ++f->system.off) {
        err = cvm_write(v,f->system,a.cells[i]);
        if (err) { f->cut = 0; return err; }
    }
    /* Just as for CASM, stop the loop to recompute a shared step budget. */
    return f->cut ? CVM_LIMIT : CVM_OK;
}
