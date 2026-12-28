/* Whole transactions over trees of calls, on classes that the Cairo compiler wrote.
 * Play does what its arguments say. Account validates a password, makes a list of
 * calls and is the fee token too. Both are contracts of cairo-vm-c: fixtures/README.md.
 * oracle/ runs trees like these on the Rust Blockifier as well. What this file knows
 * by itself: who undoes what, who pays, and what is no verdict. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blockifier.h"
#include "execute_internal.h"
#include "read_class.h"
#include "starknet_0_14_4.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "test_calls.c:%d failed %s in %s\n", __LINE__, #x, name); \
    exit(1); \
} } while (0)

enum { SENDER = 0x2a, TOKEN = 0x43, SEQUENCER = 0x77, OLD_SENDER = 0x2b };
enum { A = 0x100, B = 0x200, OLD = 0x400, NOBODY = 0x999 };                 /* contracts */
enum { ACCOUNT = 0xacc, OLD_ACCOUNT, PLAY, OLD_PLAY, HIDDEN };              /* classes */
#define FUNDS 1000000000000000UL
/* Fees of postcheck(), with every price 1. */
enum { POST_BOUNDS = 2152335, POST_BALANCE = 1546934 };
#define PASSWORD "0x50415353574f5244"
/* Lines of a script, see play.cairo. */
enum { PANIC, READ, WRITE, EVENT, MESSAGE, CALL, LIBRARY, DEPLOY, REPLACE, CLASS_AT, KECCAK,
       SHA256, SHA512, BLOCK, WHO, META, K1, R1, DICT, LISTS, BUILTINS };

typedef struct {
    CvmEngine *engine;
    CvmClass *account, *play;
    BfState *state;
    BfBlock block;
    unsigned long fail_key, fail_class, no_image;
} World;

static const char *name = "setup";

static Felt num(unsigned long n)
{
    Felt x;
    memset(&x,0,sizeof x);
    x.limb[0] = n;
    return x;
}

static int is(const Felt *x, unsigned long n)
{
    return x->limb[0] == n && !(x->limb[1] | x->limb[2] | x->limb[3]);
}

/* Even slots of the play contracts have a value from the start. */
static int parent(void *ctx, BfSpace space, const Felt *a, const Felt *key, Felt *out)
{
    World *w = ctx;
    *out = num(0);
    if (space == BF_STORAGE) {
        if (w->fail_key && is(key,w->fail_key)) return 0;
        if (is(a,1)) *out = num(key->limb[0]+5000);
        else if (is(key,key->limb[0]) && !(key->limb[0] & 1) && a->limb[0] <= OLD &&
                 a->limb[0] >= A) *out = num(key->limb[0]+a->limb[0]);
    } else if (space == BF_CLASS_HASH) {
        switch (a->limb[0]) {
        case SENDER: case TOKEN: *out = num(ACCOUNT); break;
        case OLD_SENDER: *out = num(OLD_ACCOUNT); break;
        case A: case B: *out = num(PLAY); break;
        case OLD: *out = num(OLD_PLAY); break;
        }
    } else if (space == BF_DECLARED) *out = num(is(a,PLAY) || is(a,OLD_PLAY));
    else if (space == BF_COMPILED_HASH) *out = num(a->limb[0]+1);
    return 1;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    World *w = ctx;
    if (w->fail_class && is(hash,w->fail_class)) return 0;
    memset(out,0,sizeof *out);
    out->sierra = !is(hash,OLD_ACCOUNT) && !is(hash,OLD_PLAY);
    out->image = is(hash,ACCOUNT) || is(hash,OLD_ACCOUNT) ? w->account : w->play;
    if (w->no_image && is(hash,w->no_image)) out->image = NULL;
    return 1;
}

static CvmClass *load(const CvmEngine *engine, const char *path)
{
    const char *why;
    CvmClass *image;
    FILE *f;
    f = fopen(path,"r");
    CHECK(f);
    image = read_class(f,engine,&why);
    fclose(f);
    if (!image) fprintf(stderr,"%s: %s\n",path,why);
    CHECK(image);
    return image;
}

/* ---- A transaction --------------------------------------------------------- */

typedef struct {
    Felt data[4096];
    size_t count, start;
    BfInput in;
    Felt signature;
} Tx;

static void put(Tx *t, unsigned long n) { t->data[t->count++] = num(n); }

/* Begin a transaction that makes one call to a play contract. */
static void begin(Tx *t, const char *title, unsigned long sender, unsigned long to)
{
    static const Felt one = {{1,0,0,0}};
    name = title;
    memset(t,0,sizeof *t);
    put(t,1);
    put(t,to);
    CHECK(bf_selector(t->data+t->count++,"play"));
    put(t,0);
    put(t,0);
    t->start = t->count;
    CHECK(felt_parse(&t->signature,PASSWORD));
    t->in.tx.kind = BF_INVOKE;
    t->in.tx.version = 3;
    t->in.tx.sender = num(sender);
    t->in.tx.signature = &t->signature;
    t->in.tx.signature_len = 1;
    t->in.tx.bounds.l1 = t->in.tx.bounds.data = 1000000;
    t->in.tx.bounds.l2 = 900000000;
    t->in.tx.max_prices.l1 = t->in.tx.max_prices.l2 = t->in.tx.max_prices.data = one;
}

static void line(Tx *t, unsigned long what, size_t n, unsigned long a, unsigned long b, unsigned long c)
{
    put(t,what);
    if (n > 0) put(t,a);
    if (n > 1) put(t,b);
    if (n > 2) put(t,c);
}

/* Lines up to close() are the script of another call. */
static size_t open(Tx *t) { put(t,0); return t->count; }
static void close(Tx *t, size_t at) { t->data[at-1] = num(t->count-at); }

static void finish(Tx *t)
{
    t->data[t->start-1] = num(t->count-t->start);
    t->data[t->start-2] = num(t->count-t->start+1);
    t->in.tx.calldata = t->data;
    t->in.tx.calldata_len = t->count;
}

static Felt slot(const World *w, unsigned long contract, unsigned long key)
{
    Felt a = num(contract), k = num(key), x;
    CHECK(bf_state_get(w->state,BF_STORAGE,&a,&k,&x));
    return x;
}

static unsigned long balance(const World *w, unsigned long owner)
{
    Felt token = num(TOKEN), key, x;
    key = num(owner);
    CHECK(bf_balance_key(&key,&key) && bf_state_get(w->state,BF_STORAGE,&token,&key,&x));
    CHECK(is(&x,x.limb[0]));
    return x.limb[0];
}

static BfExecutor *fresh(World *w, const BfLimits *limits)
{
    static const unsigned long owners[] = {SENDER, OLD_SENDER};
    BfLimits usual;
    BfExecutor *e;
    Felt token = num(TOKEN), key, funds = num(FUNDS);
    size_t i;
    w->fail_key = w->fail_class = w->no_image = 0;
    bf_state_destroy(w->state);
    w->state = bf_state_create(parent,w);
    CHECK(w->state);
    for (i = 0; i < 2; ++i) {
        key = num(owners[i]);
        CHECK(bf_balance_key(&key,&key));
        CHECK(bf_state_seed(w->state,BF_STORAGE,&token,&key,&funds));
    }
    bf_limits(&usual);
    e = bf_create(BF_ABI_VERSION,w->engine,w->state,resolve,w,&w->block,limits ? limits : &usual);
    CHECK(e);
    return e;
}

/* Nonce, balances and fee of a transaction that counts: the fee and nothing else
 * has moved between sender and sequencer. */
static void paid(const World *w, const Tx *t, const BfReceipt *r, unsigned long before)
{
    Felt nonce;
    const BfCall *last;
    CHECK(is(&r->bill.fee,r->bill.fee.limb[0]) && r->bill.fee.limb[0]);
    CHECK(balance(w,t->in.tx.sender.limb[0]) == before-r->bill.fee.limb[0]);
    CHECK(balance(w,SEQUENCER) == r->bill.fee.limb[0]);
    CHECK(bf_state_get(w->state,BF_NONCE,&t->in.tx.sender,NULL,&nonce) && is(&nonce,1));
    last = r->calls+r->ncalls-1;
    CHECK(last->phase == BF_TRANSFER && !last->failed && is(&last->contract,TOKEN));
}

typedef struct { unsigned long contract, key, value; int found; } Leaf;

static int find(void *ctx, BfSpace space, const Felt *a, const Felt *key,
                const Felt *before, const Felt *after)
{
    Leaf *leaf = ctx;
    if (space == BF_STORAGE && is(a,leaf->contract) && is(key,leaf->key)) {
        CHECK(is(after,leaf->value) && !memcmp(before,after,sizeof *before));
        leaf->found = 1;
    }
    return 1;
}

static int os_reads(const World *w, unsigned long contract, unsigned long key, unsigned long value)
{
    Leaf leaf;
    leaf.contract = contract;
    leaf.key = key;
    leaf.value = value;
    leaf.found = 0;
    CHECK(bf_state_os_reads(w->state,find,&leaf));
    return leaf.found;
}

static int is_class(void *ctx, BfSpace space, const Felt *a, const Felt *key,
                    const Felt *before, const Felt *after)
{
    Leaf *leaf = ctx;
    (void)key;
    (void)before;
    if (space == BF_COMPILED_HASH && is(a,leaf->key)) {
        CHECK(is(after,leaf->key+1));
        leaf->found = 1;
    }
    return 1;
}

/* Whether the OS gets the compiled hash of a class. */
static int class_read(const World *w, unsigned long hash)
{
    Leaf leaf;
    leaf.key = hash;
    leaf.found = 0;
    CHECK(bf_state_os_reads(w->state,is_class,&leaf));
    return leaf.found;
}

/* No trace of a transaction that does not count. */
static void nothing(const World *w, const BfExecutor *e, const Tx *t)
{
    BfCounts c;
    CHECK(!bf_state_depth(w->state) && bf_state_counts(w->state,0,&c));
    CHECK(!c.modified_contracts && !c.storage_updates && !c.nonce_updates && !c.class_updates);
    CHECK(!bf_weight(e).transactions && balance(w,t->in.tx.sender.limb[0]) == FUNDS);
}

/* ---- Tests ----------------------------------------------------------------- */

static void prices(World *w)
{
    BfExecutor *e;
    const CvmRules *mine, *theirs = &starknet_0_14_4;
    size_t i;
    name = "prices";
    e = fresh(w,NULL);
    mine = &e->rules;
    CHECK(mine->syscall_count == theirs->syscall_count);
    for (i = 0; i < theirs->syscall_count; ++i)
        CHECK(mine->syscalls[i].base == theirs->syscalls[i].base &&
              mine->syscalls[i].item == theirs->syscalls[i].item);
    CHECK(!memcmp(&mine->builtins,&theirs->builtins,sizeof mine->builtins));
    CHECK(mine->syscall_prepaid == theirs->syscall_prepaid && mine->entry == theirs->entry);
    CHECK(mine->steps_call_gas == theirs->steps_call_gas && mine->max_depth == theirs->max_depth);
    CHECK(mine->max_event_keys == theirs->max_event_keys);
    CHECK(mine->max_event_data == theirs->max_event_data && mine->max_events == theirs->max_events);
    CHECK(mine->block_hash_lag == theirs->block_hash_lag);
    CHECK(mine->validate_block_unit == theirs->validate_block_unit);
    CHECK(mine->validate_time_unit == theirs->validate_time_unit);
    CHECK(mine->call_execute == theirs->call_execute);
    CHECK(mine->validate_deploy == theirs->validate_deploy);
    CHECK(mine->any_l1_address == theirs->any_l1_address);
    bf_destroy(e);
}

/* A contract catches the failure of another. What the failed one did is undone, but
 * the block limits count its visits, and the OS needs the old value of its slot. */
static void caught(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    Tx t;
    Felt x;
    size_t at, i, undone;
    e = fresh(w,NULL);
    begin(&t,"caught",SENDER,A);
    line(&t,WRITE,2,3,7,0);
    line(&t,CALL,1,B,0,0);
    at = open(&t);
    line(&t,WRITE,2,6,99,0);
    line(&t,EVENT,2,1,1,0);
    line(&t,MESSAGE,2,0xe7,2,0);
    line(&t,PANIC,1,5,0,0);
    close(&t,at);
    line(&t,EVENT,2,2,3,0);
    line(&t,MESSAGE,2,0xe8,1,0);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
    paid(w,&t,&r,FUNDS);
    x = slot(w,A,3);
    CHECK(is(&x,7));
    x = slot(w,B,6);
    CHECK(is(&x,B+6));
    CHECK(os_reads(w,B,6,B+6) && os_reads(w,A,3,0));
    /* validate, execute, A, B, transfer */
    CHECK(r.ncalls == 5 && r.calls[3].failed && !r.calls[2].failed && !r.calls[1].failed);
    CHECK(r.calls[1].parent == BF_ROOT && r.calls[2].parent == 1 && r.calls[3].parent == 2);
    CHECK(r.calls[3].count == 2 && is(r.calls[3].result,5) && r.calls[3].phase == BF_EXECUTE);
    CHECK(r.calls[3].sierra && r.calls[3].gas > r.calls[3].gas_left);
    CHECK(r.nmessages == 1 && is(&r.messages->to,0xe8) && r.messages->call == 2);
    CHECK(r.nevents == 1 && r.events->nkeys == 2 && r.events->ndata == 3 && r.events->call == 2);
    for (i = undone = 0; i < r.nvisited; ++i) undone += is(&r.visited[i].address,B);
    CHECK(undone == 1);
    CHECK(!r.usage.reverted_sierra && !r.usage.vm.steps && r.usage.sierra);
    bf_destroy(e);
}

static void bad_signature(World *w)
{
    static const char header[] = "The `validate` entry point panicked with:\nError in contract ";
    BfExecutor *e = fresh(w,NULL);
    BfReceipt r;
    Tx t;
    const BfFailure *f;
    begin(&t,"bad signature",SENDER,A);
    t.signature = num(1);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REJECTED && r.phase == BF_VALIDATE);
    f = bf_failure(e);
    CHECK(f && f->status == CVM_PANICKED && f->phase == BF_VALIDATE && !f->first_call);
    CHECK(f->text && f->length == strlen(f->text) && !strncmp(f->text,header,sizeof header-1));
    CHECK(strstr(f->text,"('WRONG SIGNATURE').\n"));
    CHECK(felt_parse(&t.signature,PASSWORD));
    CHECK(bf_execute(e,&t.in,BF_PREFLIGHT,&r) == BF_INCLUDED && !bf_failure(e));
    bf_destroy(e);
}

/* A failed execution leaves nothing but the nonce and the fee, and pays for the gas
 * it used: more than the same transaction without that work. */
static void reverted(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    Tx t;
    Felt x;
    unsigned long fees[2];
    size_t i, k;
    for (i = 0; i < 2; ++i) {
        e = fresh(w,NULL);
        begin(&t,"reverted",SENDER,A);
        line(&t,WRITE,2,4,7,0);
        line(&t,EVENT,2,1,1,0);
        if (i) line(&t,KECCAK,1,17*20,0,0);
        else line(&t,KECCAK,1,0,0,0);
        line(&t,PANIC,1,5,0,0);
        finish(&t);
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REVERTED);
        paid(w,&t,&r,FUNDS);
        x = slot(w,A,4);
        CHECK(is(&x,A+4) && os_reads(w,A,4,A+4));
        /* Only the fee transfer has visited anything that still counts. */
        CHECK(!r.nevents && !r.nmessages && r.nvisited);
        for (k = 0; k < r.nvisited; ++k) CHECK(is(&r.visited[k].address,TOKEN));
        CHECK(bf_failure(e) && bf_failure(e)->phase == BF_EXECUTE);
        CHECK(bf_failure(e)->status == CVM_PANICKED && bf_failure(e)->text);
        CHECK(strstr(bf_failure(e)->text,"Execution failed. Failure reason:"));
        CHECK(r.usage.reverted_sierra > (i ? 20*165137UL : 0));
        CHECK(r.usage.reverted_sierra == r.calls[1].gas-r.calls[1].gas_left);
        CHECK(!r.primitives.builtins[CVM_KECCAK] && !r.usage.reverted_steps);
        fees[i] = r.bill.fee.limb[0];
        bf_destroy(e);
    }
    CHECK(fees[1] > fees[0]+20*165137UL);
}

/* A rule of the protocol ends the transaction below a contract that would catch a
 * panic. The OS sees old values even for writes in the discarded subtree. */
static void ended(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    Tx t;
    size_t at;
    e = fresh(w,NULL);
    begin(&t,"ended",SENDER,A);
    line(&t,READ,1,4,0,0);
    line(&t,CALL,1,NOBODY,0,0);
    at = open(&t);
    close(&t,at);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REVERTED);
    paid(w,&t,&r,FUNDS);
    CHECK(r.ncalls == 4 && r.calls[1].failed && r.calls[2].failed && os_reads(w,A,4,A+4));
    CHECK(r.usage.reverted_sierra == r.calls[1].gas-r.calls[1].gas_left);
    CHECK(r.usage.reverted_sierra > 90000);
    CHECK(bf_failure(e) && bf_failure(e)->status == CVM_ENDED);
    CHECK(bf_failure(e)->detail.reason == CVM_WHY_NO_CONTRACT);
    CHECK(bf_failure(e)->phase == BF_EXECUTE && bf_failure(e)->first_call == 1);
    CHECK(bf_failure(e)->detail.call == 1 && is(&bf_failure(e)->detail.refused.contract,NOBODY));
    CHECK(bf_failure(e)->text && bf_failure(e)->length == strlen(bf_failure(e)->text));
    CHECK(strstr(bf_failure(e)->text,"0999 is not deployed."));
    CHECK(bf_execute(e,NULL,BF_QUERY,&r) == BF_INVALID && !bf_failure(e));
    bf_destroy(e);

    e = fresh(w,NULL);
    begin(&t,"ended after a write",SENDER,A);
    line(&t,WRITE,2,4,9,0);
    line(&t,CALL,1,NOBODY,0,0);
    at = open(&t);
    close(&t,at);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REVERTED);
    paid(w,&t,&r,FUNDS);
    CHECK(os_reads(w,A,4,A+4) && !r.nevents && !r.nmessages);
    bf_destroy(e);
    e = fresh(w,NULL);
    CHECK(bf_execute(e,&t.in,BF_REPLAY,&r) == BF_REVERTED);
    paid(w,&t,&r,FUNDS);
    CHECK(os_reads(w,A,4,A+4));
    bf_destroy(e);
    e = fresh(w,NULL);
    w->fail_key = 4;
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_LOCAL);
    nothing(w,e,&t);
    w->fail_key = 0;
    t.in.tx.query = 1;
    CHECK(bf_execute(e,&t.in,BF_QUERY,&r) == BF_REVERTED && r.bill.fee.limb[0]);
    nothing(w,e,&t);
    bf_destroy(e);

    /* A class that the host has but the state does not. */
    e = fresh(w,NULL);
    begin(&t,"undeclared class",SENDER,A);
    line(&t,LIBRARY,1,HIDDEN,0,0);
    at = open(&t);
    close(&t,at);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REVERTED && r.ncalls == 4);
    bf_destroy(e);
}

/* Faults and bounds of this node are no verdict about a transaction, however deep
 * they happen and although a contract up there catches failures. */
static void no_verdict(World *w)
{
    static const struct {
        const char *title;
        unsigned long key, class, image;
        BfStatus status;
    } faults[] = {
        {"a slot cannot be read", 8, 0, 0, BF_LOCAL},
        {"a class cannot be read", 0, OLD_PLAY, 0, BF_LOCAL},
        {"a class cannot run here", 0, 0, OLD_PLAY, BF_UNSUPPORTED}
    };
    BfExecutor *e;
    BfReceipt r;
    Tx t;
    size_t at, deep, i;
    for (i = 0; i < sizeof faults/sizeof *faults; ++i) {
        e = fresh(w,NULL);
        begin(&t,faults[i].title,SENDER,A);
        line(&t,CALL,1,B,0,0);
        at = open(&t);
        line(&t,CALL,1,OLD,0,0);
        deep = open(&t);
        line(&t,READ,1,8,0,0);
        close(&t,deep);
        close(&t,at);
        finish(&t);
        w->fail_key = faults[i].key;
        w->fail_class = faults[i].class;
        w->no_image = faults[i].image;
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == faults[i].status && r.phase == BF_EXECUTE);
        CHECK(!r.ncalls && !r.bill.fee.limb[0]);
        CHECK(bf_failure(e) && !bf_failure(e)->text && bf_failure(e)->phase == BF_EXECUTE);
        CHECK(bf_failure(e)->status == (i < 2 ? CVM_HOST_FAILED : CVM_UNSUPPORTED));
        w->fail_key = w->fail_class = w->no_image = 0;
        nothing(w,e,&t);
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
        CHECK(!bf_failure(e));
        paid(w,&t,&r,FUNDS);
        bf_destroy(e);
    }
}

/* One base for the frame plus one charge per completed permutation. */
static void keccak(World *w)
{
    static const unsigned long contracts[] = {A, OLD};
    BfExecutor *e;
    BfReceipt r;
    BfVmUsage zero;
    Tx t;
    size_t i;
    memset(&zero,0,sizeof zero);
    for (i = 0; i < 2; ++i) {
        e = fresh(w,NULL);
        begin(&t,"keccak",SENDER,contracts[i]);
        line(&t,KECCAK,1,17*3,0,0);
        line(&t,KECCAK,1,0,0,0);
        line(&t,KECCAK,1,5,0,0);        /* a bad length, which costs no round */
        line(&t,KECCAK,1,17,0,0);
        finish(&t);
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
        CHECK(r.primitives.builtins[CVM_KECCAK] == 4);
        CHECK(r.primitives.builtins[CVM_BITWISE] >= 4*6);
        CHECK(r.calls[2].sierra == !i);
        if (i) CHECK(r.usage.vm.builtins[CVM_KECCAK] == 4 && r.usage.vm.steps == r.calls[2].steps+100+4*223);
        else CHECK(!memcmp(&r.usage.vm,&zero,sizeof zero));
        bf_destroy(e);
    }
}

/* Zero rounds need no permutation. Two empty requests still incur one base
 * per frame. An invalid length does not even enter the OS usage map. */
static void keccak_empty(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    Tx t;
    size_t at, inner, i;
    unsigned long words, steps, baseline;
    baseline = 0;
    for (i = 0; i < 2; ++i) {
        e = fresh(w,NULL);
        begin(&t,i ? "empty Keccak" : "invalid Keccak",SENDER,A);
        words = i ? 0 : 5;
        line(&t,KECCAK,1,words,0,0);
        line(&t,CALL,1,OLD,0,0);
        at = open(&t);
        line(&t,KECCAK,1,words,0,0);
        line(&t,KECCAK,1,words,0,0);
        line(&t,CALL,1,B,0,0);
        inner = open(&t);
        line(&t,KECCAK,1,words,0,0);
        close(&t,inner);
        close(&t,at);
        finish(&t);
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
        CHECK(r.ncalls == 6 && r.calls[2].sierra && !r.calls[3].sierra && !r.calls[4].sierra);
        CHECK(!r.usage.vm.builtins[CVM_KECCAK] && !r.primitives.builtins[CVM_KECCAK]);
        /* OLD calls B (901 OS steps). Only OLD and B pay by steps.
         * All three frames count towards the primitives of the block. */
        steps = r.calls[3].steps+r.calls[4].steps;
        CHECK(r.usage.vm.steps == steps+901+i*2*100);
        if (!i) baseline = r.primitives.steps;
        else CHECK(r.primitives.steps == baseline+3*100);
        bf_destroy(e);
    }
}

/* Below a call that is metered by steps everything is, also a class that is new. */
static void metering(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    Tx t;
    size_t at, i;
    unsigned long steps;
    e = fresh(w,NULL);
    begin(&t,"mixed metering",SENDER,A);
    line(&t,CALL,1,OLD,0,0);
    at = open(&t);
    line(&t,CALL,1,B,0,0);
    i = open(&t);
    line(&t,WRITE,2,3,1,0);
    line(&t,LISTS,2,3,40,0);
    close(&t,i);
    close(&t,at);
    line(&t,CALL,1,B,0,0);
    at = open(&t);
    line(&t,READ,1,3,0,0);
    close(&t,at);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
    CHECK(r.ncalls == 7 && r.calls[2].sierra && !r.calls[3].sierra && !r.calls[4].sierra);
    CHECK(r.calls[5].sierra && r.calls[5].parent == 2 && r.calls[4].parent == 3);
    CHECK(r.calls[3].gas_left == r.calls[3].gas);       /* costs its caller no gas */
    steps = r.calls[3].steps+r.calls[4].steps;
    /* The OS adds 901 steps for the call and 599 for the write. */
    CHECK(r.usage.vm.steps == steps+901+599 && r.usage.sierra);
    bf_destroy(e);

    /* The same work, but failed: it pays for the plain steps and for the gas. */
    e = fresh(w,NULL);
    begin(&t,"mixed metering, failed",SENDER,A);
    line(&t,CALL,1,OLD,0,0);
    at = open(&t);
    line(&t,LISTS,2,3,40,0);
    close(&t,at);
    line(&t,PANIC,1,1,0,0);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REVERTED);
    CHECK(r.usage.reverted_steps == r.calls[3].steps && r.usage.reverted_sierra);
    CHECK(!r.usage.vm.steps);
    bf_destroy(e);
}

/* The steps of a transaction are a rule of the protocol: a hundredth of its L2 gas,
 * without what validation took and what the OS needs. */
static void step_limits(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    BfVmUsage os;
    Tx t;
    unsigned long left, spent;
    int i;
    e = fresh(w,NULL);
    begin(&t,"steps",OLD_SENDER,OLD);
    line(&t,LISTS,2,0,4000,0);
    finish(&t);
    t.in.tx.bounds.l2 = 4000000;
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REVERTED);
    paid(w,&t,&r,FUNDS);
    CHECK(!bf_fee_os_at(bf_schedule(w->block.version),&r.usage,0,&os) && r.calls[0].phase == BF_VALIDATE && r.calls[0].steps);
    /* The usage of validation is what counts: with the OS steps of its syscall. */
    spent = r.usage.vm.steps+os.steps;
    left = 40000-spent;
    CHECK(r.usage.vm.steps == r.calls[0].steps+111 && r.usage.reverted_steps == left);
    CHECK(!r.usage.sierra && !r.usage.reverted_sierra);
    bf_destroy(e);

    e = fresh(w,NULL);
    t.in.tx.bounds.l2 = 90000000;
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
    bf_destroy(e);

    /* Older transactions pay with L1 gas only, and one unit buys 400 steps. */
    for (i = 0; i < 2; ++i) {
        e = fresh(w,NULL);
        begin(&t,i ? "steps by the maximal fee" : "steps by the L1 bound",OLD_SENDER,OLD);
        line(&t,LISTS,2,0,4000,0);
        line(&t,LISTS,2,0,4000,0);
        line(&t,LISTS,2,0,4000,0);
        finish(&t);
        t.in.tx.bounds.l1 = i ? 0 : 200;
        t.in.tx.bounds.l2 = t.in.tx.bounds.data = 0;
        t.in.tx.l1_only = !i;
        t.in.tx.max_prices.l2 = t.in.tx.max_prices.data = num(0);
        if (i) {
            t.in.tx.version = 1;
            t.in.tx.max_fee = num(200);
            t.in.tx.max_prices.l1 = num(0);
        }
        CHECK(bf_execute(e,&t.in,BF_REPLAY,&r) == BF_REVERTED);
        CHECK(!bf_fee_os_at(bf_schedule(w->block.version),&r.usage,0,&os));
        CHECK(r.usage.reverted_steps == 200*400-r.usage.vm.steps-os.steps);
        bf_destroy(e);
    }
}

static void nested(Tx *t, size_t calls)
{
    size_t at[64], i;
    begin(t,"depth",SENDER,A);
    for (i = 0; i < calls; ++i) {
        line(t,CALL,1,i&1 ? A : B,0,0);
        at[i] = open(t);
    }
    while (i) close(t,at[--i]);
    finish(t);
}

/* One executor for the deep calls: its machines stay, and a second set of fifty
 * would be real memory for an allocator that clears what it gives out again. */
static void depth(World *w)
{
    BfExecutor *e;
    BfLimits limits;
    BfReceipt r;
    Tx t;
    /* Fifty is the protocol's limit. A lower one is only this node's. */
    bf_limits(&limits);
    limits.depth = 4;
    e = fresh(w,&limits);
    nested(&t,3);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_LIMIT);
    nothing(w,e,&t);
    nested(&t,2);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
    bf_destroy(e);
    /* __execute__ and the first play call are two of the calls. */
    e = fresh(w,NULL);
    nested(&t,49);
    t.in.tx.query = 1;
    CHECK(bf_execute(e,&t.in,BF_QUERY,&r) == BF_REVERTED && r.ncalls == 52);
    nested(&t,48);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED && r.ncalls == 52);
    bf_destroy(e);
}

/* The usual bounds do not reach the largest calls. A second executor does. */
static void large(World *w)
{
    BfExecutor *e;
    BfLimits limits;
    BfReceipt r;
    Tx t;
    Felt x;
    int i;
    begin(&t,"large",SENDER,A);
    line(&t,WRITE,2,3,1,0);
    line(&t,BUILTINS,3,12000,0,0);
    put(&t,0);
    finish(&t);
    for (i = 0; i < 2; ++i) {
        bf_limits(&limits);
        if (i) limits.vm = cvm_large_limits;
        e = fresh(w,&limits);
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == (i ? BF_INCLUDED : BF_LIMIT));
        if (!i) nothing(w,e,&t);
        else CHECK(r.primitives.builtins[CVM_PEDERSEN] >= 12000);
        x = slot(w,A,3);
        CHECK(is(&x,(unsigned long)i));
        bf_destroy(e);
    }
}

/* An execution that succeeds and then fails the check of its fee is undone, but it is
 * charged by the bill from before that: for a bound the least of use and bound of each
 * gas, for the balance all of it. AccountTransaction::run_revertible takes
 * recommended_fee() of the first report there. The bill of what is left is smaller. */
static void postcheck(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    BfBill bill;
    Tx t;
    Felt x;
    unsigned long fee;
    int i;
    for (i = 0; i < 2; ++i) {
        begin(&t,i ? "a balance spent below the fee" : "a bound below the use",SENDER,A);
        if (i) {
            t.count = 1;
            put(&t,TOKEN);
            CHECK(bf_selector(t.data+t.count++,"transfer"));
            put(&t,3);
            put(&t,NOBODY);
            put(&t,FUNDS-5);
            put(&t,0);
            t.in.tx.calldata = t.data;
            t.in.tx.calldata_len = t.count;
            t.in.tx.bounds.l1 = t.in.tx.bounds.data = 100000;
        } else {
            for (fee = 0; fee < 5; ++fee) line(&t,WRITE,2,20+fee,7,0);
            finish(&t);
        }
        /* The whole bill, from a sender with enough and without a bound in the way. */
        e = fresh(w,NULL);
        if (i) t.data[5] = num(5);
        t.in.tx.query = 1;
        CHECK(bf_execute(e,&t.in,BF_QUERY,&r) == BF_INCLUDED);
        bill = r.bill;
        t.in.tx.query = 0;
        if (i) t.data[5] = num(FUNDS-5);
        else t.in.tx.bounds.data = bill.gas.data-1;
        fee = bill.gas.l1+bill.gas.l2+bill.gas.data;
        CHECK(is(&bill.fee,fee));
        fee -= !i;
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_REVERTED);
        CHECK(r.fee_status == (i ? BF_FEE_BALANCE : BF_FEE_BOUNDS));
        CHECK(fee == (i ? POST_BALANCE : POST_BOUNDS) && is(&r.bill.fee,fee));
        CHECK(r.bill.gas.l1+r.bill.gas.l2+r.bill.gas.data < fee);
        paid(w,&t,&r,FUNDS);
        CHECK(!balance(w,NOBODY));
        x = slot(w,A,20);
        CHECK(is(&x,A+20));
        CHECK(bf_failure(e) && bf_failure(e)->phase == BF_POSTCHECK && bf_failure(e)->text);
        CHECK(strstr(bf_failure(e)->text,i ? "Insufficient fee token balance" : "Insufficient max L1DataGas"));
        bf_destroy(e);
    }
}

/* Constructors, replaced classes and the transaction in a transaction. */
static void classes(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    Tx t;
    Felt x, at, zero, class, salt, script[4];
    size_t inner;
    int replace;
    e = fresh(w,NULL);
    begin(&t,"classes",SENDER,A);
    line(&t,DEPLOY,3,PLAY,5,1);
    inner = open(&t);
    line(&t,WRITE,2,3,8,0);
    close(&t,inner);
    line(&t,REPLACE,1,OLD_PLAY,0,0);
    line(&t,CLASS_AT,1,A,0,0);
    line(&t,BLOCK,1,9000,0,0);
    line(&t,META,1,B,0,0);
    inner = open(&t);
    line(&t,WHO,0,0,0,0);
    close(&t,inner);
    finish(&t);
    CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
    paid(w,&t,&r,FUNDS);
    zero = num(0);
    class = num(PLAY);
    salt = num(5);
    script[0] = num(3);
    script[1] = num(WRITE);
    script[2] = num(3);
    script[3] = num(8);
    CHECK(bf_contract_address(&at,&zero,&salt,&class,script,4));
    CHECK(bf_state_get(w->state,BF_CLASS_HASH,&at,NULL,&x) && is(&x,PLAY));
    CHECK(bf_state_get(w->state,BF_STORAGE,&at,script+2,&x) && is(&x,8));
    at = num(A);
    CHECK(bf_state_get(w->state,BF_CLASS_HASH,&at,NULL,&x) && is(&x,OLD_PLAY));
    CHECK(r.calls[3].kind == CVM_CONSTRUCTOR && is(&r.calls[3].caller,A));
    /* Result: a list with the address, the class, the hash, then what META gave. */
    CHECK(r.calls[2].count >= 4 && is(r.calls[2].result+2,OLD_PLAY));
    CHECK(is(r.calls[2].result+3,9000+5000));
    CHECK(is(&r.calls[4].contract,B) && is(&r.calls[4].caller,0));
    bf_destroy(e);
    /* A contract names its class, but only a replacement reads that class. */
    for (replace = 0; replace < 2; ++replace) {
        e = fresh(w,NULL);
        begin(&t,"a class by address",SENDER,A);
        line(&t,CLASS_AT,1,OLD,0,0);
        if (replace) line(&t,REPLACE,1,OLD_PLAY,0,0);
        finish(&t);
        CHECK(bf_execute(e,&t.in,BF_CANDIDATE,&r) == BF_INCLUDED);
        CHECK(class_read(w,PLAY) && class_read(w,OLD_PLAY) == replace);
        bf_destroy(e);
    }
}

static void views(World *w)
{
    BfExecutor *e;
    BfReceipt r;
    Felt at, play, script[4];
    name = "views";
    e = fresh(w,NULL);
    at = num(A);
    CHECK(bf_selector(&play,"play"));
    script[0] = num(2);
    script[1] = num(READ);
    script[2] = num(4);
    CHECK(bf_view(e,&at,&play,script,3,&r) == BF_INCLUDED && r.calls->count == 2);
    CHECK(is(r.calls->result+1,A+4) && r.usage.sierra);
    script[0] = num(1);
    script[1] = num(WHO);               /* it asks for the transaction */
    CHECK(bf_view(e,&at,&play,script,2,&r) == BF_INCLUDED);
    CHECK(r.calls->count == 3 && is(r.calls->result,2));
    CHECK(is(r.calls->result+1,0) && is(r.calls->result+2,A));
    at = num(NOBODY);
    CHECK(bf_view(e,&at,&play,script,2,&r) == BF_REJECTED);
    CHECK(!bf_state_depth(w->state));
    bf_destroy(e);
}

int main(void)
{
    static World w;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&w.engine));
    w.account = load(w.engine,"build/account.class");
    w.play = load(w.engine,"build/play.class");
    w.block.chain_id = num(0x534e5f4d41494eUL);
    w.block.sequencer = num(SEQUENCER);
    w.block.strk = w.block.eth = num(TOKEN);
    w.block.strk_prices.l1 = w.block.strk_prices.l2 = w.block.strk_prices.data = num(1);
    w.block.eth_prices = w.block.strk_prices;
    w.block.number = 10000;
    strcpy(w.block.version,"0.14.4");
    w.block.timestamp = 1700000000;
    w.block.blob = 1;
    prices(&w);
    caught(&w);
    bad_signature(&w);
    reverted(&w);
    ended(&w);
    no_verdict(&w);
    keccak(&w);
    keccak_empty(&w);
    metering(&w);
    step_limits(&w);
    large(&w);
    postcheck(&w);
    classes(&w);
    views(&w);
    depth(&w);
    bf_state_destroy(w.state);
    cvm_class_destroy(w.account);
    cvm_class_destroy(w.play);
    cvm_engine_destroy(w.engine);
    puts("Blockifier call trees: undo, paid reverts, faults, metering, limits and classes passed");
    return 0;
}
