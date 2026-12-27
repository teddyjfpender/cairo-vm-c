/* One Starknet transaction as the calls that it consists of: validate, execute,
 * pay the fee. The state is the host's own, with a log to undo changes: a
 * transaction whose execution fails still pays. docs/executor.md explains each
 * step. The contract is tests/starknet/src/account.cairo. It compiles as C89 and
 * as C++98.
 *
 *     transaction account.class
 */
#include <stdio.h>
#include <string.h>
#include "engine.h"
#include "read_class.h"
#include "revert_text.h"
#include "starknet_0_14_4.h"

static Felt small(CvmWord n)
{
    Felt x;
    memset(&x,0,sizeof x);
    x.limb[0] = n;
    return x;
}

static Felt parse(const char *s)
{
    Felt x;
    x = small(0);
    felt_parse(&x,s);
    return x;
}

static int same(const Felt *a, const Felt *b) { return !memcmp(a,b,sizeof *a); }

/* ---- The state, and how to undo changes to it --------------------------- */

enum { SLOT, CLASS_OF, NONCE_OF };

typedef struct { int kind; Felt contract, key, value; } Cell;
typedef struct { size_t cell; Felt before; } Change;

typedef struct {
    Cell cells[64];
    Change log[256];
    size_t count, changes;
    const CvmClass *image;      /* this example has one class, */
    Felt class_hash;            /*   with this hash */
} State;

/* A cell that was never written is zero, as on Starknet. */
static Felt get(const State *s, int kind, const Felt *contract, const Felt *key)
{
    size_t i;
    for (i = 0; i < s->count; ++i)
        if (s->cells[i].kind == kind && same(&s->cells[i].contract,contract) &&
            same(&s->cells[i].key,key)) return s->cells[i].value;
    return small(0);
}

/* Returns 0 if there is no room left. */
static int set(State *s, int kind, const Felt *contract, const Felt *key, const Felt *value)
{
    size_t i;
    for (i = 0; i < s->count; ++i)
        if (s->cells[i].kind == kind && same(&s->cells[i].contract,contract) &&
            same(&s->cells[i].key,key)) break;
    if (i == sizeof s->cells/sizeof *s->cells || s->changes == sizeof s->log/sizeof *s->log)
        return 0;
    if (i == s->count) {
        s->cells[i].kind = kind;
        s->cells[i].contract = *contract;
        s->cells[i].key = *key;
        s->cells[i].value = small(0);
        ++s->count;
    }
    s->log[s->changes].cell = i;
    s->log[s->changes++].before = s->cells[i].value;
    s->cells[i].value = *value;
    return 1;
}

/* Back to where the log had this length. */
static void undo(State *s, size_t changes)
{
    while (s->changes > changes) {
        --s->changes;
        s->cells[s->log[s->changes].cell].value = s->log[s->changes].before;
    }
}

/* Make the changes of a call that returned. */
static int apply(State *s, const CvmReceipt *r)
{
    static const Felt none = {{0,0,0,0}};
    const CvmAccess *a;
    size_t i;
    for (i = 0; i < r->access_count; ++i) {
        a = r->accesses+i;
        if (!a->apply) continue;
        if (a->kind == CVM_ACCESS_WRITE) {
            if (!set(s,SLOT,&a->contract,&a->key,&a->value)) return 0;
        } else if (!set(s,CLASS_OF,&a->contract,&none,&a->value)) return 0;
    }
    return 1;
}

/* ---- The questions that the library asks -------------------------------- */

static int storage(void *context, const Felt *contract, const Felt *key, Felt *value)
{
    *value = get((const State *)context,SLOT,contract,key);
    return CVM_HOST_OK;
}

static int class_hash(void *context, const Felt *contract, Felt *hash)
{
    Felt none;
    none = small(0);
    *hash = get((const State *)context,CLASS_OF,contract,&none);
    return CVM_HOST_OK;
}

static int class_code(void *context, const Felt *hash, CvmCode *code)
{
    const State *s = (const State *)context;
    if (!same(hash,&s->class_hash)) return CVM_HOST_NONE;
    code->image = s->image;
    code->metering = CVM_BY_GAS;        /* its Sierra version is 1.7 or later */
    return CVM_HOST_OK;
}

/* ---- One transaction ---------------------------------------------------- */

typedef struct {
    CvmTxInfo info;             /* as contracts see it */
    const Felt *calldata;
    size_t count;
    CvmWord gas;                /* for validation and execution together */
    CvmWord gas_price;
} Transaction;

typedef struct {
    CvmWorker *worker;
    State *state;
    CvmBlockInfo block;
    Felt token, transfer, validate, execute, balances;  /* address and names */
} Node;

typedef enum {
    SUCCEEDED,
    REVERTED,                   /* its execution is undone, its fee is paid */
    REJECTED,                   /* it does not get into the block */
    NO_VERDICT                  /* run it on another VM, or fix this program */
} Outcome;

/* The balance of an account, which the token has at pedersen("ERC20_balances",
 * account). It is a u256: this example has no more than 2^64 of anything. */
static CvmWord balance(const Node *n, const Felt *account)
{
    Felt names[2], key;
    names[0] = n->balances;
    names[1] = *account;
    key = small(0);
    cvm_pedersen(&key,names);
    key = get(n->state,SLOT,&n->token,&key);
    return key.limb[0];
}

static CvmStatus call(const Node *n, const Transaction *tx, CvmWord mode, const Felt *contract,
                      const Felt *caller, const Felt *selector, const Felt *args, size_t count,
                      CvmWord gas, CvmRequest *q, CvmReceipt *r)
{
    CvmCallbacks host;
    Felt none;
    memset(&host,0,sizeof host);
    host.context = n->state;
    host.storage = storage;
    host.class_hash = class_hash;
    host.class_code = class_code;
    host.deploy_address = cvm_deploy_address;
    none = small(0);
    memset(q,0,sizeof *q);
    q->rules = &starknet_0_14_4;
    q->host = &host;
    q->class_hash = get(n->state,CLASS_OF,contract,&none);
    if (class_code(n->state,&q->class_hash,&q->code) != CVM_HOST_OK) {
        memset(r,0,sizeof *r);
        return r->status = CVM_BAD_REQUEST;     /* nothing is deployed there */
    }
    q->mode = mode;
    q->kind = CVM_EXTERNAL;
    q->selector = *selector;
    q->caller = *caller;
    q->contract = *contract;
    q->args = args;
    q->count = count;
    q->gas = gas;
    q->block = &n->block;
    q->tx = &tx->info;
    /* A real node puts fresh random bytes into q->seed. */
    cvm_worker_call(n->worker,q,r);
    q->host = NULL;                             /* it ends with this function */
    return r->status;
}

static int has_verdict(CvmStatus s)
{
    return s == CVM_RETURNED || s == CVM_PANICKED || s == CVM_ENDED;
}

/* The gas that a call must pay for. A call that a protocol rule ended has no
 * result: what it did not use is in failure. */
static CvmWord used(const CvmRequest *q, const CvmReceipt *r)
{
    return r->status == CVM_ENDED ? q->gas-r->failure.gas_left : r->gas_used;
}

/* text gets the reason if the transaction did not succeed. */
static Outcome run(const Node *n, const Transaction *tx, CvmWord *fee, char *text, size_t size)
{
    State *s = n->state;
    const Felt *account = &tx->info.account;
    CvmRequest q;
    CvmReceipt r;
    Felt none, one, nonce, valid, args[3];
    CvmStatus status;
    CvmWord gas;
    size_t start, validated;
    int reverted;
    none = small(0);
    one = small(1);
    *text = 0;
    *fee = 0;
    start = s->changes;

    /* 1. What needs no contract: the nonce, and money for the highest fee. */
    nonce = get(s,NONCE_OF,account,&none);
    if (!same(&nonce,&tx->info.nonce) || balance(n,account)/tx->gas_price < tx->gas) {
        strcpy(text,"wrong nonce, or not enough money for the highest fee");
        return REJECTED;
    }
    felt_add(&nonce,&nonce,&one);
    if (!set(s,NONCE_OF,account,&none,&nonce)) return NO_VERDICT;

    /* 2. Does the account want this transaction? */
    status = call(n,tx,CVM_VALIDATE,account,&none,&n->validate,tx->calldata,tx->count,
                  tx->gas,&q,&r);
    valid = parse("0x56414c4944");              /* VALID */
    if (status != CVM_RETURNED || r.result_count != 1 || !same(r.result,&valid)) {
        revert_text(text,size,n->worker,&q,&r,1);
        undo(s,start);
        return has_verdict(status) ? REJECTED : NO_VERDICT;
    }
    gas = used(&q,&r);
    if (!apply(s,&r)) {
        undo(s,start);
        return NO_VERDICT;
    }
    validated = s->changes;                     /* from here on it pays */

    /* 3. Execute. What fails has made no change, so there is nothing to undo. */
    status = call(n,tx,CVM_EXECUTE,account,&none,&n->execute,tx->calldata,tx->count,
                  tx->gas-gas,&q,&r);
    if (!has_verdict(status) || (status == CVM_RETURNED && !apply(s,&r))) {
        undo(s,start);
        return NO_VERDICT;
    }
    gas += used(&q,&r);
    *fee = gas*tx->gas_price;                   /* Starknet also counts L1 gas and more */
    reverted = status != CVM_RETURNED;
    if (reverted) revert_text(text,size,n->worker,&q,&r,1);
    else if (balance(n,account) < *fee) {       /* it spent the money for its fee */
        undo(s,validated);
        strcpy(text,"too little money is left for the fee");
        reverted = 1;
    }

    /* 4. Pay: a call of the token in the name of the account. */
    args[0] = n->block.sequencer;
    args[1] = small(*fee);
    args[2] = none;                             /* the high half of a u256 */
    status = call(n,tx,CVM_EXECUTE,&n->token,account,&n->transfer,args,3,100000000,&q,&r);
    if (status != CVM_RETURNED || !apply(s,&r)) {
        undo(s,start);
        return NO_VERDICT;
    }
    return reverted ? REVERTED : SUCCEEDED;
}

/* ---- Five transactions -------------------------------------------------- */

#define MONEY 1000000000UL      /* what the account starts with */

/* Send amount from the account to somebody and compare all that changed. */
static int send(Node *n, const char *title, const char *password, CvmWord to, CvmWord amount,
                Outcome wanted)
{
    static const char *const names[] = {"succeeded", "reverted", "rejected", "no verdict"};
    static const Felt nobody = {{0xb0b,0,0,0}};
    Transaction tx;
    CvmBound bounds[3];
    Felt signature, calldata[7], account, none, nonce;
    CvmWord had, others, paid, fee, sent;
    char text[4096];
    Outcome outcome;
    int right;
    account = small(0xacc);
    none = small(0);
    calldata[0] = small(1);             /* one call: */
    calldata[1] = small(to);            /*   its contract, */
    calldata[2] = n->transfer;          /*   its entry point, */
    calldata[3] = small(3);             /*   its three arguments */
    calldata[4] = nobody;
    calldata[5] = small(amount);
    calldata[6] = none;
    signature = parse(password);
    memset(&tx,0,sizeof tx);
    memset(bounds,0,sizeof bounds);
    tx.calldata = calldata;
    tx.count = 7;
    tx.gas = 3000000;
    tx.gas_price = 2;
    bounds[0].resource = parse("0x4c315f474153");           /* L1_GAS */
    bounds[1].resource = parse("0x4c325f474153");           /* L2_GAS */
    bounds[1].max_amount = small(tx.gas);
    bounds[1].max_price = small(tx.gas_price);
    bounds[2].resource = parse("0x4c315f44415441");         /* L1_DATA */
    tx.info.version = small(3);
    tx.info.account = account;
    tx.info.signature = &signature;
    tx.info.signature_count = 1;
    tx.info.hash = small(0x7a54);       /* yours to compute */
    tx.info.chain_id = parse("0x534e5f5345504f4c4941");     /* SN_SEPOLIA */
    tx.info.nonce = nonce = get(n->state,NONCE_OF,&account,&none);
    tx.info.bounds = bounds;
    tx.info.bound_count = 3;
    had = balance(n,&account);
    others = balance(n,&nobody);
    paid = balance(n,&n->block.sequencer);
    outcome = run(n,&tx,&fee,text,sizeof text);
    printf("%s: %s, fee %lu\n%s%s",title,names[outcome],fee,text,
           *text && text[strlen(text)-1] != '\n' ? "\n" : "");
    sent = outcome == SUCCEEDED ? amount : 0;
    if (outcome <= REVERTED) nonce = small(nonce.limb[0]+1);
    none = get(n->state,NONCE_OF,&account,&none);
    right = outcome == wanted && same(&none,&nonce) && (fee > 0) == (outcome <= REVERTED) &&
        balance(n,&account) == had-sent-fee && balance(n,&nobody) == others+sent &&
        balance(n,&n->block.sequencer) == paid+fee && (outcome == SUCCEEDED) == !*text;
    if (!right) puts("THIS IS WRONG");
    return right;
}

int main(int argc, char **argv)
{
    static State state;
    static const char password[] = "0x50415353574f5244", wrong[] = "0x1";
    CvmEngine *engine = NULL;
    CvmClass *image = NULL;
    Node node;
    FILE *f;
    const char *why = "usage: transaction account.class";
    Felt account, names[2], key, value, none;
    int ok = 0;
    memset(&node,0,sizeof node);
    f = argc == 2 ? fopen(argv[1],"r") : NULL;
    if (f) {
        why = "setup failed";
        if (!cvm_engine_create(CVM_ABI_VERSION,0,&engine) &&
            !cvm_worker_create(engine,NULL,&node.worker)) image = read_class(f,engine,&why);
        fclose(f);
    }
    if (!image) puts(why);
    else {
        node.state = &state;
        node.block.number = 1000;
        node.block.timestamp = 1700000000;
        node.block.sequencer = small(0x5e9);
        node.token = small(0x70);
        node.validate = parse("0x162da33a4585851fe8d3af3c2a9c60b557814e221e0d4f30ff0b2189d9c7775");
        node.execute = parse("0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad");
        node.transfer = parse("0x83afd3f4caedc6eebf44246fe54e38c95e3179a5ec9ea81740eca5b482d12e");
        node.balances = parse("0x3a4e8ec16e258a799fe707996fd5d21d42b29adc1499a370edf7f809d8c458a");
        state.image = image;
        state.class_hash = small(0xc1a55);
        /* The account and the token are there, and the account has money. */
        account = small(0xacc);
        none = small(0);
        names[0] = node.balances;
        names[1] = account;
        value = small(MONEY);
        ok = set(&state,CLASS_OF,&account,&none,&state.class_hash) &&
            set(&state,CLASS_OF,&node.token,&none,&state.class_hash) &&
            cvm_pedersen(&key,names) && set(&state,SLOT,&node.token,&key,&value) &&
            send(&node,"send some",password,0x70,1000,SUCCEEDED) &&
            send(&node,"send more than there is",password,0x70,2*MONEY,REVERTED) &&
            send(&node,"send it all, also the fee",password,0x70,balance(&node,&account),REVERTED) &&
            send(&node,"call nobody",password,0xdead,1,REVERTED) &&
            send(&node,"sign it wrong",wrong,0x70,1000,REJECTED);
    }
    cvm_worker_destroy(node.worker);
    cvm_class_destroy(image);
    cvm_engine_destroy(engine);
    return !ok;
}
