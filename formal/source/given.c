/* What the caller gives, for every value of it: prices and their absence, the
 * form of a transaction, and the cells of GetExecutionInfo. Each function below
 * is one proof about src/rules.c, src/info.c and src/call.c as they are. The
 * layout here is written down from Cairo's core::starknet::info. */
#include <assert.h>
#include <stdlib.h>
#define cvm_run_hinted failing_run      /* the one below, not that of cpu.c */
#include "../../src/call.c"
#include "info.h"

extern unsigned long nondet_word(void);
extern int nondet_int(void);
extern _Bool nondet_bool(void);
extern CvmRules nondet_rules(void);
extern CvmPrice nondet_price(void);
extern CvmTxInfo nondet_tx(void);
extern CvmBlockInfo nondet_block(void);
extern CvmCall nondet_call(void);
extern Felt nondet_felt(void);
extern CvmBound nondet_bound(void);
extern CvmValue nondet_value(void);

static int is_word(const CvmValue *x, CvmWord n)
{
    return x->kind == CVM_FELT && x->as.f.limb[0] == n && !x->as.f.limb[1] &&
        !x->as.f.limb[2] && !x->as.f.limb[3];
}

static int is_felt(const CvmValue *x, const Felt *f)
{
    return x->kind == CVM_FELT && x->as.f.limb[0] == f->limb[0] &&
        x->as.f.limb[1] == f->limb[1] && x->as.f.limb[2] == f->limb[2] &&
        x->as.f.limb[3] == f->limb[3];
}

static int is_zero(const Felt *f)
{
    return !(f->limb[0] | f->limb[1] | f->limb[2] | f->limb[3]);
}

static int is_price(const CvmValue *x, CvmWord price)
{
    return price == CVM_NO_PRICE ? x->kind == CVM_EMPTY : is_word(x,price == CVM_FREE ? 0 : price);
}

static int same(const Felt *a, const Felt *b)
{
    return a->limb[0] == b->limb[0] && a->limb[1] == b->limb[1] &&
        a->limb[2] == b->limb[2] && a->limb[3] == b->limb[3];
}

/* syscall.c finds these four by the letters of its packet table. */
int cvm_syscall_items(size_t sys)
{
    return sys == CVM_SYS_DEPLOY || sys == CVM_SYS_META_TX_V0 ||
        sys == CVM_SYS_SEND_MESSAGE_TO_L1 || sys == CVM_SYS_KECCAK;
}

/* Rules that are accepted have no zero, and each cell of the price segment holds
 * the price that the caller gave by name, zero if it is free, or nothing if there
 * is none. */
void prices(void)
{
    static CvmValue cells[CVM_PRICES];
    static CvmPrice table[CVM_SYS_COUNT];
    CvmRules r;
    size_t i, sys;
    r = nondet_rules();
    r.syscalls = table;
    for (i = 0; i < CVM_SYS_COUNT; ++i) table[i] = nondet_price();
    if (cvm_rules_fault(&r,&sys)) return;
    assert(r.syscall_count == CVM_SYS_COUNT && r.syscall_prepaid && r.entry &&
           r.steps_call_gas && r.max_depth && r.max_depth <= CVM_DEPTHS);
    assert(r.max_event_keys && r.max_event_data && r.max_events && r.block_hash_lag &&
           r.validate_block_unit && r.validate_time_unit);
    assert((r.call_execute == CVM_ALLOWED || r.call_execute == CVM_FORBIDDEN) &&
           (r.validate_deploy == CVM_ALLOWED || r.validate_deploy == CVM_FORBIDDEN) &&
           (r.any_l1_address == CVM_ALLOWED || r.any_l1_address == CVM_FORBIDDEN));
    i = nondet_word();
    __CPROVER_assume(i < CVM_SYS_COUNT);
    assert(table[i].base >= r.syscall_prepaid && !table[i].item == !cvm_syscall_items(i));
    cvm_prices_write(cells,&r);
    assert(r.builtins.pedersen && r.builtins.bitwise && r.builtins.ec_op &&
           r.builtins.poseidon && r.builtins.add_mod && r.builtins.mul_mod && r.builtins.blake);
    assert(is_price(cells,r.builtins.pedersen) && is_price(cells+1,r.builtins.bitwise));
    assert(is_price(cells+2,r.builtins.ec_op) && is_price(cells+3,r.builtins.poseidon));
    assert(is_price(cells+4,r.builtins.add_mod) && is_price(cells+5,r.builtins.mul_mod));
    assert(is_price(cells+6,r.builtins.blake) && CVM_PRICES == 7);
}

/* The machine has failed, with any error, before the instruction at pc. */
CvmError cvm_run_hinted(Cvm *vm, const CvmHints *hints, CvmHost *host, size_t steps,
                        const CvmAddr *stop, CvmRegs *trace, size_t *done, int fast)
{
    CvmError err;
    (void)vm; (void)hints; (void)host; (void)steps; (void)stop; (void)trace; (void)fast;
    *done = 0;
    err = (CvmError)nondet_int();
    __CPROVER_assume(err > CVM_OK && err <= CVM_IDENTITY);
    return err;
}

static int into_prices(const Cvm *v, CvmAddr a)
{
    CvmValue x;
    x = cvm_read(v,a);
    return x.kind == CVM_PTR && x.as.p.seg == 2;
}

/* A program of one instruction, two stack cells, the prices and one syscall
 * cell. Whatever the instruction is: if an operand, the program counter or a
 * Blake pointer is at a price that is not there, no error ends the call. */
void verdict(void)
{
    static CvmWorker w;
    static CvmEngine e;
    static CvmRequest q;
    static CvmRules r;
    static CvmCall call;
    static Machine m;
    static CvmClass image;             /* CASM, so the prices apply */
    static Cvm v;
    static CvmProgram p;
    static CvmHints h;
    static CvmHint hint;
    static Frame f;
    static Segment s[4];
    static CvmValue word, tail, stack[2], cells[CVM_PRICES], packet;
    static size_t bounds[2];
    static unsigned short compact[2];
    static unsigned char whole[4];
    static long full;
    CvmValue at_pc;
    CvmAddr at[3], stop;
    CvmInsn d;
    size_t i;
    int missing;
    CvmError diagnose;
    r.builtins = nondet_rules().builtins;
    for (i = 0; i < 7; ++i) __CPROVER_assume(((const CvmWord *)&r.builtins)[i]);
    q.rules = &r;
    w.engine = &e;
    w.request = &q;
    w.calls = &call;
    w.limits.steps = 10;
    call.metering = CVM_BY_GAS;
    word.kind = CVM_FELT;
    word.as.f.limb[0] = nondet_word();
    word.as.f.limb[1] = nondet_word();
    tail.kind = CVM_PTR;
    tail.as.p.seg = 2;
    p.count = 1;
    p.image = &word;
    h.program = &p;
    if (nondet_bool()) h.wide = bounds;
    else h.compact = compact;
    h.hints = &hint;
    v.program = &p;
    v.segments = s;
    v.count = 4;
    full = nondet_int();                /* a segment, or what else can be full */
    __CPROVER_assume(full >= CVM_FULL_NOTHING && full < 4);
    v.full = &full;
    s[0].data = &tail; s[0].cap = s[0].used = 2;
    s[1].data = stack; s[1].cap = s[1].used = 2;
    s[2].data = cells; s[2].cap = s[2].used = CVM_PRICES;
    s[3].data = &packet; s[3].cap = 1;
    for (i = 0; i < 2; ++i) {
        stack[i] = nondet_value();
        __CPROVER_assume(stack[i].kind == CVM_EMPTY || stack[i].kind == CVM_FELT ||
                         stack[i].kind == CVM_PTR);
        if (stack[i].kind == CVM_PTR)
            __CPROVER_assume(stack[i].as.p.seg >= 0 && stack[i].as.p.seg < 4);
    }
    cvm_prices_write(cells,&r);
    v.r.pc.seg = nondet_bool() ? 0 : 2;
    v.r.pc.off = nondet_word();
    v.r.ap = nondet_word();
    v.r.fp = nondet_word();
    f.w = &w;
    f.vm = &v;
    m.touch.whole = whole;
    f.machine = &m;
    f.image = &image;
    f.system.seg = 3;
    f.sys = -1;
    missing = v.r.pc.seg == 2 && (v.r.pc.off >= 7 || cells[v.r.pc.off].kind == CVM_EMPTY);
    at_pc = cvm_read(&v,v.r.pc);
    if (at_pc.kind == CVM_FELT && cvm_decode(&d,at_pc.as.f.limb[0],at_pc.as.f.limb[1]) &&
        !cvm_operands_at(&v,&v.r,&d,at))
        for (i = 0; i < 3; ++i)
            if ((at[i].seg == 2 && (at[i].off >= 7 || cells[at[i].off].kind == CVM_EMPTY)) ||
                (i < 2 && (d.ext == 1 || d.ext == 2) && into_prices(&v,at[i]))) missing = 1;
    stop.seg = 3;
    stop.off = 0;
    if (!execute(&f,&h,stop,0,&diagnose)) return;
    assert(w.status == CVM_ENDED || w.status == CVM_UNSUPPORTED);
    assert(!missing || (w.status == CVM_UNSUPPORTED && w.failure.reason == CVM_WHY_PRICE));
#ifdef HINT_COVER
    __CPROVER_cover(missing && at_pc.kind == CVM_FELT);
    __CPROVER_cover(!missing && w.status == CVM_ENDED);
#endif
}

/* The bounded layout is for version 3 and Blockifier's default view. Check
 * the latter independently of info.c. Only version 3 can change under a
 * class's visibility flags, and only its version and number of bounds. */
void forms(void)
{
    static const Felt l2 = {{1,0,0,0}};
    static Felt lists[4][2];
    static CvmBound bounds[3];
    CvmTxInfo t, seen;
    CvmWord flags;
    size_t i, j;
    int three, bounded;
    for (i = 0; i < 4; ++i) for (j = 0; j < 2; ++j) lists[i][j] = nondet_felt();
    for (i = 0; i < 3; ++i) bounds[i] = nondet_bound();
    t = nondet_tx();
    __CPROVER_assume(t.signature_count <= 2 && t.bound_count <= 3 && t.paymaster_count <= 2 &&
                     t.deployment_count <= 2 && t.proof_fact_count <= 2);
    t.signature = nondet_bool() ? lists[0] : NULL;
    t.paymaster = nondet_bool() ? lists[1] : NULL;
    t.deployment = nondet_bool() ? lists[2] : NULL;
    t.proof_facts = nondet_bool() ? lists[3] : NULL;
    t.bounds = nondet_bool() ? bounds : NULL;
    if (cvm_tx_fault(&t)) return;
    three = t.version.limb[0] == 3;
    bounded = t.bounds != NULL;
    assert(t.version.limb[0] <= 3 && !t.version.limb[1] && t.version.limb[2] <= 1 &&
           !t.version.limb[3]);
    assert(!three || bounded);
    assert(!bounded || t.bound_count >= 2);
    assert(!bounded || three ||
           (is_zero(&t.version) && is_zero(&t.account) && is_zero(&t.hash) &&
            is_zero(&t.nonce) && is_zero(&t.tip) && t.bound_count == 3 &&
            !t.signature_count && !t.paymaster_count && !t.deployment_count &&
            !t.proof_fact_count && same(&t.nonce_da_mode,&l2) && same(&t.fee_da_mode,&l2)));
    assert(!is_zero(&t.chain_id));
    assert(!bounded || is_zero(&t.max_fee));
    assert(bounded || (!t.bound_count && !t.paymaster_count && !t.deployment_count &&
                       !t.proof_fact_count && is_zero(&t.tip) && is_zero(&t.nonce_da_mode) &&
                       is_zero(&t.fee_da_mode)));
    assert(t.signature || !t.signature_count);
#ifdef HINT_COVER
    __CPROVER_cover(!bounded);
    __CPROVER_cover(bounded && !three);
    __CPROVER_cover(three);
#endif
    flags = nondet_word();
    seen = cvm_tx_shown(&t,flags);
    assert(seen.version.limb[0] == (three && flags & CVM_SHOW_VERSION_1 ? 1 : t.version.limb[0]));
    assert(seen.bound_count == (three && flags & CVM_SHOW_TWO_BOUNDS ? 2 : t.bound_count));
    seen.version.limb[0] = t.version.limb[0];
#define FELT(x) && same(&seen.x,&t.x)
#define LIST(x,n) && seen.x == t.x && seen.n == t.n
#define BOUNDS(x,n) && seen.x == t.x
    assert(1 TX_CELLS(FELT,LIST,BOUNDS,FELT,LIST));
#undef FELT
#undef LIST
#undef BOUNDS
}

/* Two pointers around n felts that are there, inside the segment. */
static int is_span(const CvmValue *cells, size_t size, const CvmValue *x, const Felt *data,
                   size_t n)
{
    size_t a;
    if (x[0].kind != CVM_PTR || x[1].kind != CVM_PTR || x[0].as.p.seg != 7 ||
        x[1].as.p.seg != 7) return 0;
    a = x[0].as.p.off;
    return a >= 27 && a <= size && n <= size-a && x[1].as.p.off == a+n &&
        (n < 1 || is_felt(cells+a,data)) && (n < 2 || is_felt(cells+a+1,data+1));
}

/* The writer fills exactly the cells that were planned. CBMC checks that it
 * writes nowhere else. given.py asks for each form with each combination of
 * lengths from 0 to 2: signature, bounds, paymaster, deployment, proof facts.
 * Also check the three bounds and empty lists of the default view. */
#ifndef LENGTHS
#define LENGTHS {0,0,0,0,0}
#define FRESH 0
#endif
void shown(void)
{
    static Felt lists[4][2];
    static CvmBound bounds[3];
    static const size_t lengths[5] = LENGTHS;
    static const int fresh = FRESH;
    CvmTxInfo t;
    CvmBlockInfo b;
    CvmCall c;
    CvmValue *x;
    size_t i, j, n, a;
    for (i = 0; i < 4; ++i) for (j = 0; j < 2; ++j) lists[i][j] = nondet_felt();
    for (i = 0; i < 3; ++i) bounds[i] = nondet_bound();
    t = nondet_tx();
    b = nondet_block();
    c = nondet_call();
    t.signature_count = lengths[0];
    t.bound_count = lengths[1];
    t.paymaster_count = lengths[2];
    t.deployment_count = lengths[3];
    t.proof_fact_count = lengths[4];
    t.signature = lists[0];
    t.paymaster = lists[1];
    t.deployment = lists[2];
    t.proof_facts = lists[3];
    t.bounds = fresh ? bounds : NULL;
    n = cvm_info_size(&t,1000);
    assert(n == 27+t.signature_count+3*t.bound_count+t.paymaster_count+t.deployment_count+
           t.proof_fact_count);
    x = malloc(n*sizeof *x);
    __CPROVER_assume(x != NULL);
    for (i = 0; i < 41; ++i) if (i < n) x[i].kind = CVM_EMPTY;
    cvm_info_write(x,7,&b,&t,&c);
    i = nondet_word();
    __CPROVER_assume(i < n);
    assert(x[i].kind == CVM_FELT || x[i].kind == CVM_PTR);
    assert(is_word(x,b.number) && is_word(x+1,b.timestamp) && is_felt(x+2,&b.sequencer));
    assert(is_felt(x+3,&t.version) && is_felt(x+4,&t.account) && is_felt(x+5,&t.max_fee));
    assert(is_span(x,n,x+6,lists[0],t.signature_count));
    assert(is_felt(x+8,&t.hash) && is_felt(x+9,&t.chain_id) && is_felt(x+10,&t.nonce));
    assert(is_felt(x+13,&t.tip) && is_felt(x+16,&t.nonce_da_mode) &&
           is_felt(x+17,&t.fee_da_mode));
    if (fresh) {
        assert(x[11].kind == CVM_PTR && x[12].kind == CVM_PTR && x[11].as.p.seg == 7 &&
               x[12].as.p.seg == 7 && x[11].as.p.off >= 27 &&
               x[12].as.p.off == x[11].as.p.off+3*t.bound_count && x[12].as.p.off <= n);
        a = x[11].as.p.off;
        for (i = 0; i < 3; ++i) if (i < t.bound_count)
            assert(is_felt(x+a+3*i,&bounds[i].resource) &&
                   is_felt(x+a+3*i+1,&bounds[i].max_amount) &&
                   is_felt(x+a+3*i+2,&bounds[i].max_price));
        assert(is_span(x,n,x+14,lists[1],t.paymaster_count));
        assert(is_span(x,n,x+18,lists[2],t.deployment_count));
        assert(is_span(x,n,x+20,lists[3],t.proof_fact_count));
    } else {
        assert(is_word(x+11,0) && is_word(x+12,0) && is_word(x+14,0) && is_word(x+15,0));
        assert(is_word(x+18,0) && is_word(x+19,0) && is_word(x+20,0) && is_word(x+21,0));
    }
    assert(CVM_INFO_AT == 22 && x[22].kind == CVM_PTR && x[22].as.p.seg == 7 &&
           !x[22].as.p.off && x[23].kind == CVM_PTR && x[23].as.p.seg == 7 &&
           x[23].as.p.off == 3);
    assert(is_felt(x+24,&c.caller) && is_felt(x+25,&c.contract) && is_felt(x+26,&c.selector));
}

/* However long the lists are, the size is right or refused, never wrapped. */
void sizes(void)
{
    CvmTxInfo t;
    size_t n, limit;
    t = nondet_tx();
    limit = nondet_word();
    __CPROVER_assume(limit <= 1UL << 32);
    n = cvm_info_size(&t,limit);
    assert(n <= limit);
    assert(!n || (n >= 27 && t.signature_count <= n && t.bound_count <= n &&
                  t.paymaster_count <= n && t.deployment_count <= n && t.proof_fact_count <= n));
    assert(!n || n == 27+t.signature_count+3*t.bound_count+t.paymaster_count+
           t.deployment_count+t.proof_fact_count);
}
