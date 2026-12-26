/* Every syscall: its answer, its exact price, one gas less, every malformed
 * cell, and what the receipt counts. Packets, prices and answers here come
 * from the protocol's definition and from published hash vectors. */
#include "contract.h"
#include "starknet_0_14_4.h"

CvmError window_holes(const Cvm *vm, CvmRegs initial, size_t steps,
                      const size_t *readonly, size_t count, size_t *holes);

#define ENTRY 10000UL
#define PREPAID 10000UL
/* Where run_case puts things in the arguments. */
enum { KECCAK = 0, SHA_BLOCK = 17, SHA_STATE = 33, WIDE_BLOCK = 41, WIDE_STATE = 57,
       SMALL = 65, ARGUMENTS = 81 };
static Felt arguments[ARGUMENTS];

/* A cell of a packet is a felt, a pointer into the arguments or a copy of an
 * earlier cell of the syscall segment. wrong lists what must be refused in its
 * place: a pointer, a felt, 2, 2^64, 2^128, 2^251, and two that the protocol
 * notices only after the charge: an L1 address of 2^251 and an unknown point. */
typedef struct {
    char kind;                  /* f, p, c */
    CvmWord value;
    const char *wrong;          /* of p f 2 w h a, l o */
} Cell;

typedef struct {
    const char *name;
    int sys, points;            /* points made before, by the New of this curve */
    Cell cells[8];
    size_t size;
    CvmWord price, items;       /* full price with its items */
    size_t answers;             /* cells after gas and flag */
    const char *out[4];         /* felts, or NULL for a pointer */
} Case;

#define FELT(x) {'f', x, "p"}
#define ZERO {'f', 0, "p2w"}
#define KEY(x) {'f', x, "pa"}
#define HALF(x) {'f', x, "ph"}
#define BIT(x) {'f', x, "p2w"}
#define NUMBER(x) {'f', x, "pw"}
#define FROM(x) {'p', x, "f"}
#define POINT(i) {'c', 2+4+2+1+(i)*(6+4), "fo"}
#define HALVES(a,b,c,d) HALF(a), HALF(b), HALF(c), HALF(d)

static const Case cases[] = {
    {"StorageRead", CVM_SYS_STORAGE_READ, 0, {ZERO, KEY(3)}, 2, 24070, 0, 1, {"0x3eb"}},
    {"StorageWrite", CVM_SYS_STORAGE_WRITE, 0, {ZERO, KEY(3), FELT(8)}, 3, 59970, 0, 0, {0}},
    {"EmitEvent", CVM_SYS_EMIT_EVENT, 0,
     {FROM(65), FROM(67), FROM(67), FROM(70)}, 4, 10000, 0, 0, {0}},
    {"GetBlockHash", CVM_SYS_GET_BLOCK_HASH, 0, {NUMBER(990)}, 1, 10810, 0, 1, {"0x1766"}},
    {"GetClassHashAt", CVM_SYS_GET_CLASS_HASH_AT, 0, {KEY(1)}, 1, 10000, 0, 1, {"0x64"}},
    {"GetExecutionInfo", CVM_SYS_GET_EXECUTION_INFO, 0, {{0,0,0}}, 0, 11240, 0, 1, {NULL}},
    /* Keccak-256 of nothing: one round of the padded empty message. */
    {"Keccak", CVM_SYS_KECCAK, 0, {FROM(KECCAK), FROM(KECCAK+17)}, 2, 10000+165137, 1, 2,
     {"0xc003c7dcb27d7e923c23f7860146d2c5", "0x70a4855d04d8fa7b3b2782ca53b600e5"}},
    {"ReplaceClass", CVM_SYS_REPLACE_CLASS, 0, {FELT(100)}, 1, 10000, 0, 0, {0}},
    {"SendMessageToL1", CVM_SYS_SEND_MESSAGE_TO_L1, 0,
     {{'f', 9, "pl"}, FROM(65), FROM(68)}, 3, 12770+3*600, 3, 0, {0}},
    {"Sha256ProcessBlock", CVM_SYS_SHA256_PROCESS_BLOCK, 0,
     {FROM(SHA_STATE), FROM(SHA_BLOCK)}, 2, 839995, 0, 1, {NULL}},
    {"Sha512ProcessBlock", CVM_SYS_SHA512_PROCESS_BLOCK, 0,
     {FROM(WIDE_STATE), FROM(WIDE_BLOCK)}, 2, 2413810, 0, 1, {NULL}},
    /* The curve library of the tests answers x = 10*operation+curve. */
    {"Secp256k1New", CVM_SYS_SECP256K1_NEW, 0, {HALVES(5,0,6,0)}, 4, 46950, 0, 2, {"0x0", NULL}},
    {"Secp256k1New", CVM_SYS_SECP256K1_NEW, 0, {HALVES(404,0,6,0)}, 4, 46950, 0, 2,
     {"0x1", "0x0"}},
    {"Secp256k1New", CVM_SYS_SECP256K1_NEW, 0, {HALVES(0,0,0,0)}, 4, 46950, 0, 2, {"0x0", NULL}},
    {"Secp256k1GetPointFromX", CVM_SYS_SECP256K1_GET_POINT_FROM_X, 0,
     {HALF(5), HALF(0), BIT(1)}, 3, 40500, 0, 2, {"0x0", NULL}},
    {"Secp256k1Add", CVM_SYS_SECP256K1_ADD, 2, {POINT(0), POINT(1)}, 2, 42030, 0, 1, {NULL}},
    {"Secp256k1Mul", CVM_SYS_SECP256K1_MUL, 1, {POINT(0), HALF(1), HALF(2)}, 3, 8142650, 0, 1,
     {NULL}},
    {"Secp256k1GetXy", CVM_SYS_SECP256K1_GET_XY, 1, {POINT(0)}, 1, 20470, 0, 4,
     {"0x0", "0x0", "0x0", "0x70000000000000000"}},
    {"Secp256r1New", CVM_SYS_SECP256R1_NEW, 0, {HALVES(5,0,6,0)}, 4, 59830, 0, 2, {"0x0", NULL}},
    {"Secp256r1GetPointFromX", CVM_SYS_SECP256R1_GET_POINT_FROM_X, 0,
     {HALF(404), HALF(0), BIT(0)}, 3, 53380, 0, 2, {"0x1", "0x0"}},
    {"Secp256r1Add", CVM_SYS_SECP256R1_ADD, 2, {POINT(0), POINT(1)}, 2, 62490, 0, 1, {NULL}},
    {"Secp256r1Mul", CVM_SYS_SECP256R1_MUL, 1, {POINT(0), HALF(1), HALF(2)}, 3, 13510870, 0, 1,
     {NULL}},
    {"Secp256r1GetXy", CVM_SYS_SECP256R1_GET_XY, 1, {POINT(0)}, 1, 20670, 0, 4,
     {"0x1", "0x0", "0x0", "0x70000000000000000"}}
};

static Script script;
/* What see() copies from the syscall segment. */
static CvmValue seen[16];
static size_t from;
/* Cells of that segment with pointers to what the Starknet OS reads as a whole:
 * execution info and the results of successful calls. */
static size_t whole[4], wholes;
static size_t replayed;

static CvmValue cell_at(const CvmWitness *s, size_t seg, size_t off)
{
    CvmAddr at;
    at.seg = (long)seg;
    at.off = off;
    return cvm_read(s->memory,at);
}

static int holds(const CvmWitness *s, size_t seg, size_t off, Felt f)
{
    CvmValue x;
    x = cell_at(s,seg,off);
    return x.kind == CVM_FELT && same(&x.as.f,f);
}

/* Compare the counts of a call with a replay that shares no code with them. */
static int see(void *world, const CvmWitness *s)
{
    static const size_t widths[] = {0,1,1,1,5,3,6,7,16,3,2,7,7};
    const World *w = world;
    const CvmCall *c;
    const CvmEntry *e;
    CvmRegs first;
    size_t i, n, readonly[6], holes, used;
    c = cvm_call_at(w->worker,s->call);
    for (e = script.entries; !same(&e->selector,c->selector); ++e) ;
    n = e->count;
    for (i = 0; i < 16; ++i) seen[i] = cell_at(s,n+3,from+i);
    if (s->error) return CVM_HOST_OK;
    first.pc.seg = 0;
    first.pc.off = e->pc;
    first.ap = first.fp = n+6;
    readonly[0] = n+2;
    readonly[1] = n+4;
    for (i = 0; i < wholes; ++i) readonly[i+2] = (size_t)cell_at(s,n+3,whole[i]).as.p.seg;
    assert(!window_holes(s->memory,first,s->steps,readonly,wholes+2,&holes));
    assert(c->own.steps == s->steps);
    assert(c->own.holes == (w->call.flags & CVM_COUNT_HOLES || c->metering == CVM_BY_STEPS ?
                            holes : 0));
    for (i = 0; i < n; ++i) {
        used = cvm_size(s->memory,(long)i+2)-(e->builtins[i] == CVM_ARENA ? 3 : 0);
        /* An instance that has its inputs counts, with or without outputs. */
        assert(c->own.builtins[e->builtins[i]] ==
               (used+widths[e->builtins[i]]-1)/widths[e->builtins[i]]);
    }
    ++replayed;
    return CVM_HOST_OK;
}

static void put_cell(const Cell *c, char wrong)
{
    Felt x = {{0,0,0,0}};
    x.limb[0] = c->value;
    switch (wrong) {
    case 'p': arg(&script,0); return;
    case 'f': word(&script,7); return;
    case '2': word(&script,2); return;
    case 'w': x.limb[0] = 0; x.limb[1] = 1; put(&script,x); return;
    case 'h': x.limb[0] = 0; x.limb[2] = 1; put(&script,x); return;
    case 'l':
    case 'a': x.limb[0] = 0; x.limb[3] = 1UL << 59; put(&script,x); return;
    case 'o':                   /* the point after the last one */
        load_from(&script,c->value);
        op(&script,0x482680017fff8000UL);
        op(&script,12);
        store_at(&script,script.cursor++);
        return;
    }
    if (c->kind == 'f') put(&script,x);
    else if (c->kind == 'p') arg(&script,c->value);
    else copy(&script,c->value);
}

/* One entry point: some points, then the syscall. Returns the cell where its
 * answer begins. */
static size_t build(const Case *c, CvmWord selector, size_t bad, char wrong, size_t answers)
{
    size_t i, at;
    entry(&script,CVM_EXTERNAL,num(selector));
    for (i = 0; i < (size_t)c->points; ++i) {
        ask(&script,c->sys >= CVM_SYS_SECP256R1_ADD ? "Secp256r1New" : "Secp256k1New");
        word(&script,7); word(&script,0); word(&script,8); word(&script,0);
        answer(&script,6,2);
    }
    ask(&script,c->name);
    for (i = 0; i < c->size; ++i) put_cell(c->cells+i,i == bad ? wrong : 0);
    at = answer(&script,c->size+2,answers);
    leave(&script,0,ARGS,0,0);
    return at;
}

/* The state after one block of "abc", FIPS 180-4. */
static const CvmWord digest[2][8] = {
    {0xba7816bfUL, 0x8f01cfeaUL, 0x414140deUL, 0x5dae2223UL,
     0xb00361a3UL, 0x96177a9cUL, 0xb410ff61UL, 0xf20015adUL},
    {0xddaf35a193617abaUL, 0xcc417349ae204131UL, 0x12e6fa4e89a97ea2UL, 0x0a9eeee64b55d39aUL,
     0x2192992a274fc1a8UL, 0x36ba3c23a3feebbdUL, 0x454d4423643ce80eUL, 0x2a9ac94fa54ca49fUL}
};

static void fill_arguments(void)
{
    static const CvmWord state[8] = {
        0x6a09e667UL, 0xbb67ae85UL, 0x3c6ef372UL, 0xa54ff53aUL,
        0x510e527fUL, 0x9b05688cUL, 0x1f83d9abUL, 0x5be0cd19UL};
    static const CvmWord wide[8] = {
        0x6a09e667f3bcc908UL, 0xbb67ae8584caa73bUL, 0x3c6ef372fe94f82bUL, 0xa54ff53a5f1d36f1UL,
        0x510e527fade682d1UL, 0x9b05688c2b3e6c1fUL, 0x1f83d9abfb41bd6bUL, 0x5be0cd19137e2179UL};
    size_t i;
    memset(arguments,0,sizeof arguments);
    arguments[KECCAK] = num(1);
    arguments[KECCAK+16] = num(1UL << 63);
    arguments[SHA_BLOCK] = num(0x61626380UL);
    arguments[SHA_BLOCK+15] = num(24);
    arguments[WIDE_BLOCK] = num(0x6162638000000000UL);
    arguments[WIDE_BLOCK+15] = num(24);
    for (i = 0; i < 8; ++i) {
        arguments[SHA_STATE+i] = num(state[i]);
        arguments[WIDE_STATE+i] = num(wide[i]);
    }
    for (i = 0; i < 16; ++i) arguments[SMALL+i] = num(i);
}

static void every_syscall(void)
{
    World w;
    CvmBlockInfo block;
    const Case *c;
    const CvmResources *r;
    CvmWord price, before, selector;
    const char *p;
    size_t i, j, k, at, refused, points;
    CvmWord paid;
    int late[64], used[CVM_SYS_COUNT] = {0};
    open_world(&w,NULL);
    memset(&block,0,sizeof block);
    block.number = 1000;
    w.call.block = &block;
    w.call.args = arguments;
    w.call.count = ARGUMENTS;
    w.call.flags = CVM_COUNT_HOLES;
    w.look = see;
    refused = 0;
    for (i = 0; i < sizeof cases/sizeof *cases; ++i) {
        c = cases+i;
        used[c->sys] = 1;
        memset(&script,0,sizeof script);
        at = build(c,1,99,0,c->answers);
        build(c,2,99,0,2);
        selector = 3;
        for (j = 0; j < c->size; ++j)
            for (p = c->cells[j].wrong; *p; ++p) {
                late[selector] = *p == 'l' || *p == 'o';
                build(c,selector++,j,*p,c->answers);
            }
        place(&w,0,&script);
        w.call.code.image = w.classes[0];
        before = ENTRY+(CvmWord)c->points*
            ((c->sys >= CVM_SYS_SECP256R1_ADD ? 59830UL : 46950UL)-PREPAID);
        price = c->price-PREPAID;
        points = (size_t)c->points;
        from = at;
        wholes = 0;
        if (c->sys == CVM_SYS_GET_EXECUTION_INFO) whole[wholes++] = at+2;
        /* Exactly enough gas. */
        w.call.gas = before+price;
        if (run(&w,0,num(1)) != CVM_RETURNED) assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING));
        assert(!w.r.gas_left && w.r.gas_used == before+price);
        assert(same(&seen[0].as.f,num(0)) && same(&seen[1].as.f,num(0)));
        for (j = 0; j < c->answers; ++j) {
            if (c->out[j]) assert(seen[2+j].kind == CVM_FELT &&
                                  same(&seen[2+j].as.f,hex(c->out[j])));
            else assert(seen[2+j].kind == CVM_PTR);
        }
        assert(!seen[2+j].kind);
        r = &w.r.total;
        assert(r->syscalls[c->sys].count == 1 && r->syscalls[c->sys].items == c->items);
        for (k = 0; k < r->syscall_count; ++k)
            if ((int)k != c->sys && r->syscalls[k].count)
                assert(points && r->syscalls[k].count == points &&
                       (k == CVM_SYS_SECP256K1_NEW || k == CVM_SYS_SECP256R1_NEW));
        wholes = 0;
        /* One gas less than the price: the contract keeps what it had. A free
         * syscall cannot run out. */
        if (price) {
            w.call.gas = before+price-1;
            assert(run(&w,0,num(2)) == CVM_RETURNED);
            /* Keccak has paid its base price, which is prepaid in full. */
            assert(w.r.gas_left == price-1 && w.r.gas_used == before);
            assert(same(&seen[0].as.f,num(price-1)) && same(&seen[1].as.f,num(1)));
            assert(seen[2].kind == CVM_PTR && seen[3].kind == CVM_PTR &&
                   seen[3].as.p.off == seen[2].as.p.off+1);
            assert(!w.r.total.syscalls[c->sys].items && !w.r.access_count && !w.r.message_count);
        }
        w.call.gas = 100000000;
        for (k = 3; k < selector; ++k, ++refused) {
            run(&w,0,num(k));
            if (w.r.status != CVM_ENDED) fprintf(stderr,"%s, wrong cell %lu\n",c->name,k-3);
            assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
            /* The revert fee counts up to the last syscall that was paid. */
            paid = late[k] ? before+price : points ? before : 0;
            assert(w.r.failure.gas_left == w.call.gas-paid);
            assert(same(&w.r.failure.syscall,text(c->name)));
        }
        cvm_class_destroy(w.classes[0]);
        w.classes[0] = NULL;
    }
    for (i = 0; i < CVM_SYS_COUNT; ++i)     /* the calls are in calls.c */
        assert(used[i] || i == CVM_SYS_CALL_CONTRACT || i == CVM_SYS_DEPLOY ||
               i == CVM_SYS_LIBRARY_CALL || i == CVM_SYS_META_TX_V0);
    assert(refused > 60);
    close_world(&w);
}

/* One entry point that makes one syscall and returns nothing. */
static void single(const char *name, const Cell *cells, size_t n, size_t answers)
{
    size_t i;
    memset(&script,0,sizeof script);
    entry(&script,CVM_EXTERNAL,num(1));
    ask(&script,name);
    for (i = 0; i < n; ++i) put_cell(cells+i,0);
    from = answer(&script,n+2,answers);
    leave(&script,0,ARGS,0,0);
    wholes = 0;
}

static void replace(World *w)
{
    cvm_class_destroy(w->classes[0]);
    w->classes[0] = NULL;
    place(w,0,&script);
}

/* The answer is a caught failure with this one word. */
static size_t failed_segment;
static char said[32];
static int hear(void *world, const CvmWitness *s)
{
    CvmValue x;
    Felt f;
    int i;
    assert(!see(world,s));
    if (seen[0].kind != CVM_FELT || !same(&seen[1].as.f,num(1))) return CVM_HOST_OK;
    failed_segment = (size_t)seen[2].as.p.seg;
    x = cell_at(s,failed_segment,seen[3].as.p.off-1);
    f = x.as.f;
    for (i = 0; i < 31; ++i)
        said[i] = (char)(f.limb[(30-i)/8] >> (30-i)%8*8);
    for (i = 0; !said[i]; ++i) ;
    memmove(said,said+i,32-(size_t)i);
    return CVM_HOST_OK;
}

/* Rules that are about more than one cell. */
static void rules(void)
{
    static const Cell half_block[] = {FROM(0), FROM(16)};
    static const Cell two_blocks[] = {FROM(0), FROM(34)};
    static const Cell number[] = {NUMBER(990)}, later[] = {NUMBER(991)};
    static const Cell address[] = {KEY(1)};
    static const Cell past_block[] = {FROM(SHA_STATE), FROM(ARGUMENTS-15)};
    static const Cell wide_word[] = {FROM(WIDE_STATE), FROM(SHA_BLOCK)};
    static const Cell backwards[] = {{'f',9,""}, FROM(68), FROM(65)};
    static const Cell unequal[] = {{'f',9,""}, FELT(1), FELT(2)};
    static const Cell felts[] = {{'f',9,""}, FELT(5), FELT(5)};
    static const Cell keys51[] = {FROM(0), FROM(51), FROM(0), FROM(0)};
    static const Cell keys50[] = {FROM(0), FROM(50), FROM(0), FROM(0)};
    World w;
    CvmBlockInfo block;
    CvmPrice prices[CVM_SYS_COUNT];
    CvmRules mine;
    int i;
    open_world(&w,NULL);
    memset(&block,0,sizeof block);
    block.number = 1000;
    w.call.block = &block;
    w.call.args = arguments;
    w.call.count = ARGUMENTS;
    w.call.flags = CVM_COUNT_HOLES;
    w.look = hear;

    single("Keccak",half_block,2,2);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING) && !strcmp(said,"Invalid input length"));
    assert(w.r.gas_used == ENTRY);
    single("Keccak",two_blocks,2,2);
    replace(&w);
    assert(run(&w,0,num(1)) == CVM_RETURNED && w.r.gas_used == ENTRY+2*165137);
    assert(w.r.total.syscalls[CVM_SYS_KECCAK].items == 2);

    /* The newest readable block is ten back. */
    single("GetBlockHash",later,1,2);
    replace(&w);
    assert(run(&w,0,num(1)) == CVM_RETURNED && !strcmp(said,"Block number out of range"));
    assert(!w.asked[3] && w.r.gas_used == ENTRY+810);
    w.call.flags |= CVM_VALIDATE;
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_VALIDATE));
    single("GetBlockHash",number,1,1);
    replace(&w);
    assert(run(&w,0,num(1)) == CVM_RETURNED && w.asked[3] == 1);
    assert(w.r.access_count == 1 && w.r.accesses[0].kind == CVM_ACCESS_BLOCK_HASH &&
           same(&w.r.accesses[0].key,num(990)) && same(&w.r.accesses[0].value,num(5990)) &&
           !w.r.accesses[0].apply);
    single("GetClassHashAt",address,1,1);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_VALIDATE));
    w.call.flags = CVM_COUNT_HOLES;

    single("Sha256ProcessBlock",past_block,2,1);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
    /* 0x61626380 fits 32 bits, the padded word of SHA-512 does not. */
    single("Sha512ProcessBlock",wide_word,2,1);
    replace(&w);
    assert(run(&w,0,num(1)) == CVM_RETURNED);

    single("SendMessageToL1",backwards,3,0);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
    single("SendMessageToL1",unequal,3,0);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
    single("SendMessageToL1",felts,3,0);
    replace(&w);
    assert(run(&w,0,num(1)) == CVM_RETURNED && w.r.message_count == 1 && !w.r.messages->count);

    single("EmitEvent",keys51,4,0);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_EVENT));
    single("EmitEvent",keys50,4,0);
    replace(&w);
    assert(run(&w,0,num(1)) == CVM_RETURNED && w.r.events->key_count == 50);
    mine = starknet_0_14_4;
    mine.max_events = 0;
    w.call.rules = &mine;
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_EVENT));
    /* A protocol version without the syscall, by price or by table. */
    mine = starknet_0_14_4;
    mine.syscalls = prices;
    memcpy(prices,starknet_syscalls,sizeof prices);
    prices[CVM_SYS_EMIT_EVENT].base = 0;
    run(&w,0,num(1));
    assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_SYSCALL));
    assert(same(&w.r.failure.syscall,text("EmitEvent")));
    prices[CVM_SYS_EMIT_EVENT].base = 12345;
    assert(run(&w,0,num(1)) == CVM_RETURNED && w.r.gas_used == ENTRY+2345);
    mine.syscall_count = CVM_SYS_EMIT_EVENT;
    run(&w,0,num(1));
    assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_SYSCALL));
    w.call.rules = &starknet_0_14_4;
    single("MadeUp",felts,0,0);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_SYSCALL) && same(&w.r.failure.syscall,text("MadeUp")));

    /* Coordinates at or above the field prime, and a point of the other curve. */
    for (i = 0; i < 2; ++i) {
        memset(&script,0,sizeof script);
        entry(&script,CVM_EXTERNAL,num(1));
        ask(&script,i ? "Secp256r1New" : "Secp256k1New");
        put(&script,hex(i ? "0xffffffffffffffffffffffff" : "0xfffffffffffffffffffffffefffffc2f"));
        put(&script,hex(i ? "0xffffffff000000010000000000000000" :
                        "0xffffffffffffffffffffffffffffffff"));
        word(&script,0); word(&script,0);
        from = answer(&script,6,2);
        leave(&script,0,ARGS,0,0);
        replace(&w);
        assert(run(&w,0,num(1)) == CVM_RETURNED && !strcmp(said,"Invalid argument") && !w.asked[6]);
    }
    memset(&script,0,sizeof script);
    entry(&script,CVM_EXTERNAL,num(1));
    ask(&script,"Secp256k1New");
    word(&script,7); word(&script,0); word(&script,8); word(&script,0);
    from = answer(&script,6,2);
    ask(&script,"Secp256r1GetXy");
    copy(&script,from+3);
    answer(&script,3,4);
    leave(&script,0,ARGS,0,0);
    replace(&w);
    run(&w,0,num(1));
    assert(is(&w,CVM_ENDED,CVM_WHY_ARGUMENT));
    close_world(&w);
}

/* One block of "abc" for both hashes. */
static int hashed;
static int see_hash(void *world, const CvmWitness *s)
{
    CvmValue x;
    size_t i;
    assert(!see(world,s));
    for (i = 0; i < 8; ++i) {
        x = cell_at(s,(size_t)seen[2].as.p.seg,seen[2].as.p.off+i);
        assert(x.kind == CVM_FELT && same(&x.as.f,num(digest[hashed][i])));
    }
    return CVM_HOST_OK;
}

static void hashes(void)
{
    static const Cell cells[2][2] = {
        {FROM(SHA_STATE), FROM(SHA_BLOCK)}, {FROM(WIDE_STATE), FROM(WIDE_BLOCK)}};
    World w;
    open_world(&w,NULL);
    w.call.args = arguments;
    w.call.count = ARGUMENTS;
    w.look = see_hash;
    for (hashed = 0; hashed < 2; ++hashed) {
        single(hashed ? "Sha512ProcessBlock" : "Sha256ProcessBlock",cells[hashed],2,1);
        replace(&w);
        assert(run(&w,0,num(1)) == CVM_RETURNED);
    }
    close_world(&w);
}

/* What contracts read about block, transaction and call. */
static CvmTxInfo tx;
static CvmBlockInfo now;
static CvmWord shown[3];        /* expected number, time and sequencer */
static size_t info_calls;
static const CvmTxInfo *expect;

static void check_span(const CvmWitness *s, size_t seg, size_t at, const Felt *data, size_t n)
{
    CvmValue a, b, x;
    size_t i;
    a = cell_at(s,seg,at);
    b = cell_at(s,seg,at+1);
    if (!data) {
        assert(a.kind == CVM_FELT && b.kind == CVM_FELT &&
               same(&a.as.f,num(0)) && same(&b.as.f,num(0)));
        return;
    }
    assert(a.kind == CVM_PTR && b.kind == CVM_PTR && a.as.p.seg == b.as.p.seg &&
           b.as.p.off == a.as.p.off+n);
    for (i = 0; i < n; ++i) {
        x = cell_at(s,(size_t)a.as.p.seg,a.as.p.off+i);
        assert(x.kind == CVM_FELT && same(&x.as.f,data[i]));
    }
}

static int see_info(void *world, const CvmWitness *s)
{
    World *w = world;
    const CvmCall *c;
    CvmValue x, info, t;
    Felt fields[19];
    size_t i;
    if (!same(&cvm_call_at(w->worker,s->call)->selector,num(1)) &&
        !same(&cvm_call_at(w->worker,s->call)->selector,
              hex("0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad")))
        return CVM_HOST_OK;
    ++info_calls;
    c = cvm_call_at(w->worker,s->call);
    info = cell_at(s,3,4);
    assert(info.kind == CVM_PTR);
    x = cell_at(s,(size_t)info.as.p.seg,info.as.p.off);
    for (i = 0; i < 3; ++i)
        assert(holds(s,(size_t)x.as.p.seg,x.as.p.off+i,num(shown[i])));
    t = cell_at(s,(size_t)info.as.p.seg,info.as.p.off+1);
    assert(t.kind == CVM_PTR);
    memset(fields,0,sizeof fields);
    fields[0] = expect->version;
    fields[1] = expect->account;
    fields[2] = expect->max_fee;
    fields[5] = expect->hash;
    fields[6] = expect->chain_id;
    fields[7] = expect->nonce;
    fields[10] = expect->tip;
    fields[13] = expect->nonce_da_mode;
    fields[14] = expect->fee_da_mode;
    for (i = 0; i < 19; ++i) {
        if (i == 3 || i == 4 || i == 8 || i == 9 || i == 11 || i == 12 || i > 14) continue;
        x = cell_at(s,(size_t)t.as.p.seg,t.as.p.off+i);
        assert(x.kind == CVM_FELT && same(&x.as.f,fields[i]));
    }
    check_span(s,(size_t)t.as.p.seg,t.as.p.off+3,expect->signature,expect->signature_count);
    check_span(s,(size_t)t.as.p.seg,t.as.p.off+8,(const Felt *)expect->bounds,3*expect->bound_count);
    check_span(s,(size_t)t.as.p.seg,t.as.p.off+11,expect->paymaster,expect->paymaster_count);
    check_span(s,(size_t)t.as.p.seg,t.as.p.off+15,expect->deployment,expect->deployment_count);
    check_span(s,(size_t)t.as.p.seg,t.as.p.off+17,expect->proof_facts,expect->proof_fact_count);
    assert(holds(s,(size_t)info.as.p.seg,info.as.p.off+2,c->caller));
    assert(holds(s,(size_t)info.as.p.seg,info.as.p.off+3,c->contract));
    assert(holds(s,(size_t)info.as.p.seg,info.as.p.off+4,c->selector));
    return CVM_HOST_OK;
}

static void information(void)
{
    static Script s;
    const char *execute = "0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad";
    static CvmBound bounds[2];
    static CvmTxInfo zeros, pretended, special;
    World w;
    size_t i, r;
    open_world(&w,NULL);
    w.look = see_info;
    memset(&s,0,sizeof s);
    entry(&s,CVM_EXTERNAL,num(1));
    ask(&s,"GetExecutionInfo");
    answer(&s,2,1);
    /* Asked again, answered with the same struct. */
    ask(&s,"GetExecutionInfo");
    r = answer(&s,2,1);
    leave(&s,0,ARGS,0,0);
    entry(&s,CVM_EXTERNAL,hex(execute));
    ask(&s,"GetExecutionInfo");
    answer(&s,2,1);
    leave(&s,0,ARGS,0,0);
    for (i = 0; i < 2; ++i) {           /* 2: a meta transaction, 3: not __execute__ */
        entry(&s,CVM_EXTERNAL,num(2+i));
        ask(&s,"MetaTxV0");
        word(&s,1); put(&s,i ? num(1) : hex(execute)); args(&s,0,5); args(&s,3,5);
        r = answer(&s,8,2);
        leave(&s,0,SPAN,r+2,0);
        entry(&s,CVM_EXTERNAL,num(4+i));    /* CallContract of __execute__, or of 1 */
        ask(&s,"CallContract");
        word(&s,2-i); put(&s,i ? num(1) : hex(execute)); args(&s,0,0);
        r = answer(&s,6,2);
        leave(&s,0,SPAN,r+2,0);
    }
    place(&w,0,&s);
    place(&w,1,&s);
    expect = &zeros;
    assert(run(&w,0,num(1)) == CVM_RETURNED && w.r.gas_used == ENTRY+2*1240 && info_calls == 1);
    now.number = shown[0] = 1234;
    now.timestamp = shown[1] = 1700003599;
    now.sequencer = num(shown[2] = 88);
    w.call.block = &now;
    tx.version = num(3);
    tx.account = num(31);
    tx.max_fee = num(32);
    tx.signature = w.pool+2;
    tx.signature_count = 3;
    tx.hash = num(33);
    tx.chain_id = text("SN_TEST");
    tx.nonce = num(34);
    for (i = 0; i < 2; ++i) {
        bounds[i].resource = num(40+i);
        bounds[i].max_amount = num(50+i);
        bounds[i].max_price = num(60+i);
    }
    tx.bounds = bounds;
    tx.bound_count = 2;
    tx.tip = num(35);
    tx.paymaster = w.pool;              /* there, but empty */
    tx.nonce_da_mode = num(36);
    tx.fee_da_mode = num(37);
    tx.proof_facts = w.pool+7;
    tx.proof_fact_count = 1;
    w.call.tx = expect = &tx;
    assert(run(&w,0,num(1)) == CVM_RETURNED && info_calls == 2);
    /* One class may be shown another transaction, also when it is called. */
    special = tx;
    special.version = num(1);
    w.tx[1] = expect = &special;
    assert(run(&w,1,num(1)) == CVM_RETURNED && info_calls == 3);
    expect = &tx;
    assert(run(&w,1,num(5)) == CVM_RETURNED && info_calls == 4);
    /* While validating, block and time are rounded down and the sequencer is
     * hidden. */
    w.call.flags = CVM_VALIDATE;
    shown[0] = 1200;
    shown[1] = 1700002800;
    shown[2] = 0;
    assert(run(&w,0,num(1)) == CVM_RETURNED && info_calls == 5);
    run(&w,1,num(5));
    assert(is(&w,CVM_ENDED,CVM_WHY_VALIDATE));
    run(&w,0,num(2));
    assert(is(&w,CVM_ENDED,CVM_WHY_VALIDATE));
    w.call.flags = 0;
    shown[0] = 1234;
    shown[1] = 1700003599;
    shown[2] = 88;
    /* The meta transaction: version 0, the caller zero, its own signature and
     * the hash that the host computes. */
    pretended.account = num(1);
    pretended.signature = w.pool+3;
    pretended.signature_count = 2;
    pretended.hash = num(7005);
    pretended.chain_id = tx.chain_id;
    expect = &pretended;
    assert(run(&w,0,num(2)) == CVM_RETURNED && info_calls == 6 && w.asked[5] == 1);
    assert(w.r.gas_used == ENTRY+158550+5*4850+ENTRY+1240);
    assert(same(&cvm_call_at(w.worker,1)->caller,num(0)));
    assert(w.r.total.syscalls[CVM_SYS_META_TX_V0].items == 5);
    assert(run(&w,0,num(3)) == CVM_RETURNED && same(w.r.result,text("Invalid argument")));
    assert(w.r.gas_used == ENTRY+158550+5*4850 && w.r.calls == 1);
    assert(run(&w,0,num(4)) == CVM_RETURNED && same(w.r.result,text("Invalid argument")));
    assert(w.r.result_count == 1 && w.r.gas_used == ENTRY+81360);
    close_world(&w);
}

/* Builtins, their counts, holes, and the counts of nested calls. */
static void counts(void)
{
    static const CvmBuiltin order[] = {CVM_PEDERSEN, CVM_RANGE128, CVM_BITWISE, CVM_POSEIDON};
    /* cells written, cells handed back, whole instances */
    static const struct { int cells, back, count; } use[] = {{4,6,2},{5,5,5},{2,5,1},{3,6,1}};
    CvmLimits checked;
    World w;
    CvmEntry *e;
    const CvmCall *a, *b;
    CvmWord holes, plain;
    size_t i, r;
    int j, k, round;
    memset(&checked,0,sizeof checked);
    checked.flags = CVM_WORKER_CHECKED;
    memset(&script,0,sizeof script);
    for (round = 0; round < 2; ++round) {
        entry(&script,CVM_EXTERNAL,num(1+(CvmWord)round));
        e = script.entries+round;
        if (round) {
            e->count = 4;
            memcpy(e->builtins,order,sizeof order);
        }
        /* Three stack cells that nobody uses. */
        op(&script,0x040780017fff7fffUL);
        op(&script,3);
        for (i = 0; i < e->count; ++i)
            for (j = k = 0; k < use[i].cells; ++j) {
                /* Inputs only: the engine computes the outputs. */
                if ((i == 0 && j%3 == 2) || (i == 2 && j > 1) || (i == 3 && j > 2)) continue;
                push(&script,num(10+(CvmWord)j));
                op(&script,(0x400280007ff97fffUL-((CvmWord)(e->count-1-i) << 16))+((CvmWord)j << 32));
                ++k;
            }
        if (!round) {
            ask(&script,"CallContract");
            word(&script,1); word(&script,2); args(&script,0,2);
            r = answer(&script,6,2);
            leave(&script,0,SPAN,r+2,0);
        } else {
            for (i = 0; i < 4; ++i) hand(&script,(CvmWord)use[i].back);
            leave(&script,0,ARGS,0,2);
        }
    }
    for (round = 0; round < 3; ++round) {
        open_world(&w,round == 2 ? &checked : NULL);
        w.look = see;
        w.call.flags = round ? CVM_COUNT_HOLES : 0;
        place(&w,0,&script);
        from = 0;
        wholes = 0;
        run(&w,0,num(2));
        assert(is(&w,CVM_RETURNED,CVM_WHY_NOTHING));
        a = cvm_call_at(w.worker,0);
        for (i = 0; i < 4; ++i)
            assert(a->own.builtins[order[i]] == (CvmWord)use[i].count);
        assert(!a->own.builtins[CVM_EC_OP] && !w.r.by_steps.steps);
        plain = a->own.steps;
        holes = a->own.holes;
        assert(round ? holes >= 3 : !holes);
        close_world(&w);
        open_world(&w,round == 2 ? &checked : NULL);
        w.call.flags = round ? CVM_COUNT_HOLES : 0;
        place(&w,0,&script);
        assert(run(&w,0,num(1)) == CVM_RETURNED && w.r.calls == 2);
        a = cvm_call_at(w.worker,0);
        b = cvm_call_at(w.worker,1);
        assert(b->own.steps == plain && b->own.holes == holes);
        assert(w.r.total.steps == a->own.steps+plain && w.r.total.holes == a->own.holes+holes);
        assert(w.r.total.builtins[CVM_PEDERSEN] == 2 && !a->own.builtins[CVM_PEDERSEN]);
        /* Steps-metered: holes always, and the sums are the same. */
        w.metering[0] = CVM_BY_STEPS;
        w.call.flags = 0;
        assert(run(&w,0,num(1)) == CVM_RETURNED);
        a = cvm_call_at(w.worker,0);
        assert(a->own.holes && w.r.by_steps.holes == w.r.total.holes &&
               w.r.by_steps.steps == w.r.total.steps &&
               w.r.by_steps.builtins[CVM_PEDERSEN] == 2 &&
               w.r.by_steps.syscalls[CVM_SYS_CALL_CONTRACT].count == 1);
        close_world(&w);
    }
}

/* Two points from the seed 01 02 .. 20, worked out in Python: BLAKE2s over the
 * 32-bit words of the four small felts and the smaller square root. */
static int see_points(void *world, const CvmWitness *s)
{
    if (s->error) return CVM_HOST_OK;
    assert(!see(world,s));
    assert(holds(s,1,6,hex("0x1065c6ff67d644f2e49588c1286dec9f445059b26cda01c99c78e451194cdf2")));
    assert(holds(s,1,7,hex("0x3fb551a1d9cd1ba15d3ca059a355469b18b941519c159d794d7e85c95f63721")));
    assert(holds(s,1,8,hex("0x60a7d73aa77dc0e84c94a25f80797977976d3d1e69c5c6fda061485efb69ab4")));
    assert(holds(s,1,9,hex("0x2ebe0a464297cd6e8a0e4aa86a3dfa6db9533e80cc69f99c433fe183fb413dc")));
    return CVM_HOST_OK;
}

static void random_points(void)
{
    World w;
    CvmHint *h;
    int i;
    open_world(&w,NULL);
    w.look = see_points;
    w.call.flags = CVM_COUNT_HOLES;
    memset(&script,0,sizeof script);
    entry(&script,CVM_EXTERNAL,num(1));
    for (i = 0; i < 2; ++i) {
        h = script.hints+script.hint_count++;
        h->pc = script.n;
        h->kind = CVM_POINT;
        h->out[1].offset = 1;
        op(&script,0x040780017fff7fffUL);       /* ap += 2 */
        op(&script,2);
    }
    leave(&script,0,ARGS,0,0);
    place(&w,0,&script);
    run(&w,0,num(1));
    assert(is(&w,CVM_UNSUPPORTED,CVM_WHY_SEED));
    for (i = 0; i < 32; ++i) w.call.seed[i] = (unsigned char)(i+1);
    /* The same seed gives the same points each time. */
    assert(run(&w,0,num(1)) == CVM_RETURNED && run(&w,0,num(1)) == CVM_RETURNED);
    close_world(&w);
}

int main(void)
{
    fill_arguments();
    every_syscall();
    rules();
    hashes();
    information();
    counts();
    random_points();
    printf("25 syscalls, malformed packets, hashes, execution info, %lu receipts replayed\n",
           (CvmWord)replayed);
    return 0;
}
