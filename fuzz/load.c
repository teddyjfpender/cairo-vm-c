/* Bytes from outside, taken as they are: classes with any words, hints and
 * entries, any limits and requests, text and saved memory. Promises: every
 * input is accepted or refused with an error, never a fault, and what is
 * accepted runs the same in the checked and the fast loop. */
#include "encode.h"
#include "engine.h"
#include "input.h"
#include "program.h"
#include "starknet_0_14_4.h"

#define WORDS 64

static size_t extent(Input *in)
{
    unsigned n;
    n = byte(in);
    /* Small, or far more than any machine has. */
    return n < 248 ? n : ((size_t)-1 >> (n-248));
}

/* Seldom anything but the usual. An input that is used up gives zeros. They
 * must mean the usual here, as a limit of zero is the default, and tables of
 * that size take most of the time. */
static size_t limit(Input *in, size_t usual)
{
    return byte(in) % 16 == 15 ? extent(in) : usual;
}

static Felt raw(Input *in)
{
    Felt x;
    unsigned kind;
    int i;
    kind = byte(in);
    if (kind < 128) return value(in);
    x = small(bytes(in,8));
    if (kind < 192) x.limb[1] = kind & 1;
    else for (i = 1; i < 4; ++i) x.limb[i] = bytes(in,8); /* often not a felt */
    return x;
}

static int choice(Input *in, int n)
{
    unsigned x;
    x = byte(in);
    return x < 250 ? (int)(x % (unsigned)n) : (int)bytes(in,4);
}

static CvmRef reference(Input *in)
{
    CvmRef r;
    r.fp = choice(in,2);
    r.offset = byte(in) & 7 ? (int)byte(in)-128 : (int)bytes(in,4);
    return r;
}

/* Any kind with any operands. Most hints then get the plainest operands, as
 * otherwise nearly every class would be refused. */
static CvmHint any_hint(Input *in, size_t words)
{
    CvmHint h;
    int i;
    memset(&h,0,sizeof h);
    h.pc = byte(in) & 15 ? byte(in)%words : extent(in);
    h.kind = (CvmHintKind)choice(in,CVM_HINT_COUNT);
    if (byte(in) > 250) h.kind = (CvmHintKind)(CVM_NO_CHEATCODE+below(in,40));
    for (i = 0; i < CVM_HINT_OPERANDS; ++i) {
        h.args[i].kind = (CvmExprKind)choice(in,CVM_MUL_REF+1);
        h.args[i].a = reference(in);
        h.args[i].b = reference(in);
        if (byte(in) & 1) h.args[i].imm = raw(in);
        h.out[i] = reference(in);
    }
    if (!cvm_hint_refused(&h) || !(byte(in) & 15)) return h;
    for (i = 0; i < CVM_HINT_OPERANDS; ++i) {
        h.args[i].kind = CVM_DEREF;
        h.args[i].a.fp = h.args[i].a.fp & 1;
        h.args[i].a.offset = (int)below(in,48)-24;
        h.out[i].fp = h.out[i].fp & 1;
        h.out[i].offset = (int)below(in,48)-24;
    }
    return h;
}

/* A refusal names the thing that is wrong, and it is wrong. */
static void refusal(const CvmClassError *wrong, size_t words, const CvmHint *hints,
                    size_t count, size_t entries)
{
    const char *why;
    PROMISE(wrong->reason && *wrong->reason,"a refused class has a reason");
    if (!wrong->what) return;
    if (!strcmp(wrong->what,"code")) PROMISE(wrong->index < words,"a word of the code");
    else if (!strcmp(wrong->what,"entry")) PROMISE(wrong->index < entries,"an entry");
    else {
        PROMISE(!strcmp(wrong->what,"hint") && wrong->index < count &&
                wrong->pc == hints[wrong->index].pc,"a hint and its place");
        why = cvm_hint_refused(hints+wrong->index);
        PROMISE(!why || !strcmp(why,wrong->reason),"one reason for a hint");
    }
}

/* Whatever the input says, often nothing that a host may answer. */
typedef struct { Felt value; int code; } Answer;

static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    const Answer *a;
    (void)contract; (void)key;
    a = context;
    *value = a->value;
    return a->code;
}

/* Starknet's prices and limits, with one field of any value now and then. */
static CvmRules any_rules(Input *in, CvmPrice *prices)
{
    CvmRules r;
    CvmWord x;
    size_t i;
    r = starknet_0_14_4;
    memcpy(prices,starknet_syscalls,sizeof starknet_syscalls);
    r.syscalls = prices;
    if (byte(in) & 7) return r;
    x = byte(in) & 1 ? below(in,64) : bytes(in,8);
    i = below(in,CVM_SYS_COUNT);
    switch (below(in,14)) {
    case 0: prices[i].base = x; break;
    case 1: prices[i].item = x; break;
    case 2: r.syscalls = NULL; break;
    case 3: r.syscall_count = x; break;
    case 4: r.syscall_prepaid = x; break;
    case 5: r.entry = x; break;
    case 6: r.steps_call_gas = x; break;
    case 7: r.builtins.pedersen = x; break;
    case 8: r.builtins.blake = x; break;
    case 9: r.max_depth = x; break;
    case 10: r.max_events = r.max_event_keys = x; break;
    case 11: r.call_execute = x; break;
    case 12: r.validate_deploy = x; break;
    default: r.any_l1_address = x;
    }
    return r;
}

static void class_from_bytes(Input *in)
{
    static CvmEngine *engine;
    /* As Starknet hands them to an entry point. */
    static const CvmBuiltin in_order[CVM_ENTRY_BUILTINS] = {
        CVM_PEDERSEN, CVM_RANGE128, CVM_BITWISE, CVM_EC_OP, CVM_POSEIDON, CVM_ARENA,
        CVM_RANGE96, CVM_ADD_MOD, CVM_MUL_MOD, CVM_KECCAK, CVM_KECCAK, CVM_KECCAK};
    static Felt code[WORDS], args[16];
    CvmHint hints[8];
    CvmEntry entry[2];
    CvmPrice prices[CVM_SYS_COUNT];
    CvmRules rules;
    CvmCallbacks host;
    Answer answer;
    CvmLimits l;
    CvmRequest q;
    CvmReceipt first, next;
    CvmClassError wrong;
    CvmClass *image;
    CvmWorker *w;
    CvmError e[2];
    CvmStatus status[2];
    size_t i, j, words, count, entries;
    if (!engine) PROMISE(!cvm_engine_create(CVM_ABI_VERSION,0,&engine),"an engine is created");
    words = 1+below(in,WORDS);
    count = below(in,9);
    memset(entry,0,sizeof entry);
    for (i = 0; i < 2; ++i) {
        entry[i].selector = byte(in) & 7 ? small(1+i) : raw(in);
        entry[i].kind = byte(in) & 7 ? 1 : (CvmWord)choice(in,5);
        entry[i].pc = byte(in) & 7 ? byte(in)%words : extent(in);
        entry[i].count = byte(in) & 7 ? below(in,4) : extent(in);
        for (j = 0; j < CVM_ENTRY_BUILTINS; ++j)
            entry[i].builtins[j] = (byte(in) & 15 ? in_order[j] : (CvmBuiltin)choice(in,14));
    }
    for (i = 0; i < words; ++i) code[i] = raw(in);
    for (i = 0; i < count; ++i) {
        hints[i] = any_hint(in,words);
        if (i && hints[i].pc < hints[i-1].pc && byte(in) & 15) hints[i].pc = hints[i-1].pc;
    }
    entries = 1+below(in,2);
    if (cvm_class_compile(engine,code,words,hints,count,entry,entries,&image,&wrong)) {
        PROMISE(!image,"a refused class leaves no handle");
        refusal(&wrong,words,hints,count,entries);
        return;
    }
    for (i = 0; i < count; ++i)
        PROMISE(!cvm_hint_refused(hints+i),"an accepted class has only hints that run");
    memset(&l,0,sizeof l);
    l.bytes = limit(in,1UL << 26);
    l.segments = limit(in,24);
    l.stack = limit(in,512);
    l.cells = limit(in,64);
    l.builtin_cells = limit(in,64);
    l.steps = limit(in,256);
    l.accesses = limit(in,1+below(in,3));
    l.events = limit(in,1+below(in,3));
    l.messages = limit(in,2);
    l.points = limit(in,2);
    l.calls = limit(in,4);
    l.words = limit(in,256);
    l.cache_pairs = limit(in,8);
    l.dict_keys = limit(in,8);
    l.dict_accesses = limit(in,16);
    l.gates = limit(in,4);
    for (i = 0; i < 16; ++i) args[i] = byte(in) & 31 ? value(in) : raw(in);
    rules = any_rules(in,prices);
    answer.value = raw(in);
    answer.code = choice(in,4);
    memset(&host,0,sizeof host);
    host.context = &answer;
    host.storage = storage;
    memset(&q,0,sizeof q);
    q.rules = byte(in) & 31 ? &rules : NULL;
    q.host = byte(in) & 7 ? &host : NULL;
    q.code.image = image;
    q.code.metering = byte(in) & 7 ? 1+below(in,2) : bytes(in,1);
    q.mode = byte(in) & 7 ? 1+below(in,2) : bytes(in,8);
    q.kind = entry[0].kind;
    q.selector = entry[0].selector;
    q.contract = byte(in) & 7 ? small(5) : raw(in);
    q.gas = byte(in) & 7 ? 1000000 : bytes(in,8);
    q.steps = byte(in) & 7 ? 256 : extent(in);
    q.args = args;
    q.count = below(in,17);
    q.flags = byte(in) & 7 ? 0 : bytes(in,1);
    q.seed[0] = byte(in) & 1;
    memset(&first,0,sizeof first);
    memset(status,0,sizeof status);
    for (i = 0; i < 2; ++i) {
        l.flags = i ? 0 : CVM_WORKER_CHECKED;
        e[i] = cvm_worker_create(engine,&l,&w);
        if (!e[i]) {
            status[i] = cvm_worker_call(w,&q,&next);
            PROMISE(status[i] == next.status && status[i] <= CVM_BAD_REQUEST,"the status is known");
            if (!i) {
                first = next;
                program_count(next.total.steps,next.failure.error);
            } else PROMISE(first.total.steps == next.total.steps && first.gas_left == next.gas_left &&
                         first.failure.reason == next.failure.reason &&
                         first.failure.error == next.failure.error &&
                         first.failure.pc == next.failure.pc &&
                         first.result_count == next.result_count &&
                         first.access_count == next.access_count,
                         "checked and fast worker give one receipt");
        } else PROMISE(!w,"a refused worker leaves no handle");
        cvm_worker_destroy(w);
    }
    PROMISE(e[0] == e[1] && status[0] == status[1],"checked and fast worker give one status");
    cvm_class_destroy(image);
}

/* The CPU from any registers, on words that need not be a program. */
static void words_from_bytes(Input *in)
{
    static const size_t caps[4] = {WORDS+8,96,40,40};
    static CvmRegs rows[2][64];
    Felt code[WORDS];
    CvmProgram *p;
    Cvm *v[2];
    CvmAddr a, stop;
    CvmValue x, y;
    CvmRegs r, s;
    CvmError e[2];
    size_t words, done[2], budget, i, j;
    words = 1+below(in,WORDS);
    for (i = 0; i < words; ++i) code[i] = raw(in);
    p = cvm_program(code,words);
    if (!p) return;
    r.pc.seg = byte(in) & 15 ? 0 : (long)bytes(in,8);
    r.pc.off = byte(in) & 15 ? below(in,4) : bytes(in,8);
    r.ap = byte(in) & 15 ? 8+below(in,24) : bytes(in,8);
    r.fp = byte(in) & 15 ? 4+below(in,16) : bytes(in,8);
    stop.seg = 0;
    stop.off = byte(in);
    budget = 1+below(in,63);
    j = byte(in);
    for (i = 0; i < 2; ++i) {
        v[i] = cvm_new(p,caps,4,7);
        PROMISE(v[i],"a VM is created");
        cvm_require_v4(v[i],(int)(j & 1));
    }
    for (i = below(in,48); i-- > 0;) {
        a.seg = 1+(long)below(in,3);
        a.off = below(in,40);
        if (byte(in) & 1) {
            x.kind = CVM_FELT;
            x.as.f = raw(in);
        } else {
            memset(&x,0,sizeof x);
            x.kind = byte(in) & 31 ? CVM_PTR : choice(in,4);
            x.as.p.seg = byte(in) & 15 ? (long)below(in,4) : (long)bytes(in,8);
            x.as.p.off = byte(in) & 15 ? below(in,40) : bytes(in,8);
        }
        PROMISE(cvm_write(v[0],a,x) == cvm_write(v[1],a,x),"equal writes give one answer");
    }
    for (i = 0; i < 2; ++i) {
        cvm_start(v[i],r);
        e[i] = cvm_run(v[i],budget,j & 2 ? &stop : NULL,j & 4 ? rows[i] : NULL,done+i,(int)i);
    }
    program_count(done[0],e[0]);
    r = cvm_regs(v[0]);
    s = cvm_regs(v[1]);
    PROMISE(e[0] == e[1] && done[0] == done[1] && r.pc.seg == s.pc.seg && r.pc.off == s.pc.off &&
            r.ap == s.ap && r.fp == s.fp,"checked and fast loop end alike");
    PROMISE(!(j & 4) || !memcmp(rows[0],rows[1],done[0]*sizeof **rows),"traces are equal");
    for (a.seg = 0; a.seg < 4; ++a.seg) {
        PROMISE(cvm_size(v[0],a.seg) == cvm_size(v[1],a.seg),"segments have one size");
        for (a.off = 0; a.off < cvm_size(v[0],a.seg); ++a.off) {
            x = cvm_read(v[0],a);
            y = cvm_read(v[1],a);
            PROMISE(x.kind == y.kind && (x.kind == CVM_EMPTY || !memcmp(&x.as,&y.as,
                    x.kind == CVM_PTR ? sizeof x.as.p : sizeof x.as.f)),"cells are equal");
        }
    }
    cvm_free(v[0]);
    cvm_free(v[1]);
    cvm_program_free(p);
}

typedef struct { unsigned char data[8192]; size_t n; } Bytes;

static CvmError collect(void *context, const unsigned char *data, size_t n)
{
    Bytes *b;
    b = context;
    PROMISE(n <= sizeof b->data-b->n,"a saved memory has only the cells of the VM");
    memcpy(b->data+b->n,data,n);
    b->n += n;
    return CVM_OK;
}

static void append(Bytes *b, unsigned long x)
{
    int i;
    for (i = 0; i < 8; ++i, x >>= 8) b->data[b->n++] = (unsigned char)x;
}

/* The records of a Cairo PIE: an address and a value of 32 bytes each. */
static void memory_from_bytes(Input *in)
{
    static const size_t caps[4] = {4,64,32,32};
    static const Felt code[2] = {{{1,0,0,0}},{{2,0,0,0}}};
    static Bytes given, saved;
    CvmProgram *p;
    Cvm *v;
    Felt x;
    unsigned long key;
    size_t i, j, n;
    given.n = saved.n = 0;
    key = 1UL << 63;
    for (n = below(in,40); n-- > 0;) {
        key += byte(in) & 15 ? below(in,3) : (unsigned long)below(in,4) << 47;
        x = raw(in);
        if (byte(in) & 1) { /* a pointer */
            x = small((unsigned long)below(in,5) << 47 | below(in,48));
            x.limb[3] = 1UL << 63;
        }
        append(&given,byte(in) & 63 ? key : bytes(in,8));
        for (i = 0; i < 4; ++i) append(&given,x.limb[i]);
        ++key;
    }
    if (!(byte(in) & 63)) given.n += byte(in) % 40;
    p = cvm_program(code,2);
    v = p ? cvm_new(p,caps,4,0) : NULL;
    PROMISE(v && !cvm_bind(v,3,CVM_RANGE128),"a VM is created");
    if (cvm_load_pie(v,given.data,given.n)) {
        for (i = 1; i < 4; ++i) PROMISE(!cvm_size(v,(long)i),"a refused memory changes nothing");
    } else {
        PROMISE(!cvm_encode_pie(v,collect,&saved),"a loaded memory can be saved");
        for (i = j = 0; i < saved.n; i += 40)
            if (j < given.n && !memcmp(saved.data+i,given.data+j,40)) j += 40;
            else PROMISE(i < 80,"a saved memory has the loaded cells and the program only");
        PROMISE(j == given.n,"every loaded cell is saved");
    }
    cvm_free(v);
    cvm_program_free(p);
}

static void text_from_bytes(Input *in)
{
    char text[128], hex[FELT_HEX_SIZE];
    Felt x, y;
    size_t n;
    n = in->left < sizeof text-1 ? in->left : sizeof text-1;
    memcpy(text,in->data,n);
    text[n] = 0;
    if (!felt_parse(&x,text)) return;
    PROMISE(felt_valid(&x),"a parsed number is a felt");
    felt_hex(hex,&x);
    PROMISE(felt_parse(&y,hex) && !memcmp(&x,&y,sizeof x),"a printed felt reads back");
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    Input in;
    in.data = data;
    in.left = size;
    switch (byte(&in) % 8) {
    case 0: case 1: case 2: class_from_bytes(&in); break;
    case 3: case 4: case 5: words_from_bytes(&in); break;
    case 6: memory_from_bytes(&in); break;
    default: text_from_bytes(&in);
    }
    return 0;
}
