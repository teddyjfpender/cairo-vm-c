/* The contracts, host and world of contract.h. */
#include "contract.h"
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
    s->cursor = s->gas = 0;
    s->ports = 0;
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
    if (s->gas) load_from(s,s->gas);
    else op(s,0x480a7ffa7fff8000UL);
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
    s->cursor += n+2;
    return s->gas;
}

void hand(Script *s, CvmWord n)
{
    CvmEntry *e = s->entries+s->entry_count-1;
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
    if (in(key,0,10) >= 0) *value = num(1000*contract->limb[0]+key->limb[0]);
    return w->code;
}

static int ask_class_hash(void *data, const Felt *contract, Felt *hash)
{
    World *w = data;
    int i = in(contract,1,PLACES);
    ++w->asked[1];
    if (i >= 0 && w->placed[i] >= 0) *hash = num(100+(CvmWord)w->placed[i]);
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
    code->tx = w->tx[i];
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

static int ask_meta_tx(void *data, const CvmMetaTx *m, CvmTxInfo *info)
{
    World *w = data;
    ++w->asked[5];
    info->hash = num(7000+m->count);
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

static int see_witness(void *data, const CvmWitness *seen)
{
    World *w = data;
    ++w->witnesses;
    return w->look ? w->look(w,seen) : CVM_HOST_OK;
}

void open_world(World *w, const CvmLimits *limits)
{
    size_t i;
    memset(w,0,sizeof *w);
    assert(!cvm_engine_create(CVM_ABI_VERSION,0,&w->engine));
    assert(!cvm_worker_create(w->engine,limits,&w->worker));
    for (i = 0; i < PLACES; ++i) w->placed[i] = -1;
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
    w->call.kind = CVM_EXTERNAL;
    w->call.contract = num(1);
    w->call.caller = num(77);
    w->call.args = w->pool;
    w->call.count = 16;
    w->call.gas = 100000000;
    w->call.steps = 1000000;
}

void close_world(World *w)
{
    size_t i;
    cvm_worker_destroy(w->worker);
    for (i = 0; i < PLACES; ++i) cvm_class_destroy(w->classes[i]);
    cvm_engine_destroy(w->engine);
}

void place(World *w, int i, const Script *s)
{
    assert(!cvm_class_compile(w->engine,s->code,s->n,s->hints,s->hint_count,
                              s->entries,s->entry_count,w->classes+i,NULL));
    w->placed[i] = i;
}

CvmStatus run(World *w, int i, Felt selector)
{
    memset(w->asked,0,sizeof w->asked);
    w->witnesses = 0;
    w->call.code.image = w->classes[w->placed[i]];
    w->call.code.metering = w->metering[w->placed[i]];
    w->call.code.tx = w->tx[w->placed[i]];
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
