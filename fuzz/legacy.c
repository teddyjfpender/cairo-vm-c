/* A generated Cairo 0 class with hints, all six old builtins and syscalls,
 * through the embedding interface. Promises: no fault of memory or arithmetic,
 * every kind of worker gives the same receipt and memory, also with few steps
 * left, and a used worker equals a new one. */
#include "engine.h"
#include "input.h"
#include "starknet_0_14_4.h"

extern size_t guard_used[8];    /* guard.c: cells of the first segments of the last VM */

#define WORDS 600
#define HINTS 200
#define ARGS 16
#define KINDS (CVM_LEGACY_KECCAK_INPUT_15+1)
#define N(x) (sizeof(x)/sizeof *(x))

typedef struct {
    Felt code[WORDS], args[ARGS];
    CvmLegacyHint hints[HINTS];
    size_t words, count;
    size_t packets;             /* cells of the syscalls so far */
} Class;

typedef struct { CvmReceipt receipt; CvmWord digest; } Outcome;

static void add(CvmWord *digest, CvmWord x)
{
    *digest = (*digest ^ x)*0x100000001b3UL;
    *digest ^= *digest >> 29;
}

static void add_felt(CvmWord *digest, const Felt *x)
{
    int i;
    for (i = 0; i < 4; ++i) add(digest,x->limb[i]);
}

static int witness(void *context, const CvmWitness *w)
{
    CvmWord *digest;
    CvmAddr a;
    CvmValue x;
    size_t i, n;
    digest = context;
    add(digest,(CvmWord)w->final_regs.pc.seg);
    add(digest,w->final_regs.pc.off);
    add(digest,w->final_regs.ap);
    add(digest,w->final_regs.fp);
    for (i = 0; i < w->segments; ++i) {
        a.seg = (long)i;
        n = cvm_size(w->memory,a.seg);
        add(digest,n);
        for (a.off = 0; a.off < n; ++a.off) {
            x = cvm_read(w->memory,a);
            add(digest,(CvmWord)x.kind);
            if (x.kind == CVM_PTR) {
                add(digest,(CvmWord)x.as.p.seg);
                add(digest,x.as.p.off);
            } else if (x.kind) add_felt(digest,&x.as.f);
        }
    }
    return CVM_HOST_OK;
}

static int storage(void *context, const Felt *contract, const Felt *key, Felt *answer)
{
    (void)context;
    (void)contract;
    *answer = small(key->limb[0]%5);
    return CVM_HOST_OK;
}

static Outcome execute(CvmWorker *worker, CvmRequest *q)
{
    CvmCallbacks host;
    const CvmReceipt *r;
    const CvmFault *fault;
    const CvmCall *c;
    Outcome o;
    size_t i, j;
    o.digest = 1;
    memset(&host,0,sizeof host);
    host.context = &o.digest;
    host.storage = storage;
    host.witness = witness;
    q->host = &host;
    cvm_worker_call(worker,q,&o.receipt);
    q->host = NULL;
    r = &o.receipt;
    PROMISE(r->status != CVM_BAD_REQUEST && r->status != CVM_HOST_FAILED,"a good request runs");
    PROMISE(r->status != CVM_PANICKED,"a Cairo 0 class cannot panic");
    for (i = 0; i < r->calls; ++i) {
        c = cvm_call_at(worker,i);
        PROMISE(c && c->frame_count <= CVM_FRAMES,"each call has a record");
        add(&o.digest,c->own.steps);
        add(&o.digest,r->status == CVM_RETURNED ? c->own.holes : 0);
        add(&o.digest,c->pc);
        for (j = 0; j < c->frame_count; ++j) add(&o.digest,c->frames[j]);
        for (j = 0; j < c->own.builtin_count; ++j) add(&o.digest,c->own.builtins[j]);
        for (j = 0; j < c->own.syscall_count; ++j) add(&o.digest,c->own.syscalls[j].count);
        for (j = 0; j < c->result_count; ++j) add_felt(&o.digest,c->result+j);
    }
    for (i = 0; i < r->access_count; ++i) {
        add(&o.digest,r->accesses[i].kind);
        add(&o.digest,(CvmWord)r->accesses[i].apply);
        add_felt(&o.digest,&r->accesses[i].value);
    }
    fault = cvm_worker_fault(worker);
    if (fault) {
        add(&o.digest,(CvmWord)fault->kind);
        for (i = 0; i < 2; ++i) {
            add_felt(&o.digest,fault->value+i);
            add(&o.digest,(CvmWord)fault->segment[i]);
        }
    }
    return o;
}

static void same(const Outcome *a, const Outcome *b, const char *what)
{
    const CvmReceipt *x, *y;
    x = &a->receipt;
    y = &b->receipt;
    if (a->digest == b->digest && x->status == y->status &&
        x->failure.reason == y->failure.reason && x->failure.error == y->failure.error &&
        x->failure.pc == y->failure.pc && x->failure.steps == y->failure.steps &&
        x->total.steps == y->total.steps && x->calls == y->calls) return;
    fprintf(stderr,"%s: status %d, reason %d, pc %lu, then status %d, reason %d, pc %lu\n",what,
            x->status,x->failure.reason,x->failure.pc,y->status,y->failure.reason,y->failure.pc);
    PROMISE(0,what);
}

/* ---- The class ----------------------------------------------------------- */

static void op(Class *c, unsigned flags, int dst, int op0, int op1)
{
    c->code[c->words++] = small((CvmWord)(dst+32768) | (CvmWord)(op0+32768) << 16 |
                                (CvmWord)(op1+32768) << 32 | (CvmWord)flags << 48);
}

static void word(Class *c, Felt x) { c->code[c->words++] = x; }

static int local(Input *in) { return (int)below(in,24)-5; }

/* An operand as the loader makes them. Often an argument of the call. */
static CvmExpr operand(Input *in)
{
    CvmExpr r;
    memset(&r,0,sizeof r);
    r.kind = CVM_DOUBLE;
    r.a.fp = 1;
    switch (below(in,4)) {
    case 0: r.a.offset = -3; r.b.offset = (int)below(in,ARGS); break;
    case 1: r.kind = CVM_DEREF; r.a.offset = local(in); break;
    case 2: r.kind = CVM_DEREF; r.a.fp = 0; r.a.offset = (int)below(in,12)-8; break;
    default: r.a.offset = local(in); r.b.offset = (int)below(in,9)-1;
    }
    return r;
}

/* A hint at the next instruction. */
static void hint(Class *c, Input *in, CvmLegacyKind kind)
{
    CvmLegacyHint *h;
    int i;
    if (c->count == HINTS) return;
    h = c->hints+c->count++;
    memset(h,0,sizeof *h);
    h->pc = c->words;
    h->kind = kind;
    for (i = 0; i < 4; ++i) h->refs[i] = operand(in);
    if (kind == CVM_LEGACY_ALLOC || kind == CVM_LEGACY_SYSCALL || kind == CVM_LEGACY_ARC_FIRST ||
        kind == CVM_LEGACY_ARC_SECOND) h->refs[0].kind = CVM_DEREF;    /* no other form compiles */
    if (kind == CVM_LEGACY_ECDSA && below(in,4)) {      /* one of the first pairs */
        h->refs[0].kind = CVM_DEREF;
        h->refs[0].a.fp = 1;
        h->refs[0].a.offset = 2;
    }
}

/* A syscall with up to two arguments, and its answer if it has one. */
static void ask(Class *c, Input *in)
{
    static const struct { const char *name; int in, out; } calls[] = {
        {"StorageRead",1,1}, {"StorageWrite",2,0}, {"GetCallerAddress",0,1},
        {"GetContractAddress",0,1}, {"GetBlockNumber",0,1}, {"GetBlockTimestamp",0,1},
        {"GetSequencerAddress",0,1}, {"GetTxInfo",0,1}, {"GetTxSignature",0,2}};
    CvmLegacyHint *h;
    const char *s;
    Felt x;
    int i, k, at;
    if (c->count == HINTS) return;
    k = (int)below(in,N(calls));
    x = small(0);
    for (s = calls[k].name; *s; ++s) {
        for (i = 3; i; --i) x.limb[i] = x.limb[i] << 8 | x.limb[i-1] >> 56;
        x.limb[0] = x.limb[0] << 8 | (unsigned char)*s;
    }
    at = (int)c->packets;
    for (i = 0; i <= calls[k].in; ++i) {
        op(c,0x4806,0,-1,1);
        word(c,i ? value(in) : x);
        op(c,0x4002,-1,6,at+i);
    }
    op(c,0x4826,0,6,1);
    word(c,small((CvmWord)at));
    h = c->hints+c->count++;
    memset(h,0,sizeof *h);
    h->pc = c->words;
    h->kind = CVM_LEGACY_SYSCALL;
    h->refs[0].kind = CVM_DEREF;
    h->refs[0].a.offset = -1;
    if (calls[k].out) op(c,0x4802,0,6,at+i);
    else { op(c,0x0407,-1,-1,1); word(c,small(1)); }
    c->packets += (size_t)(i+calls[k].out);
}

/* One more piece of the class. The first seven locals point to the builtins and
 * the packets. Runs of loads and stores are what the fast loop joins. */
static void piece(Class *c, Input *in)
{
    unsigned source;
    int i, n, a, b, d;
    if (below(in,3) == 2) hint(c,in,(CvmLegacyKind)below(in,KINDS));
    source = below(in,2) ? 8 : 16;                      /* op1 at fp or ap */
    n = 1+(int)below(in,6);
    a = local(in);
    b = source == 8 ? local(in) : -1-(int)below(in,5);
    d = (int)below(in,16);
    switch (below(in,14)) {
    case 0: op(c,0x4806,0,-1,1); word(c,value(in)); break;              /* [ap++] = imm */
    case 1: op(c,0x4826,0,a,1); word(c,value(in)); break;               /* = [fp+a]+imm */
    case 2: op(c,0x4802 | source,0,-1,b); break;                        /* a copy */
    case 3: op(c,(below(in,2) ? 0x4822 : 0x4842) | source,0,a,b); break;
    case 4: op(c,(below(in,2) ? 0x4821 : 0x4841) | source,a,0,b); break; /* solve for op0 */
    case 5: op(c,(below(in,2) ? 0x4022 : 0x4042) | source,d,a,b); break;
    case 6: b = (int)below(in,6); for (i = 0; i < n; ++i) op(c,0x4802,0,a,b+i); break;
    case 7: b = (int)below(in,4); for (i = 0; i < n; ++i) op(c,0x4003,d+i,a,b+i); break;
    case 8: op(c,0x0407,-1,-1,1); word(c,small((CvmWord)n)); break;     /* ap += n */
    case 9: op(c,0x0207,d,-1,1); word(c,small(2)); break;               /* a branch to the next */
    case 10:                                                            /* a function that returns */
        op(c,0x1104,0,1,1); word(c,small(4));
        op(c,0x0107,-1,-1,1); word(c,small(3));
        op(c,0x208b,-2,-1,-1);
        break;
    case 11: for (i = 0; i < n; ++i) op(c,0x4812,0,-1,-1); break;       /* the same again */
    case 12: ask(c,in); break;
    default: hint(c,in,CVM_LEGACY_ECDSA); op(c,0x0407,-1,-1,1); word(c,small(1));
    }
}

static CvmClass *build(const CvmEngine *engine, const Class *c, size_t words)
{
    static const CvmBuiltin all[] = {CVM_PEDERSEN, CVM_RANGE128, CVM_ECDSA, CVM_BITWISE,
                                     CVM_EC_OP, CVM_POSEIDON};
    CvmClassError wrong;
    CvmClass *image;
    CvmEntry e;
    memset(&e,0,sizeof e);
    e.kind = CVM_EXTERNAL;
    e.selector = small(1);
    e.count = N(all);
    memcpy(e.builtins,all,sizeof all);
    if (cvm_legacy_compile(engine,c->code,words,c->hints,c->count,&e,1,NULL,0,&image,&wrong)) {
        fprintf(stderr,"%s %lu: %s\n",wrong.what ? wrong.what : "",(CvmWord)wrong.index,wrong.reason);
        PROMISE(0,"a generated class compiles");
    }
    return image;
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static const CvmWord flags[] = {CVM_WORKER_CHECKED|CVM_WORKER_TRACE,CVM_WORKER_CHECKED,
                                    CVM_WORKER_TRACE,0};
    static CvmEngine *engine;
    static Class c;
    static const CvmWord widths[] = {3,1,2,5,7,6};
    Input in;
    CvmLimits limits;
    CvmWorker *workers[N(flags)];
    CvmBlockInfo block;
    CvmTxInfo tx;
    CvmClass *image;
    CvmRequest q;
    Outcome first, next;
    CvmWord budgets[3], ends[N(widths)];
    size_t i, k, words, hints, packets, pieces;
    in.data = data;
    in.left = size;
    if (!engine) PROMISE(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine),
                         "an engine is created");
    memset(&limits,0,sizeof limits);
    limits.steps = 4096;
    limits.stack = 1024;
    limits.cells = 512;
    limits.builtin_cells = 256;
    limits.segments = 32;
    limits.calls = 8;
    limits.accesses = 64;
    limits.dict_keys = limits.dict_accesses = 64;
    limits.gates = 16;
    limits.words = 4096;
    for (i = 0; i < N(flags); ++i) {
        limits.flags = flags[i];
        PROMISE(!cvm_worker_create(engine,&limits,workers+i),"a worker is created");
    }
    memset(&block,0,sizeof block);
    block.number = 1000;
    memset(&tx,0,sizeof tx);
    tx.version = small(1);
    tx.chain_id = small(1);
    tx.signature = c.args;
    tx.signature_count = 2;
    memset(&q,0,sizeof q);
    q.rules = &starknet_0_14_4;
    q.code.metering = CVM_BY_STEPS;
    q.steps = 2000;
    q.mode = CVM_EXECUTE;
    q.kind = CVM_EXTERNAL;
    q.selector = small(1);
    q.caller = small(3);
    q.contract = small(5);
    q.args = c.args;
    q.count = ARGS;
    q.block = &block;
    q.tx = &tx;
    c.words = c.count = c.packets = 0;
    for (i = 0; i < ARGS; ++i) c.args[i] = value(&in);
    for (i = 0; i < 7; ++i) op(&c,0x4802,0,-5,(int)((i+1)%7)); /* builtins, then the packets */
    /* A piece that ends the call stays out, or nothing behind it would run. */
    for (pieces = 0; pieces < 150 && in.left && c.words < WORDS-40; ++pieces) {
        words = c.words;
        hints = c.count;
        packets = c.packets;
        piece(&c,&in);
        c.code[c.words] = small(0);                     /* no instruction */
        q.code.image = image = build(engine,&c,c.words+1);
        first = execute(workers[0],&q);
        next = execute(workers[3],&q);
        same(&first,&next,"checked and fast worker, unfinished class");
        cvm_class_destroy(image);
        if (first.receipt.failure.pc != c.words && bytes(&in,2)%2048 != 2047) {
            c.words = words;
            c.count = hints;
            c.packets = packets;
        }
    }
    /* Return the builtins behind their last cells, at a place without earlier writes. */
    c.code[c.words] = small(0);
    q.code.image = image = build(engine,&c,c.words+1);
    execute(workers[0],&q);
    for (i = 0; i < N(widths); ++i)
        ends[i] = (guard_used[i+2]+widths[i]-1)/widths[i]*widths[i];
    cvm_class_destroy(image);
    op(&c,0x0407,-1,-1,1);
    word(&c,small(32));
    op(&c,0x4826,0,6,1);                                /* behind the packets */
    word(&c,small(c.packets));
    for (i = 0; i < N(widths); ++i) {
        op(&c,0x4826,0,(int)i,1);
        word(&c,small(ends[i]));
    }
    op(&c,0x4806,0,-1,1);
    word(&c,small(0));
    word(&c,small(0x480a7ffd7fff8000UL));
    word(&c,small(0x208b7fff7fff7ffeUL));
    q.code.image = image = build(engine,&c,c.words);
    budgets[0] = q.steps;
    budgets[1] = budgets[2] = 1;
    for (k = 0; k < N(budgets); ++k) {
        q.steps = budgets[k];
        first = execute(workers[0],&q);
        for (i = 1; i < N(flags); ++i) {
            next = execute(workers[i],&q);
            same(&first,&next,"two kinds of workers");
        }
        if (k) continue;
        budgets[1] = 1+bytes(&in,2)%(first.receipt.total.steps+first.receipt.failure.steps+1);
        budgets[2] = 1+budgets[1]/2;
        for (i = 0; i < N(flags); ++i) {
            cvm_worker_destroy(workers[i]);
            limits.flags = flags[i];
            PROMISE(!cvm_worker_create(engine,&limits,workers+i),"a worker is created");
            next = execute(workers[i],&q);
            same(&first,&next,"new and used worker");
        }
    }
    cvm_class_destroy(image);
    for (i = 0; i < N(flags); ++i) cvm_worker_destroy(workers[i]);
    return 0;
}
