/* The contracts, host and world of contract.h. */
#include "contract.h"
#include "shown.h"
#include "starknet_0_14_4.h"

Felt num(CvmWord n)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = n;
    return x;
}

Felt hex(const char *s)
{
    Felt x;
    assert(felt_parse(&x,s));
    return x;
}

Felt text(const char *s)
{
    char buf[70];
    size_t i;
    strcpy(buf,"0x");
    for (i = 0; s[i]; ++i) sprintf(buf+2+2*i,"%02x",(unsigned)(unsigned char)s[i]);
    return hex(buf);
}

int same(const Felt *a, Felt b)
{
    return !memcmp(a,&b,sizeof b);
}

void op(Script *s, CvmWord word)
{
    assert(s->n < sizeof s->code/sizeof *s->code);
    s->code[s->n++] = num(word);
}

void entry(Script *s, CvmWord kind, Felt selector)
{
    CvmEntry *e = s->entries+s->entry_count++;
    assert(s->entry_count <= sizeof s->entries/sizeof *s->entries);
    memset(e,0,sizeof *e);
    e->kind = kind;
    e->selector = selector;
    e->pc = s->n;
    s->cursor = s->gas = s->spent = 0;
    s->ports = s->lowered = 0;
}

void store_at(Script *s, size_t i) { op(s,0x400280007ffb7fffUL+((CvmWord)i << 32)); }

void load_from(Script *s, size_t i) { op(s,0x480280007ffb8000UL+((CvmWord)i << 32)); }

void push(Script *s, Felt x)
{
    op(s,0x480680017fff8000UL);
    s->code[s->n++] = x;
}

void put(Script *s, Felt x) { push(s,x); store_at(s,s->cursor++); }

void word(Script *s, CvmWord x) { put(s,num(x)); }

void arg(Script *s, CvmWord i)
{
    op(s,0x482680017ffc8000UL);
    op(s,i);
    store_at(s,s->cursor++);
}

void args(Script *s, CvmWord a, CvmWord b) { arg(s,a); arg(s,b); }

void copy(Script *s, size_t i) { load_from(s,i); store_at(s,s->cursor++); }

void counter(Script *s)
{
    Felt x;
    if (s->lowered) {                           /* [ap] = [ap-1-ports] */
        op(s,0x48120000UL << 32 | (0x7fffUL-(CvmWord)s->ports) << 32 | 0x7fff8000UL);
        return;
    }
    if (s->gas) load_from(s,s->gas);
    else op(s,0x480a7ffa7fff8000UL);
    if (!s->spent) return;
    op(s,0x482480017fff8000UL);                 /* [ap] = [ap-1]-spent */
    x = num(s->spent);
    assert(s->n < sizeof s->code/sizeof *s->code);
    felt_neg(s->code+s->n++,&x);
}

void spend(Script *s, CvmWord n) { s->spent += n; }

void price_pointer(Script *s)
{
    op(s,0x1104800180018000UL); op(s,4);        /* call the load */
    op(s,0x010780017fff7fffUL); op(s,4);        /* jump over it */
    assert(s->trailer_count < sizeof s->trailers/sizeof *s->trailers);
    s->trailers[s->trailer_count++] = s->n;
    op(s,0);
    op(s,0x208b7fff7fff7ffeUL);
}

void load_price(Script *s, CvmWord off)
{
    price_pointer(s);
    op(s,0x480080007fff8000UL+(off << 32));     /* [ap] = [[ap-1]+off] */
}

void ask(Script *s, const char *name)
{
    put(s,text(name));
    counter(s);
    store_at(s,s->cursor++);
}

size_t answer(Script *s, size_t size, size_t n)
{
    CvmHint *h = s->hints+s->hint_count++;
    assert(s->hint_count <= sizeof s->hints/sizeof *s->hints);
    memset(h,0,sizeof *h);
    h->pc = s->n;
    h->kind = CVM_SYSCALL;
    h->args[0].kind = CVM_ADD_IMM;
    h->args[0].a.fp = 1;
    h->args[0].a.offset = -5;
    h->args[0].imm = num(s->cursor-size);
    s->gas = s->cursor;
    s->spent = 0;
    s->cursor += n+2;
    return s->gas;
}

void hand(Script *s, CvmWord n)
{
    CvmEntry *e = s->entries+s->entry_count-1;
    /* Nothing may lie between the builtins and the counter behind them. */
    if (!s->ports && s->spent) {
        counter(s);
        s->spent = 0;
        s->lowered = 1;
    }
    op(s,0x482680017ff98000UL-((CvmWord)(e->count-1-(size_t)s->ports) << 16));
    op(s,n);
    ++s->ports;
}

void leave(Script *s, int flag, int from, CvmWord a, CvmWord b)
{
    int i;
    counter(s);
    op(s,0x482680017ffb8000UL);
    op(s,s->cursor);
    push(s,num((CvmWord)flag));
    for (i = 0; i < 2; ++i) {
        if (from == SPAN) load_from(s,a+(size_t)i);
        else {
            op(s,from == ARGS ? 0x482680017ffc8000UL : 0x482680017ffb8000UL);
            op(s,i ? b : a);
        }
    }
    op(s,0x208b7fff7fff7ffeUL);
}

static int in(const Felt *x, CvmWord base, size_t n)
{
    return x->limb[1] | x->limb[2] | x->limb[3] || x->limb[0] < base ||
        x->limb[0] >= base+n ? -1 : (int)(x->limb[0]-base);
}

/* Contract a has 1000a+k in slot k below 10. All others are empty. */
static int ask_storage(void *data, const Felt *contract, const Felt *key, Felt *value)
{
    World *w = data;
    ++w->asked[0];
    *value = num(in(key,0,10) >= 0 ? 1000*contract->limb[0]+key->limb[0] : 0);
    return w->code;
}

static int ask_class_hash(void *data, const Felt *contract, Felt *hash)
{
    World *w = data;
    int i = in(contract,1,PLACES);
    ++w->asked[1];
    *hash = num(i >= 0 && w->placed[i] >= 0 ? 100+(CvmWord)w->placed[i] : 0);
    return w->code;
}

static int ask_class_code(void *data, const Felt *hash, CvmCode *code)
{
    World *w = data;
    int i = in(hash,100,PLACES);
    ++w->asked[2];
    if (w->code) return w->code;
    if (i < 0 || !w->classes[i]) return CVM_HOST_NONE;
    code->image = w->classes[i];
    code->metering = w->metering[i];
    code->shown = w->shown[i];
    return CVM_HOST_OK;
}

static int ask_block_hash(void *data, CvmWord number, Felt *hash)
{
    World *w = data;
    ++w->asked[3];
    *hash = num(5000+number);
    return w->code;
}

/* Not Starknet's formula: tests want to know the address beforehand. */
static int ask_deploy_address(void *data, const CvmDeploy *d, Felt *contract)
{
    World *w = data;
    ++w->asked[4];
    *contract = d->salt;
    return w->code;
}

/* The transaction is written down from Starknet's rule: version 0 of the same
 * chain, sent by the called account, with its own signature and no fee. */
static int ask_meta_tx(void *data, const CvmMetaTx *m, CvmTxInfo *info)
{
    World *w = data;
    CvmTxInfo *t;
    ++w->asked[5];
    info->hash = num(7000+m->count);
    if (w->metas == 8 || m->signature_count > 16) return CVM_HOST_CANNOT;
    if (m->signature_count)
        memcpy(w->signatures[w->metas],m->signature,m->signature_count*sizeof(Felt));
    t = w->meta+w->metas;
    memset(t,0,sizeof *t);
    t->version.limb[2] = w->call.tx->version.limb[2];
    t->account = m->contract;
    t->signature = w->signatures[w->metas++];
    t->signature_count = m->signature_count;
    t->hash = num(7000+m->count);
    t->chain_id = w->call.tx->chain_id;
    return w->code;
}

/* Stands in for a curve library: it only has to be asked the right thing. */
static int ask_secp(void *data, const CvmSecp *q, CvmSecpPoint *out)
{
    World *w = data;
    ++w->asked[6];
    if (w->code) return w->code;
    memset(out,0,sizeof *out);
    out->x.limb[0] = 10*(CvmWord)q->op+(CvmWord)q->curve;
    out->y.limb[3] = q->a.x.limb[0]+q->b.x.limb[0]+q->scalar.limb[3]+(CvmWord)q->odd;
    return q->a.x.limb[0] == 404 ? CVM_HOST_NONE : CVM_HOST_OK;
}

/* What a call should be shown as its transaction: that of the MetaTxV0 around
 * it, else that of the request. A few old account classes see version 3 as
 * version 1, or without the third bound. NULL if there is none. */
static const CvmTxInfo *tx_of(const World *w, size_t call)
{
    static CvmTxInfo tx;
    const CvmCall *c;
    size_t i, k, at;
    for (at = call; at != CVM_NO_CALL; at = c->parent) {
        c = cvm_call_at(w->worker,at);
        if (c->via != CVM_SYS_META_TX_V0 || c->parent == CVM_NO_CALL) continue;
        for (i = k = 0; i < at; ++i)
            k += cvm_call_at(w->worker,i)->via == CVM_SYS_META_TX_V0;
        return w->meta+k;
    }
    if (!w->call.tx) return NULL;
    tx = *w->call.tx;
    k = cvm_call_at(w->worker,call)->class_hash.limb[0]-100;
    if (k >= PLACES || tx.version.limb[0] != 3) return w->call.tx;
    if (w->shown[k] & CVM_SHOW_VERSION_1) tx.version.limb[0] = 1;
    if (w->shown[k] & CVM_SHOW_TWO_BOUNDS) tx.bound_count = 2;
    return &tx;
}

static int see_witness(void *data, const CvmWitness *seen)
{
    World *w = data;
    CvmBlockInfo block;
    const char *wrong;
    ++w->witnesses;
    if (w->call.block) block = *w->call.block;
    if (w->call.block && w->call.mode == CVM_VALIDATE) {
        block.number -= block.number%w->call.rules->validate_block_unit;
        block.timestamp -= block.timestamp%w->call.rules->validate_time_unit;
        block.sequencer = num(0);
    }
    wrong = shown(seen,w->call.block ? &block : NULL,tx_of(w,seen->call),
                  cvm_call_at(w->worker,seen->call),&w->infos);
    if (wrong) {
        fprintf(stderr,"GetExecutionInfo shows a wrong value: %s\n",wrong);
        assert(0);
    }
    return w->look ? w->look(w,seen) : CVM_HOST_OK;
}

void open_world(World *w, const CvmLimits *limits)
{
    size_t i;
    memset(w,0,sizeof *w);
    assert(!cvm_engine_create(CVM_ABI_VERSION,0,&w->engine));
    assert(!cvm_worker_create(w->engine,limits,&w->worker));
    for (i = 0; i < PLACES; ++i) {
        w->placed[i] = -1;
        w->metering[i] = CVM_BY_GAS;
    }
    for (i = 0; i < 16; ++i) w->pool[i] = num(i);
    w->host.context = w;
    w->host.storage = ask_storage;
    w->host.class_hash = ask_class_hash;
    w->host.class_code = ask_class_code;
    w->host.block_hash = ask_block_hash;
    w->host.deploy_address = ask_deploy_address;
    w->host.meta_tx = ask_meta_tx;
    w->host.secp = ask_secp;
    w->host.witness = see_witness;
    w->call.rules = &starknet_0_14_4;
    w->call.host = &w->host;
    w->call.mode = CVM_EXECUTE;
    w->call.kind = CVM_EXTERNAL;
    w->call.contract = num(1);
    w->call.caller = num(77);
    w->call.args = w->pool;
    w->call.count = 16;
    w->call.gas = 100000000;
    w->call.steps = 1000000;
    w->block.number = 1000;
    w->info.version = num(1);
    w->info.chain_id = text("SN_TEST");
    w->call.block = &w->block;
    w->call.tx = &w->info;
}

void close_world(World *w)
{
    size_t i;
    cvm_worker_destroy(w->worker);
    for (i = 0; i < PLACES; ++i) cvm_class_destroy(w->classes[i]);
    cvm_engine_destroy(w->engine);
}

void place(World *w, int i, Script *s)
{
    size_t k;
    for (k = 0; k < s->trailer_count; ++k)
        s->code[s->trailers[k]] = num(0x480080007fff8000UL+
            ((CvmWord)(s->n+1-(s->trailers[k]-2)) << 32));
    assert(!cvm_class_compile(w->engine,s->code,s->n,s->hints,s->hint_count,
                              s->entries,s->entry_count,w->classes+i,NULL));
    w->placed[i] = i;
}

CvmStatus run(World *w, int i, Felt selector)
{
    memset(w->asked,0,sizeof w->asked);
    w->witnesses = w->infos = w->metas = 0;
    w->call.code.image = w->classes[w->placed[i]];
    w->call.code.metering = w->metering[w->placed[i]];
    w->call.code.shown = w->shown[w->placed[i]];
    w->call.class_hash = num(100+(CvmWord)w->placed[i]);
    w->call.contract = num(1+(CvmWord)i);
    w->call.selector = selector;
    return cvm_worker_call(w->worker,&w->call,&w->r);
}

int is(const World *w, CvmStatus status, CvmReason reason)
{
    if (w->r.status == status && w->r.failure.reason == reason) return 1;
    fprintf(stderr,"status %d reason %d error %s pc %lu depth %lu, expected %d %d\n",
            w->r.status,w->r.failure.reason,cvm_error(w->r.failure.error),
            w->r.failure.pc,w->r.failure.depth,status,reason);
    return 0;
}
