/* Trees of contract calls against a hostile world. The input chooses limits,
 * rules, up to four small classes, a host that may lie or fail once, and up to
 * four requests that one worker serves in turn. A model that shares no code with
 * src/ says what each receipt has to be: it copies the whole state at every call
 * and puts the copy back when the call fails. Promises: status, reason and place
 * of a stop, gas, steps, results, call records, accesses, events, messages and
 * the questions to the host are those of the model, whatever happened to the
 * worker before, and no class is touched after its request. */
#include "contract.h"
#include "input.h"
#include "internal.h"
#include "starknet_0_14_4.h"

enum { CLASSES = 4, BODIES = 5, OPS = 6, ADDRESSES = 16, KEYS = 4, ARGS_MOST = 40, SPAN_MOST = 64,
       CALLS = 16, LOG = 256, CELLS = 256, ROUND = 17 };

/* ---- What a contract does ---------------------------------------------- */

enum { READ, WRITE, EVENT, MESSAGE, CALL, LIBRARY, DEPLOY, REPLACE, CLASS_HASH, BLOCK_HASH, META,
       KECCAK, INFO, POINT, POINT_XY, FAULT, SPIN, UNKNOWN, FORGE, KINDS };

/* Name, cells of the packet, cells after gas and flag in a good answer. */
static const struct { const char *name; int sys; size_t size; int cells; } forms[] = {
    {"StorageRead", CVM_SYS_STORAGE_READ, 4, 1},
    {"StorageWrite", CVM_SYS_STORAGE_WRITE, 5, 0},
    {"EmitEvent", CVM_SYS_EMIT_EVENT, 6, 0},
    {"SendMessageToL1", CVM_SYS_SEND_MESSAGE_TO_L1, 5, 0},
    {"CallContract", CVM_SYS_CALL_CONTRACT, 6, 2},
    {"LibraryCall", CVM_SYS_LIBRARY_CALL, 6, 2},
    {"Deploy", CVM_SYS_DEPLOY, 7, 3},
    {"ReplaceClass", CVM_SYS_REPLACE_CLASS, 3, 0},
    {"GetClassHashAt", CVM_SYS_GET_CLASS_HASH_AT, 3, 1},
    {"GetBlockHash", CVM_SYS_GET_BLOCK_HASH, 3, 1},
    {"MetaTxV0", CVM_SYS_META_TX_V0, 8, 2},
    {"Keccak", CVM_SYS_KECCAK, 4, 2},
    {"GetExecutionInfo", CVM_SYS_GET_EXECUTION_INFO, 2, 1},
    {"Secp256k1New", CVM_SYS_SECP256K1_NEW, 6, 2},
    {"Secp256k1GetXy", CVM_SYS_SECP256K1_GET_XY, 3, 4},
    {NULL, 0, 0, 0}, {NULL, 0, 0, 0},
    {"Nonsense", 0, 2, 0},
    {"StorageWrite", CVM_SYS_STORAGE_WRITE, 5, 0}
};

typedef struct {
    int kind;
    unsigned a, n, m;           /* address, class or key; sizes of two spans */
    Felt x;                     /* selector, value or receiver */
    int copied;                 /* the value is one that an answer gave */
    int cells;                  /* the program expects so many after the flag */
    CvmWord spent;              /* what the program takes from its counter first */
    size_t start, pc;           /* its first instruction, and the one with the hint */
} Op;

typedef struct {
    CvmWord kind;
    Felt selector;
    size_t pc, last, end;       /* first, the ending, behind the return */
    Op ops[OPS];
    int count, flag, span;      /* span: return what the last call gave */
    unsigned n;
    CvmWord spent;
} Body;

/* Each class hands back the first so many of these, unused. They change where
 * the segments of a call lie, and how large they are. */
static const CvmBuiltin builtins[] = {CVM_PEDERSEN, CVM_RANGE128, CVM_BITWISE, CVM_EC_OP,
    CVM_POSEIDON, CVM_ARENA, CVM_RANGE96};

typedef struct { Script script; Body bodies[BODIES]; int count; size_t ports; } Class;

static Class classes[CLASSES];
static CvmClass *images[CLASSES];
static CvmWord metering[CLASSES];

static Felt run_all, big_key, no_l1, made_by;   /* __execute__, 2^251-1, 2^160, constructor */

static Felt key_of(unsigned k) { return k == 3 ? big_key : small(k); }

static Felt choose_selector(Input *in)
{
    unsigned k;
    k = below(in,8);
    return k > 5 ? run_all : k == 5 ? small(3) : small(1+(k & 1));
}

static CvmWord choose_spent(Input *in)
{
    unsigned k;
    k = byte(in);
    return k < 160 ? 0 : k < 253 ? 100*k : 1UL << (k-220);
}

static void choose_op(Input *in, Script *s, Op *o, size_t *value, size_t *point, size_t *span)
{
    static const int calls[] = {CALL, LIBRARY, DEPLOY, META};
    size_t gas;
    unsigned k;
    k = below(in,128);
    /* Most often what makes a tree. */
    o->kind = k < 48 ? calls[k%4] : k < 84 ? (int)k%(META+1) : k < 124 ? (int)k%(POINT_XY+1) :
        FAULT+(int)k%4;
    if (o->kind == POINT_XY && !*point) o->kind = POINT;
    o->a = below(in,16);
    k = byte(in);
    o->n = k > 252 ? ARGS_MOST : k%4;
    o->start = s->n;
    if (o->kind == FAULT) {
        push(s,small(1));
        o->pc = s->n;
        op(s,0x400680017fff7fffUL); op(s,2);
        return;
    }
    if (o->kind == SPIN) {
        push(s,small(1));                       /* the hint of the last answer is here */
        o->pc = s->n;
        op(s,0x10780017fff7fffUL); op(s,0);
        return;
    }
    o->spent = choose_spent(in);
    spend(s,o->spent);
    if (o->kind == FORGE) {
        put(s,text("StorageWrite"));
        put(s,small(~0UL-o->a));
        s->spent = 0;
    } else ask(s,forms[o->kind].name);
    switch (o->kind) {
    case READ: case WRITE: case FORGE:
        o->m = byte(in) == 255;                 /* a domain that does not exist */
        o->a %= KEYS+(byte(in) == 255);         /* 4: a key that is too large */
        word(s,o->m);
        put(s,o->a == KEYS ? hex("0x800000000000000000000000000000000000000000000000000000000000000") :
            key_of(o->a));
        if (o->kind == READ) break;
        o->x = small(byte(in));
        o->copied = *value && o->x.limb[0] < 80;
        if (o->copied) copy(s,*value); else put(s,o->x);
        break;
    case EVENT:
        o->m = below(in,4);
        args(s,0,o->n); args(s,0,o->m);
        break;
    case MESSAGE:
        o->x = byte(in) > 250 ? no_l1 : small(9);
        put(s,o->x); args(s,0,o->n);
        break;
    case CALL: case LIBRARY: case META:
        if (o->kind == LIBRARY) o->a = 100+(o->a == 15 ? 5 : o->a%CLASSES);
        else if (o->a < 14) o->a = 1+o->a%9;
        if (o->n) o->n = o->n == ARGS_MOST ? ARGS_MOST : 3;
        o->x = o->kind == META && byte(in) < 230 ? run_all : choose_selector(in);
        word(s,o->a); put(s,o->x); args(s,0,o->n);
        if (o->kind != META) break;
        o->m = below(in,4);
        args(s,0,o->m);
        break;
    case DEPLOY:
        o->m = below(in,64);                    /* class */
        o->m = o->m < 60 ? o->m%CLASSES : CLASSES+(o->m & 1);
        o->a = o->a < 14 ? 10+o->a%6 : o->a&1;
        word(s,100+o->m); word(s,o->a); args(s,0,o->n); word(s,o->n & 1);
        break;
    case REPLACE:
        o->a = 100+(o->a == 15 ? 5 : o->a%CLASSES);
        word(s,o->a);
        break;
    case CLASS_HASH: word(s,o->a); break;
    case BLOCK_HASH:
        o->a = 985+o->a%8;                      /* 990 is the last one */
        word(s,o->a);
        break;
    case KECCAK:
        o->n = o->n < 2 ? 0 : o->n == 2 ? 1 : ROUND*(1+o->a%2);
        args(s,0,o->n);
        break;
    case POINT:
        o->a = o->a%4;                          /* 0 is infinity */
        word(s,o->a); word(s,0); word(s,o->a); word(s,0);
        break;
    case POINT_XY: copy(s,*point); break;
    default: break;
    }
    /* Now and then the program is ready only for a failure. */
    o->cells = byte(in) > 248 ? 2 : forms[o->kind].cells;
    o->pc = s->n;
    gas = answer(s,forms[o->kind].size,(size_t)o->cells);
    if (o->cells != forms[o->kind].cells) return;
    if (o->kind == READ || o->kind == CLASS_HASH || o->kind == BLOCK_HASH || o->kind == POINT_XY ||
        o->kind == DEPLOY) *value = gas+2;
    if (o->kind == POINT) *point = gas+3;
    if (o->kind == CALL || o->kind == LIBRARY || o->kind == META) *span = gas+2;
}

static void choose_body(Input *in, Class *c, CvmWord kind, Felt selector)
{
    Script *s;
    Body *b;
    size_t value, point, span;
    int i;
    s = &c->script;
    b = c->bodies+c->count++;
    b->kind = kind;
    b->selector = selector;
    b->pc = s->n;
    entry(s,kind,selector);
    s->entries[s->entry_count-1].count = c->ports;
    memcpy(s->entries[s->entry_count-1].builtins,builtins,c->ports*sizeof *builtins);
    value = point = span = 0;
    b->count = (int)below(in,OPS+1);
    for (i = 0; i < b->count; ++i) choose_op(in,s,b->ops+i,&value,&point,&span);
    b->flag = byte(in) > 170;
    b->n = below(in,64);
    b->n = b->n == 63 ? ARGS_MOST : b->n%4*(b->n > 16);
    b->span = span && byte(in) > 80;
    b->spent = choose_spent(in);
    b->last = s->n;
    spend(s,b->spent);
    for (i = 0; i < (int)c->ports; ++i) hand(s,0);
    if (b->span) leave(s,b->flag,SPAN,span,0); else leave(s,b->flag,ARGS,0,b->n);
    b->end = s->n;
}

static void choose_class(Input *in, Class *c)
{
    unsigned k;
    memset(c,0,sizeof *c);
    k = byte(in);
    c->ports = k >> 5;
    choose_body(in,c,CVM_EXTERNAL,small(1));
    if (k & 1) choose_body(in,c,CVM_EXTERNAL,small(2));
    if (k & 2) choose_body(in,c,CVM_EXTERNAL,run_all);
    if (k & 4) choose_body(in,c,CVM_CONSTRUCTOR,small(k & 8));
    if (k & 16) choose_body(in,c,CVM_L1_HANDLER,small(1));
}

/* ---- The host ---------------------------------------------------------- */

enum { STORAGE, CLASS_AT, CODE, BLOCK, ADDRESS, TX, SECP, WITNESS };
static const char *const fields[] = {"host.storage", "host.class_hash", "host.class_code",
    "host.block_hash", "host.deploy_address", "host.meta_tx", "host.secp", "host.witness"};
/* Its one bad answer. */
enum { GOOD, FAILS, CANNOT, NONE, ODD, SILENT, INVALID, BUSY, MOODS };

typedef struct { int kind; Felt a, b; } Question;
typedef struct { Question at[1024]; size_t n; } Questions;

static Questions asked, expected;
static size_t bad_at;
static int mood, bad_code;
static int placed[ADDRESSES];           /* 100 + class, or 0 */
static CvmWorker *worker;
static CvmLimits limits;
static CvmRequest request;

static int note(Questions *q, int kind, Felt a, Felt b)
{
    size_t i;
    PROMISE(q->n < sizeof q->at/sizeof *q->at,"questions end");
    i = q->n++;
    q->at[i].kind = kind;
    q->at[i].a = a;
    q->at[i].b = b;
    return i == bad_at ? mood : GOOD;
}

static Felt stored(const Felt *contract, const Felt *key)
{
    return small(key->limb[0] == 1 ? 0 : 1000*contract->limb[0]+(key->limb[0] & 7));
}

static Felt lives(const Felt *contract)
{
    return small(contract->limb[0] < ADDRESSES ? (CvmWord)placed[contract->limb[0]] : 0);
}

static Felt old_hash(CvmWord number) { return small(5000+number); }

/* The answer *x of a callback, or what its mood makes of it. */
static int reply(int how, Felt *x, Felt good)
{
    CvmReceipt r;
    switch (how) {
    case FAILS: return CVM_HOST_FAIL;
    case CANNOT: return CVM_HOST_CANNOT;
    case NONE: return CVM_HOST_NONE;
    case ODD: *x = good; return bad_code;
    case SILENT: return CVM_HOST_OK;
    case INVALID:                               /* the field's prime */
        *x = small(1);
        x->limb[3] = 0x0800000000000011UL;
        return CVM_HOST_OK;
    case BUSY:
        PROMISE(cvm_worker_call(worker,&request,&r) == CVM_BAD_REQUEST &&
                r.failure.reason == CVM_WHY_BUSY,"a busy worker says so");
        break;
    default: break;
    }
    *x = good;
    return CVM_HOST_OK;
}

static int ask_storage(void *no, const Felt *contract, const Felt *key, Felt *x)
{
    (void)no;
    return reply(note(&asked,STORAGE,*contract,*key),x,stored(contract,key));
}

static int ask_class(void *no, const Felt *contract, Felt *x)
{
    (void)no;
    return reply(note(&asked,CLASS_AT,*contract,small(0)),x,lives(contract));
}

static int ask_code(void *no, const Felt *hash, CvmCode *code)
{
    Felt x;
    size_t i;
    int how, answer;
    (void)no;
    how = note(&asked,CODE,*hash,small(0));
    answer = reply(how,&x,small(0));
    i = hash->limb[0]-100;
    if (answer || how == SILENT) return answer;
    if (how != INVALID && i >= CLASSES) return CVM_HOST_NONE;
    code->image = images[i%CLASSES];
    code->metering = how != INVALID ? metering[i] : bad_code < 0 ? 3 : CVM_BY_GAS;
    if (how == INVALID) code->shown = 4;
    return CVM_HOST_OK;
}

static int ask_block(void *no, CvmWord number, Felt *x)
{
    (void)no;
    return reply(note(&asked,BLOCK,small(number),small(0)),x,old_hash(number));
}

static int ask_address(void *no, const CvmDeploy *d, Felt *x)
{
    (void)no;
    return reply(note(&asked,ADDRESS,d->salt,d->deployer),x,d->salt);
}

static int ask_tx(void *no, const CvmMetaTx *m, CvmTxInfo *info)
{
    (void)no;
    PROMISE(info->signature_count == m->signature_count && same(&info->account,m->contract),
            "the transaction is filled in");
    return reply(note(&asked,TX,m->contract,small(m->signature_count)),&info->hash,small(7));
}

static int ask_secp(void *no, const CvmSecp *q, CvmSecpPoint *out)
{
    Felt x;
    int how, answer;
    (void)no;
    how = note(&asked,SECP,small(q->a.x.limb[0]),small((CvmWord)q->op));
    answer = reply(how,&x,small(0));
    if (answer || how == SILENT) return answer;
    out->x = q->a.x;
    out->x.limb[0] += 40;
    out->y = q->a.y;
    if (how == INVALID) out->y.limb[0] = out->y.limb[1] = out->y.limb[2] = out->y.limb[3] = ~0UL;
    return CVM_HOST_OK;
}

static CvmWord sum;                     /* so that every cell is read */

/* A machine serves many calls: it has the code and the segments of this one. */
static void check_machine(const Cvm *v, const Class *c)
{
    const Segment *s;
    CvmValue x;
    CvmAddr a;
    size_t i;
    a.seg = 0;
    for (a.off = 0; a.off < c->script.n; ++a.off) {
        x = cvm_read(v,a);
        PROMISE(x.kind == CVM_FELT && same(&x.as.f,c->script.code[a.off]),"the code of the class");
    }
    for (i = 0; i < sizeof builtins/sizeof *builtins; ++i) {
        s = v->segments+2+i;
        PROMISE(s->builtin == (i < c->ports ? builtins[i] : CVM_NONE),"the builtins of the class");
        PROMISE(i >= c->ports || s->cap == limits.builtin_cells,"room for builtins");
    }
    /* Nothing lies behind the last segment that the call has made. */
    for (i = v->count; --i > c->ports+8 && !v->segments[i].used && v->segments[i].cap;)
        PROMISE(v->segments[i].cap == limits.cells,"room for the rest");
}

static int see(void *no, const CvmWitness *seen)
{
    const CvmCall *c;
    CvmAddr a;
    Felt x;
    (void)no;
    c = cvm_call_at(worker,seen->call);
    PROMISE(c,"the witness is about a call");
    check_machine(seen->memory,classes+(c->class_hash.limb[0]-100));
    for (a.seg = 0; (size_t)a.seg < seen->segments; ++a.seg)
        for (a.off = 0; a.off < cvm_size(seen->memory,a.seg); ++a.off)
            sum += (CvmWord)cvm_read(seen->memory,a).kind;
    PROMISE(!seen->error || !seen->panicked,"one of the two");
    if (seen->trace && seen->rows)
        PROMISE(!seen->trace[0].pc.seg,"the first row is the entry point");
    return reply(note(&asked,WITNESS,small(seen->call),small(seen->steps)),&x,small(0));
}

/* ---- The model --------------------------------------------------------- */

typedef struct { Felt at[SPAN_MOST]; size_t n; } Span;

/* Without a flag nobody has written there. */
typedef struct {
    Felt slot[ADDRESSES][KEYS], live[ADDRESSES];
    char slot_set[ADDRESSES][KEYS], live_set[ADDRESSES];
} State;

typedef struct {
    size_t parent;
    CvmWord depth, kind, via, metering, given, used, steps, pc;
    Felt caller, contract, class_hash, selector;
    Span args, result;
    int open, status, undone;
    CvmUsage use[CVM_SYS_COUNT];
} Call;

typedef struct { CvmWord kind; size_t call; Felt contract, key, value; int undone; } Access;
typedef struct { size_t call; Felt contract, to; Span keys, data; } Sent;

typedef struct {
    CvmWord kind, via;
    Felt caller, contract, class_hash, selector;
    Span args;
    CvmWord gas;
} Wanted;

typedef struct {
    CvmStatus status;
    CvmFailure f;
    CvmWord spent, by_steps;    /* steps of all calls, and of those that pay so */
    State now, known;           /* known: the answers of the host */
    int codes[8];               /* 0: not asked, 1: there, 2: not declared */
    size_t code_count;
    Call calls[CALLS];
    size_t call_count;
    Access log[LOG];
    size_t log_count;
    Sent events[CALLS*OPS], messages[CALLS*OPS];
    size_t event_count, message_count, points;
} Model;

static Model m;
static CvmRules rules;

/* One running call. */
typedef struct {
    Call *c;
    const Class *class;
    CvmWord gas;
    size_t pc, first_point;
    int sys;                    /* syscall being answered, or -1 */
    int grace;                  /* one more step after a nested call */
    int skew;                   /* expected cells less those of the answer */
    Felt value;                 /* the last one that an answer gave */
    size_t point;               /* the last one: 1 + index, 0: none, or */
    Span span;
} Run;
#define NOT_THERE ((size_t)-1)  /* a pointer to something else */

static int stop(CvmReason why)
{
    if (m.status != CVM_RETURNED) return 0;
    m.status = why < CVM_WHY_LIMIT ? CVM_ENDED : why < CVM_WHY_HOST_FAIL ? CVM_UNSUPPORTED :
        CVM_HOST_FAILED;
    m.f.reason = why;
    return 0;
}

/* What the worker may use is full. */
static int over(const char *name)
{
    if (m.status == CVM_RETURNED) m.f.field = name;
    return stop(CVM_WHY_LIMIT);
}

static int malformed(CvmWord cell, Felt x)
{
    m.f.cell = cell;
    m.f.value = x;
    return stop(CVM_WHY_ARGUMENT);
}

static int refuse(const Wanted *t, CvmReason why)
{
    m.f.refused.kind = t->kind;
    m.f.refused.via = t->via;
    m.f.refused.contract = t->contract;
    m.f.refused.class_hash = t->class_hash;
    m.f.refused.selector = t->selector;
    return stop(why);
}

/* Ask the host. 1: a good answer, 2: NONE where that is one, 0: the end. */
static int question(int kind, Felt a, Felt b)
{
    int how;
    how = note(&expected,kind,a,b);
    if (how == GOOD || how == BUSY) return 1;
    if (kind == WITNESS && (how == SILENT || how == INVALID)) return 1;
    if (how == NONE && (kind == CODE || kind == SECP)) return 2;
    if (m.status == CVM_RETURNED) m.f.field = fields[kind];
    return stop(how == CANNOT ? CVM_WHY_HOST_CANNOT : CVM_WHY_HOST_FAIL);
}

static int record(size_t call, CvmWord kind, Felt contract, Felt key, Felt value)
{
    Access *a;
    if (m.log_count == limits.accesses) return over("limits.accesses");
    a = m.log+m.log_count++;
    a->kind = kind;
    a->call = call;
    a->contract = contract;
    a->key = key;
    a->value = value;
    a->undone = 0;
    return 1;
}

static int class_at(size_t contract, Felt *hash)
{
    Felt a;
    a = small(contract);
    if (!m.now.live_set[contract] && !m.known.live_set[contract]) {
        if (!question(CLASS_AT,a,small(0))) return 0;
        m.known.live_set[contract] = 1;
        m.known.live[contract] = lives(&a);
    }
    *hash = m.now.live_set[contract] ? m.now.live[contract] : m.known.live[contract];
    return 1;
}

static int code_of(Felt hash, const Wanted *t)
{
    size_t i;
    int got;
    i = hash.limb[0]-100;
    if (i > 7 || !hash.limb[0]) i = 7;          /* only zero is no hash of ours */
    if (!m.codes[i]) {
        if (m.code_count > limits.calls) return over("limits.calls");
        got = question(CODE,hash,small(0));
        if (!got) return 0;
        m.codes[i] = got == 1 && i < CLASSES ? 1 : 2;
        ++m.code_count;
    }
    if (m.codes[i] == 1) return 1;
    m.f.value = hash;
    return t ? refuse(t,CVM_WHY_NO_CLASS) : stop(CVM_WHY_NO_CLASS);
}

static size_t index_of(const Call *c) { return (size_t)(c-m.calls); }

/* Steps that r may still take. */
static CvmWord room(const Run *r)
{
    CvmWord all, own;
    all = m.spent < limits.steps ? limits.steps-m.spent : 0;
    own = m.by_steps < request.steps ? request.steps-m.by_steps : 0;
    /* A child can consume the last step of the shared budget even
     * for a gas-metered parent. Zero means no budget was supplied. */
    if (request.steps && !own) return 0;
    return r->c->metering == CVM_BY_STEPS && own < all ? own : all;
}

/* Is there a step left for the instruction at pc? */
static int may(Run *r)
{
    if (room(r) || r->grace) return 1;
    if (m.by_steps > request.steps || m.spent < limits.steps) return stop(CVM_WHY_STEPS);
    return over("limits.steps");
}

static int step(Run *r)
{
    CvmWord insn;
    if (!may(r)) return 0;
    r->grace = 0;
    insn = r->class->script.code[r->pc].limb[0];
    r->pc += 1+(insn >> 50 & 1);                /* an immediate */
    ++r->c->steps;
    ++m.spent;
    m.by_steps += r->c->metering == CVM_BY_STEPS;
    return 1;
}

static int walk(Run *r, size_t pc)
{
    while (r->pc < pc) if (!step(r)) return 0;
    return 1;
}

static void one_word(Span *s, const char *why)
{
    s->n = 1;
    s->at[0] = text(why);
}

/* The contract gets a failure that it can catch. */
static int catchable(Run *r, const Op *o, const char *why)
{
    r->skew = o->cells-2;
    if (o->kind == POINT) r->point = NOT_THERE;
    if (o->kind == CALL || o->kind == LIBRARY || o->kind == META) one_word(&r->span,why);
    return 1;
}

static void take(Span *to, const Span *args, size_t n)
{
    to->n = n;
    if (n) memcpy(to->at,args->at,n*sizeof *to->at);
}

static int invoke(Run *from, const Wanted *t, Call **out);

static int nested(Run *r, Wanted *t, const Op *o)
{
    Call *c;
    t->gas = r->gas;
    if (!invoke(r,t,&c)) return 0;
    r->grace = 1;
    r->gas -= c->used;
    if (t->kind != CVM_CONSTRUCTOR) take(&r->span,&c->result,c->result.n);
    if (t->kind == CVM_CONSTRUCTOR && c->metering == CVM_BY_GAS) m.f.gas_left = r->gas;
    if (c->status == CVM_RETURNED) return 1;
    if (t->kind == CVM_CONSTRUCTOR) return stop(CVM_WHY_CONSTRUCTOR);
    PROMISE(r->span.n < SPAN_MOST,"the model has room");
    r->span.at[r->span.n++] = text("ENTRYPOINT_FAILED");
    r->skew = o->cells-2;
    return 1;
}

static int find_contract(Run *r, Wanted *t, int validate)
{
    if (!class_at(t->contract.limb[0],&t->class_hash)) return 0;
    if (validate && !same(&t->contract,r->c->contract)) return stop(CVM_WHY_VALIDATE);
    return 1;
}

static int is_there(Run *r, const Wanted *t)
{
    if (t->class_hash.limb[0]) return 1;
    return refuse(t,r->c->depth < rules.max_depth ? CVM_WHY_NO_CONTRACT : CVM_WHY_DEPTH);
}

/* The syscall that o asks for. 0: the transaction ended. */
static int act(Run *r, const Op *o)
{
    const Call *c;
    CvmWord price, items;
    CvmUsage *use;
    Wanted t;
    Sent *s;
    Felt x;
    size_t me, at, self;
    int validate, got;
    c = r->c;
    self = index_of(c);
    me = c->contract.limb[0];
    validate = request.mode == CVM_VALIDATE;
    if (r->skew) return malformed(0,small(0));
    if (o->kind == UNKNOWN) {
        m.f.syscall = text("Nonsense");
        return stop(CVM_WHY_SYSCALL);
    }
    r->sys = forms[o->kind].sys;
    use = &r->c->use[r->sys];
    use->count += o->kind != KECCAK;
    if (o->kind == FORGE) return stop(CVM_WHY_RETURN);
    if (o->spent > r->gas) {
        x = small(o->spent-r->gas);
        felt_neg(&x,&x);
        return malformed(1,x);
    }
    r->gas -= o->spent;
    /* The whole packet is looked at before the price. */
    items = 0;
    switch (o->kind) {
    case READ: case WRITE:
        if (o->m) return malformed(2,small(1));
        if (o->a == KEYS) {
            x = small(0);
            x.limb[3] = 1UL << 59;
            return malformed(3,x);
        }
        break;
    case EVENT:
        if (o->n > c->args.n) return malformed(2,small(0));
        if (o->m > c->args.n) return malformed(4,small(0));
        break;
    case MESSAGE:
        if (o->n > c->args.n) return malformed(3,small(0));
        items = o->n;
        break;
    case CALL: case LIBRARY: case DEPLOY: case META:
        if (o->n > c->args.n) return malformed(4,small(0));
        if (o->kind == META && o->m > c->args.n) return malformed(6,small(0));
        if (o->kind == DEPLOY || o->kind == META) items = o->n;
        break;
    case POINT_XY:
        if (!r->point) return malformed(2,small(0));
        break;
    default: break;
    }
    price = starknet_syscalls[r->sys].base-rules.syscall_prepaid;
    if (o->kind != KECCAK) price += items*starknet_syscalls[r->sys].item;
    if (price > r->gas) return catchable(r,o,"Out of gas");
    r->gas -= price;
    use->items += items;
    if (c->metering == CVM_BY_GAS) m.f.gas_left = r->gas;
    r->skew = o->cells-forms[o->kind].cells;
    memset(&t,0,sizeof t);
    t.kind = CVM_EXTERNAL;
    t.via = (CvmWord)r->sys;
    if (items || o->kind == CALL || o->kind == LIBRARY) take(&t.args,&c->args,o->n);
    switch (o->kind) {
    case READ:
        if (!m.now.slot_set[me][o->a] && !m.known.slot_set[me][o->a]) {
            x = key_of(o->a);
            if (!question(STORAGE,c->contract,x)) return 0;
            m.known.slot_set[me][o->a] = 1;
            m.known.slot[me][o->a] = stored(&c->contract,&x);
        }
        r->value = m.now.slot_set[me][o->a] ? m.now.slot[me][o->a] : m.known.slot[me][o->a];
        return record(self,CVM_ACCESS_READ,c->contract,key_of(o->a),r->value);
    case WRITE:
        x = o->copied ? r->value : o->x;
        if (!record(self,CVM_ACCESS_WRITE,c->contract,key_of(o->a),x)) return 0;
        m.now.slot_set[me][o->a] = 1;
        m.now.slot[me][o->a] = x;
        return 1;
    case EVENT:
        got = m.event_count+1 > rules.max_events ? 0 : o->n > rules.max_event_keys ? 1 :
            o->m > rules.max_event_data ? 2 : 3;
        if (got < 3) {
            m.f.value = small(got == 0 ? m.event_count+1 : got == 1 ? o->n : o->m);
            m.f.field = got == 0 ? "rules.max_events" : got == 1 ? "rules.max_event_keys" :
                "rules.max_event_data";
            return stop(CVM_WHY_EVENT);
        }
        if (m.event_count == limits.events) return over("limits.events");
        s = m.events+m.event_count++;
        s->call = self;
        s->contract = c->contract;
        take(&s->keys,&c->args,o->n);
        take(&s->data,&c->args,o->m);
        return 1;
    case MESSAGE:
        if (same(&o->x,no_l1) && rules.any_l1_address == CVM_FORBIDDEN) return malformed(2,o->x);
        if (m.message_count == limits.messages) return over("limits.messages");
        s = m.messages+m.message_count++;
        s->call = self;
        s->contract = c->contract;
        s->to = o->x;
        take(&s->data,&c->args,o->n);
        return 1;
    case CALL:
        t.caller = c->contract;
        t.contract = small(o->a);
        t.selector = o->x;
        if (!find_contract(r,&t,validate)) return 0;
        if (rules.call_execute == CVM_FORBIDDEN && same(&o->x,run_all))
            return catchable(r,o,"Invalid argument");
        return is_there(r,&t) && nested(r,&t,o);
    case LIBRARY:
        t.caller = c->caller;
        t.contract = c->contract;
        t.class_hash = small(o->a);
        t.selector = o->x;
        return nested(r,&t,o);
    case META:
        if (validate) return stop(CVM_WHY_VALIDATE);
        if (!same(&o->x,run_all)) return catchable(r,o,"Invalid argument");
        t.contract = small(o->a);
        t.selector = o->x;
        if (!question(TX,t.contract,small(o->m))) return 0;
        return find_contract(r,&t,0) && is_there(r,&t) && nested(r,&t,o);
    case DEPLOY:
        if (validate && rules.validate_deploy == CVM_FORBIDDEN) return stop(CVM_WHY_VALIDATE);
        t.kind = CVM_CONSTRUCTOR;
        t.caller = t.contract = c->contract;
        if (!question(ADDRESS,small(o->a),o->n & 1 ? small(0) : c->contract)) return 0;
        t.contract = small(o->a);
        t.class_hash = small(100+o->m);
        if (!o->a) {
            m.f.field = fields[ADDRESS];
            return stop(CVM_WHY_HOST_FAIL);
        }
        if (!class_at(o->a,&x)) return 0;
        if (x.limb[0]) return refuse(&t,CVM_WHY_ADDRESS_TAKEN);
        if (!code_of(t.class_hash,&t)) return 0;
        if (!record(self,CVM_ACCESS_DEPLOY,t.contract,small(0),t.class_hash)) return 0;
        m.now.live_set[o->a] = 1;
        m.now.live[o->a] = t.class_hash;
        r->value = t.contract;
        return nested(r,&t,o);
    case REPLACE:
        if (!code_of(small(o->a),NULL) ||
            !record(self,CVM_ACCESS_REPLACE,c->contract,small(0),small(o->a))) return 0;
        m.now.live_set[me] = 1;
        m.now.live[me] = small(o->a);
        return 1;
    case CLASS_HASH:
        if (validate) return stop(CVM_WHY_VALIDATE);
        if (!class_at(o->a,&r->value)) return 0;
        return record(self,CVM_ACCESS_CLASS_HASH,small(o->a),small(0),r->value);
    case BLOCK_HASH:
        if (o->a > 990) return validate ? stop(CVM_WHY_VALIDATE) :
            catchable(r,o,"Block number out of range");
        at = 0;                                 /* asked before, in the same request? */
        while (at < expected.n && (expected.at[at].kind != BLOCK ||
                                   expected.at[at].a.limb[0] != o->a)) ++at;
        if (at == expected.n && !question(BLOCK,small(o->a),small(0))) return 0;
        r->value = old_hash(o->a);
        return record(self,CVM_ACCESS_BLOCK_HASH,small(0),small(o->a),r->value);
    case KECCAK:
        if (o->n > c->args.n) {
            /* Its span is looked at after the price. */
            return malformed(2,small(0));
        }
        if (o->n%ROUND) return catchable(r,o,"Invalid input length");
        items = o->n/ROUND;
        price = items*starknet_syscalls[r->sys].item;
        if (price > r->gas) return catchable(r,o,"Out of gas");
        r->gas -= price;
        ++use->count;
        use->items += items;
        return 1;
    case POINT:
        got = o->a ? question(SECP,small(o->a),small(CVM_SECP_NEW)) : 1;
        if (!got) return 0;
        r->point = 0;
        if (got == 2) return 1;
        if (m.points == limits.points) return over("limits.points");
        ++m.points;
        r->point = 1+o->a;
        return 1;
    case POINT_XY:
        if (r->point == NOT_THERE) return malformed(2,small(0));
        r->value = small(r->point == 1 ? 0 : r->point-1+40);
        return 1;
    default: return 1;                          /* GetExecutionInfo */
    }
}

static int perform(Run *r, const Body *b)
{
    const Op *o;
    CvmWord left;
    int i;
    for (i = 0; i < b->count; ++i) {
        o = b->ops+i;
        r->sys = -1;
        if (o->kind == SPIN) {
            if (!walk(r,o->pc)) return 0;
            while (step(r)) r->pc = o->pc;
            return 0;
        }
        if (o->kind == FAULT) return walk(r,o->pc) && may(r) && stop(CVM_WHY_VM);
        /* The answer lies where the program wants to put its next packet. */
        if (r->skew < 0) return walk(r,o->start+2) && may(r) && stop(CVM_WHY_VM);
        if (!walk(r,o->pc) || !may(r) || !act(r,o)) return 0;
    }
    r->sys = -1;
    if (!walk(r,b->end)) return 0;
    r->pc = 0;                                  /* it has left the code */
    left = r->gas-b->spent;
    if (r->skew || b->spent > r->gas || (!b->span && b->n > r->c->args.n))
        return stop(CVM_WHY_RETURN);
    if (r->c->metering == CVM_BY_GAS) r->c->used = r->c->given-left;
    if (b->span) take(&r->c->result,&r->span,r->span.n);
    else take(&r->c->result,&r->c->args,b->n);
    r->c->status = b->flag ? CVM_PANICKED : CVM_RETURNED;
    r->c->open = 0;
    return 1;
}

static int invoke(Run *from, const Wanted *t, Call **out)
{
    static State before[CALLS+1];
    const Class *k;
    const Body *b;
    Wanted named;
    CvmWord depth;
    Call *c;
    Run r;
    size_t self, first, events, messages, points;
    int i, ok, seen;
    depth = from ? from->c->depth+1 : 1;
    if (t->kind != CVM_CONSTRUCTOR && depth > rules.max_depth) return refuse(t,CVM_WHY_DEPTH);
    if (from && !code_of(t->class_hash,t)) return 0;
    k = classes+(t->class_hash.limb[0]-100);
    b = NULL;
    for (i = 0; i < k->count; ++i)
        if (k->bodies[i].kind == t->kind &&
            (t->kind == CVM_CONSTRUCTOR || same(&k->bodies[i].selector,t->selector))) b = k->bodies+i;
    if (t->kind == CVM_CONSTRUCTOR) {
        named = *t;
        named.selector = small(0);
        if (!b && t->args.n) return refuse(&named,CVM_WHY_CONSTRUCTOR);
        named.selector = made_by;
        if (b && depth > rules.max_depth) return refuse(&named,CVM_WHY_DEPTH);
    }
    if (m.call_count == limits.calls) return over("limits.calls");
    self = m.call_count++;
    first = m.log_count;
    events = m.event_count;
    messages = m.message_count;
    points = m.points;
    before[self] = m.now;
    *out = c = m.calls+self;
    memset(c,0,sizeof *c);
    c->parent = from ? index_of(from->c) : CVM_NO_CALL;
    c->depth = depth;
    c->kind = t->kind;
    c->via = t->via;
    c->caller = t->caller;
    c->contract = t->contract;
    c->class_hash = t->class_hash;
    c->selector = t->kind == CVM_CONSTRUCTOR ? made_by : t->selector;
    c->args = t->args;
    c->metering = metering[k-classes];
    if (from && from->c->metering == CVM_BY_STEPS) c->metering = CVM_BY_STEPS;
    c->given = c->metering == CVM_BY_STEPS ? rules.steps_call_gas : t->gas;
    c->status = CVM_RETURNED;
    if (!b && t->kind == CVM_CONSTRUCTOR) return 1;
    c->open = 1;
    if (c->metering == CVM_BY_STEPS ? !request.steps : !request.gas) {
        m.f.field = c->metering == CVM_BY_STEPS ? "steps" : "gas";
        return stop(c->metering == CVM_BY_STEPS ? CVM_WHY_NO_STEPS : CVM_WHY_NO_GAS);
    }
    if (!b || c->given < rules.entry) {
        one_word(&c->result,b ? "Out of gas" : "ENTRYPOINT_NOT_FOUND");
        c->status = CVM_PANICKED;
        c->open = 0;
    } else {
        /* More arguments than a segment has cells: only the request can. */
        if (!from && request.count > CELLS) return over("limits.cells");
        memset(&r,0,sizeof r);
        r.c = c;
        r.class = k;
        r.gas = c->given-rules.entry;
        r.pc = b->pc;
        r.sys = -1;
        ok = perform(&r,b);
        c->pc = r.pc;
        seen = question(WITNESS,small(self),small(c->steps));
        if (!ok && !m.f.depth) {
            m.f.call = self;
            m.f.depth = depth;
            m.f.pc = r.pc;
            m.f.class_hash = c->class_hash;
            m.f.contract = c->contract;
            if (r.sys >= 0) m.f.syscall = text(forms[0].name);
            for (i = 0; r.sys >= 0 && i <= POINT_XY; ++i)
                if (forms[i].sys == r.sys) m.f.syscall = text(forms[i].name);
        }
        m.points = points;
        if (!ok || !seen) return 0;
    }
    if (c->status == CVM_RETURNED) return 1;
    /* It failed: everything is as before, but nothing is forgotten. */
    m.now = before[self];
    m.event_count = events;
    m.message_count = messages;
    for (; first < m.log_count; ++first) m.log[first].undone = 1;
    for (; self < m.call_count; ++self) m.calls[self].undone = 1;
    return 1;
}

/* ---- One request ------------------------------------------------------- */

static int equal(const Span *want, const Felt *got, size_t n)
{
    return want->n == n && (!n || !memcmp(want->at,got,n*sizeof *got));
}

#define FAILURE(x,format,type) \
    if (r->failure.x != m.f.x) { \
        fprintf(stderr,"failure." #x " is " format ", the model says " format "\n", \
                (type)r->failure.x,(type)m.f.x); \
        PROMISE(0,"the stop is where the model has it"); \
    }

static void check_failure(const CvmReceipt *r)
{
    const CvmRefused *got, *want;
    FAILURE(call,"%lu",CvmWord)
    FAILURE(depth,"%lu",CvmWord)
    FAILURE(pc,"%lu",CvmWord)
    FAILURE(gas_left,"%lu",CvmWord)
    FAILURE(steps,"%lu",CvmWord)
    FAILURE(cell,"%lu",CvmWord)
    got = &r->failure.refused;
    want = &m.f.refused;
    if (memcmp(got,want,sizeof *got)) {
        fprintf(stderr,"kind %lu via %lu contract %lu class %lu, the model says %lu %lu %lu %lu\n",
                got->kind,got->via,got->contract.limb[0],got->class_hash.limb[0],
                want->kind,want->via,want->contract.limb[0],want->class_hash.limb[0]);
        PROMISE(0,"the wanted call is named");
    }
    PROMISE(same(&r->failure.syscall,m.f.syscall),"the syscall is named");
    PROMISE(same(&r->failure.value,m.f.value),"the wrong value is shown");
    PROMISE(same(&r->failure.contract,m.f.contract) && same(&r->failure.class_hash,m.f.class_hash),
            "contract and class are named");
    PROMISE(m.f.field ? r->failure.field && !strcmp(r->failure.field,m.f.field) : !r->failure.field,
            "the field is named");
    PROMISE(!r->event_count && !r->message_count && !r->gas_used,
            "a stopped request changes nothing");
    if (m.status != CVM_ENDED) PROMISE(!r->access_count,"no log without a protocol verdict");
}

static void check_calls(const CvmReceipt *r)
{
    const CvmCall *c;
    const Call *w;
    CvmWord steps, by_steps;
    CvmUsage use[2][CVM_SYS_COUNT];
    size_t i, k;
    int kind;
    memset(use,0,sizeof use);
    PROMISE(r->calls == m.call_count && !cvm_call_at(worker,r->calls),"each call has a record");
    steps = by_steps = 0;
    for (i = 0; i < m.call_count; ++i) {
        c = cvm_call_at(worker,i);
        w = m.calls+i;
        PROMISE(c->parent == w->parent && c->depth == w->depth && c->kind == w->kind &&
                c->via == w->via && c->metering == w->metering && c->gas_given == w->given,
                "the record of a call");
        PROMISE(same(&c->caller,w->caller) && same(&c->contract,w->contract) &&
                same(&c->class_hash,w->class_hash) && same(&c->selector,w->selector),
                "who called whom");
        PROMISE((i == 0 && request.count > CELLS) || equal(&w->args,c->args,c->count),
                "the arguments of a call");
        PROMISE(c->status == (w->open ? m.status : (CvmStatus)w->status),"how a call ended");
        PROMISE(c->undone == w->undone,"a call below a failed one is undone");
        if (w->open) {
            PROMISE(c->pc == w->pc,"where an open call stands");
            continue;
        }
        PROMISE(c->gas_used == w->used,"the gas of a call");
        PROMISE(equal(&w->result,c->result,c->result_count),"the result of a call");
        PROMISE(c->own.steps == w->steps,"the steps of a call");
        for (k = 0; k < CVM_SYS_COUNT; ++k) {
            PROMISE(c->own.syscalls[k].count == w->use[k].count &&
                    c->own.syscalls[k].items == w->use[k].items,"the syscalls of a call");
            for (kind = 0; kind <= (w->metering == CVM_BY_STEPS); ++kind) {
                use[kind][k].count += w->use[k].count;
                use[kind][k].items += w->use[k].items;
            }
        }
        steps += w->steps;
        if (w->metering == CVM_BY_STEPS) by_steps += w->steps;
    }
    if (m.status > CVM_PANICKED) return;
    PROMISE(r->total.steps == steps && r->by_steps.steps == by_steps,"the sums of steps");
    PROMISE(r->total.syscall_count == CVM_SYS_COUNT && r->by_steps.syscall_count == CVM_SYS_COUNT,
            "the sums have all syscalls");
    PROMISE(!memcmp(r->total.syscalls,use[0],sizeof use[0]) &&
            !memcmp(r->by_steps.syscalls,use[1],sizeof use[1]),"the sums of syscalls");
    for (k = 0; k <= CVM_MUL_MOD; ++k)
        PROMISE(!r->total.builtins[k] && !r->by_steps.builtins[k],"nobody used a builtin");
}

static void check_changes(const CvmReceipt *r)
{
    const CvmAccess *a;
    const Access *w;
    const Sent *s;
    size_t i;
    int apply;
    PROMISE(r->access_count == m.log_count,"the number of accesses");
    for (i = 0; i < m.log_count; ++i) {
        a = r->accesses+i;
        w = m.log+i;
        apply = !w->undone && (w->kind == CVM_ACCESS_WRITE || w->kind == CVM_ACCESS_DEPLOY ||
                               w->kind == CVM_ACCESS_REPLACE);
        PROMISE(a->kind == w->kind && a->call == w->call && same(&a->contract,w->contract) &&
                same(&a->key,w->key),"the accesses in order");
        PROMISE(same(&a->value,w->value),"the value of an access");
        PROMISE(a->undone == w->undone && a->apply == apply,"what the host has to change");
    }
    PROMISE(r->event_count == m.event_count,"the number of events");
    for (i = 0; i < m.event_count; ++i) {
        s = m.events+i;
        PROMISE(r->events[i].call == s->call && same(&r->events[i].contract,s->contract) &&
                equal(&s->keys,r->events[i].keys,r->events[i].key_count) &&
                equal(&s->data,r->events[i].data,r->events[i].data_count),"the events in order");
    }
    PROMISE(r->message_count == m.message_count,"the number of messages");
    for (i = 0; i < m.message_count; ++i) {
        s = m.messages+i;
        PROMISE(r->messages[i].call == s->call && same(&r->messages[i].contract,s->contract) &&
                same(&r->messages[i].to,s->to) &&
                equal(&s->data,r->messages[i].payload,r->messages[i].count),"the messages in order");
    }
}

/* With FUZZ_STATS: how the requests ended. */
static unsigned long ends[CVM_WHY_BUSY+1], nested_calls, failed_below;

static void report(void)
{
    int i;
    for (i = 0; i <= CVM_WHY_BUSY; ++i)
        if (ends[i]) printf("%8lu %s\n",ends[i],i ? cvm_reason_text((CvmReason)i) : "returned or panicked");
    printf("%8lu nested calls, %lu of them undone\n",nested_calls,failed_below);
}

/* With FUZZ_SHOW: what the input means, for whoever studies a failure. */
static void show(void)
{
    const Body *b;
    const Op *o;
    size_t i;
    int k, j;
    printf("request: class %lu kind %lu selector %lx contract %lu, %lu arguments, gas %lu, steps %lu, "
           "mode %lu; depth %lu, events %lu; limits: %lu steps, %lu calls, flags %lu; answer %lu is %d\n",
           request.class_hash.limb[0],request.kind,request.selector.limb[0],request.contract.limb[0],
           request.count,request.gas,request.steps,request.mode,rules.max_depth,rules.max_events,
           limits.steps,limits.calls,limits.flags,bad_at,mood);
    for (i = 1; i < ADDRESSES; ++i) if (placed[i]) printf(" %lu:%d",i,placed[i]);
    puts("");
    for (i = 0; i < CLASSES; ++i) for (k = 0; k < classes[i].count; ++k) {
        b = classes[i].bodies+k;
        printf("class %lu by %s, kind %lu selector %lx at %lu\n",100+i,
               metering[i] == CVM_BY_GAS ? "gas" : "steps",b->kind,b->selector.limb[0],b->pc);
        for (j = 0; j < b->count; ++j) {
            o = b->ops+j;
            printf("  %lu %s a %u n %u m %u x %lx%s expects %d spends %lu\n",o->pc,
                   o->kind == FAULT ? "fault" : o->kind == SPIN ? "spin" : forms[o->kind].name,
                   o->a,o->n,o->m,o->x.limb[0],o->copied ? " copied" : "",o->cells,o->spent);
        }
        printf("  %lu %s %s %u spends %lu\n",b->last,b->flag ? "panic" : "return",
               b->span ? "span" : "arguments",b->n,b->spent);
    }
}

static void check(const CvmReceipt *r)
{
    if (r->status != m.status || r->failure.reason != m.f.reason) {
        fprintf(stderr,"status %d, reason %d, pc %lu, depth %lu, but the model says %d, %d, %lu, %lu\n",
                r->status,r->failure.reason,r->failure.pc,r->failure.depth,
                m.status,m.f.reason,m.f.pc,m.f.depth);
        PROMISE(0,"the request ends as the model says");
    }
    PROMISE(asked.n == expected.n &&
            !memcmp(asked.at,expected.at,asked.n*sizeof *asked.at),"the host is asked once, in order");
    check_calls(r);
    if (m.status > CVM_PANICKED) {
        check_failure(r);
        if (m.status == CVM_ENDED) check_changes(r);
        return;
    }
    PROMISE(r->gas_used == m.calls[0].used && r->gas_left == request.gas-m.calls[0].used,
            "the gas of the request");
    PROMISE(equal(&m.calls[0].result,r->result,r->result_count),"the result of the request");
    check_changes(r);
}

/* What the model says to the request. */
static void predict(Wanted *t)
{
    Call *c;
    size_t i;
    memset(&m,0,sizeof m);
    m.f.call = CVM_NO_CALL;
    m.f.gas_left = request.gas;
    m.codes[t->class_hash.limb[0]-100] = 1;
    m.code_count = 1;
    if (invoke(NULL,t,&c)) {
        m.status = (CvmStatus)c->status;
        return;
    }
    m.f.steps = m.by_steps < request.steps ? m.by_steps : request.steps;
    if (m.status == CVM_ENDED) {
        /* No state escapes a protocol stop. The OS still needs the
         * ordered log, including the original values of written slots. */
        for (i = 0; i < m.call_count; ++i) m.calls[i].undone = 1;
        for (i = 0; i < m.log_count; ++i) m.log[i].undone = 1;
        m.event_count = m.message_count = 0;
    }
}

static CvmLimits choose_limits(unsigned which)
{
    CvmLimits l;
    memset(&l,0,sizeof l);
    l.bytes = 1UL << 26;
    l.steps = which == 1 ? 300 : 4096;
    l.calls = which == 2 ? 3 : CALLS;
    l.accesses = which == 3 ? 5 : LOG;
    l.events = l.messages = which == 3 ? 2 : 64;
    l.points = which == 3 ? 1 : 64;
    l.words = 1UL << 14;
    l.stack = 1024;
    l.cells = CELLS;
    l.builtin_cells = 64;
    l.segments = 32;
    l.dict_keys = l.dict_accesses = l.gates = l.cache_pairs = 8;
    return l;
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static const CvmWord loops[] = {0,CVM_WORKER_CHECKED,CVM_WORKER_TRACE};
    static CvmEngine *engine;
    static CvmWorker *workers[4][3];
    static Felt many[CELLS+1];
    CvmCallbacks host;
    CvmBlockInfo block;
    CvmTxInfo tx;
    CvmReceipt r;
    CvmWorker **slot;
    Wanted t;
    Input in;
    size_t i;
    unsigned which, loop, k, rounds;
    if (!engine) {
        PROMISE(!cvm_engine_create(CVM_ABI_VERSION,0,&engine),"there is an engine");
        run_all = hex("0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad");
        made_by = hex("0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194");
        big_key = hex("0x7ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        no_l1 = hex("0x10000000000000000000000000000000000000000");
        if (getenv("FUZZ_STATS")) atexit(report);
    }
    in.data = data;
    in.left = size;
    k = byte(&in);
    which = k < 128 ? 0 : k%4;
    loop = byte(&in)%3;
    slot = workers[which]+loop;
    limits = choose_limits(which);
    limits.flags = loops[loop];
    if (byte(&in) > 250) {                      /* a new one */
        cvm_worker_destroy(*slot);
        *slot = NULL;
    }
    if (!*slot) PROMISE(!cvm_worker_create(engine,&limits,slot),"there is a worker");
    worker = *slot;
    memset(&host,0,sizeof host);
    host.storage = ask_storage;
    host.class_hash = ask_class;
    host.class_code = ask_code;
    host.block_hash = ask_block;
    host.deploy_address = ask_address;
    host.meta_tx = ask_tx;
    host.secp = ask_secp;
    host.witness = see;
    memset(&block,0,sizeof block);
    block.number = 1000;
    memset(&tx,0,sizeof tx);
    tx.version = small(1);
    tx.chain_id = small(1);
    for (i = 0; i <= CELLS; ++i) many[i] = small(i);
    rounds = 1+below(&in,4);
    while (rounds--) {
        rules = starknet_0_14_4;
        rules.max_depth = 6-below(&in,6);
        k = byte(&in);
        if (k & 1) rules.max_events = 1+(k >> 1 & 3);
        if (k & 8) rules.max_event_keys = 2;
        if (k & 16) rules.max_event_data = 2;
        if (k & 32) rules.call_execute = CVM_ALLOWED;
        if (k & 64) rules.any_l1_address = CVM_ALLOWED;
        if (k & 128) rules.validate_deploy = CVM_ALLOWED;
        for (i = 0; i < CLASSES; ++i) {
            choose_class(&in,classes+i);
            metering[i] = byte(&in) > 190 ? CVM_BY_STEPS : CVM_BY_GAS;
            PROMISE(!cvm_class_compile(engine,classes[i].script.code,classes[i].script.n,
                                       classes[i].script.hints,classes[i].script.hint_count,
                                       classes[i].script.entries,classes[i].script.entry_count,
                                       images+i,NULL),"the class compiles");
        }
        for (i = 0; i < ADDRESSES; ++i) {
            k = byte(&in);
            placed[i] = i > 9 || k > 248 ? 0 : 100+(int)(k < 245 ? k%CLASSES : k%6);
        }
        memset(&request,0,sizeof request);
        memset(&t,0,sizeof t);
        k = byte(&in)%CLASSES;
        request.code.image = images[k];
        request.code.metering = metering[k];
        request.class_hash = t.class_hash = small(100+k);
        request.rules = &rules;
        request.host = &host;
        request.block = &block;
        request.tx = &tx;
        request.mode = byte(&in) > 225 ? CVM_VALIDATE : CVM_EXECUTE;
        k = byte(&in);
        request.kind = t.kind = k < 200 ? CVM_EXTERNAL : k < 230 ? CVM_CONSTRUCTOR : CVM_L1_HANDLER;
        request.selector = t.selector = t.kind == CVM_EXTERNAL ? choose_selector(&in) : small(1);
        if (t.kind == CVM_CONSTRUCTOR) t.selector = small(1);
        request.contract = t.contract = small(1+below(&in,9));
        request.caller = t.caller = small(77);
        request.args = many;
        k = byte(&in);
        request.count = t.args.n = k < 200 ? 4 : k < 250 ? k%(ARGS_MOST+1) : k == 255 ? CELLS+1 : 0;
        if (request.count > CELLS) t.args.n = ARGS_MOST;
        memcpy(t.args.at,many,t.args.n*sizeof *many);
        k = byte(&in);
        request.gas = t.gas = k < 180 ? 100000000 : k < 255 ? bytes(&in,3)%600000 : 0;
        k = byte(&in);
        request.steps = k < 120 ? 1000000 : k < 250 ? 3*bytes(&in,1) : 0;
        mood = GOOD;
        bad_at = below(&in,20);
        k = byte(&in);
        bad_code = k & 1 ? -1 : 77;
        if (k > 170) mood = (int)(k%MOODS);
        asked.n = expected.n = 0;
        memset(&asked,0,sizeof asked);
        memset(&expected,0,sizeof expected);
        if (getenv("FUZZ_SHOW")) show();
        predict(&t);
        cvm_worker_call(worker,&request,&r);
        ++ends[m.f.reason];
        for (i = 1; i < m.call_count; ++i) {
            ++nested_calls;
            failed_below += (unsigned long)m.calls[i].undone;
        }
        check(&r);
        for (i = 0; i < CLASSES; ++i) {
            cvm_class_destroy(images[i]);
            images[i] = NULL;
        }
    }
    return 0;
}
