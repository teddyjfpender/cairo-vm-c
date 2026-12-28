/* Exercise the public transaction boundary before executing any CASM.
 * A failing nonce reader distinguishes envelopes reaching prevalidation
 * from those rejected without touching the state backend. */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "blockifier.h"

static const Felt zero = {{0,0,0,0}}, one = {{1,0,0,0}};
static const Felt prime = {{1,0,0,0x0800000000000011UL}};
static const Felt upper = {{ULONG_MAX-255,ULONG_MAX,ULONG_MAX,0x07ffffffffffffffUL}};

typedef struct {
    BfState *state;
    BfExecutor *exec;
    size_t reads;
    BfSpace space;
    Felt address;
} Probe;

static int read_fault(void *ctx, BfSpace space, const Felt *a, const Felt *k, Felt *out)
{
    Probe *p = ctx;
    (void)out;
    assert(space == p->space && !k);
    assert(!memcmp(a,&p->address,sizeof *a));
    ++p->reads;
    return 0;
}

static int resolve(void *ctx, const Felt *hash, BfClass *out)
{
    (void)ctx;
    (void)hash;
    (void)out;
    assert(0);
    return 0;
}

static void check(Probe *p, BfTx tx, BfMode mode, BfStatus expected)
{
    BfInput in;
    BfReceipt r;
    BfCounts c;
    Felt hash;
    memset(&in,0,sizeof in);
    in.tx = tx;
    p->space = BF_NONCE;
    p->address = tx.sender;
    p->reads = 0;
    assert(bf_execute(p->exec,&in,mode,&r) == expected);
    assert(r.status == expected && !r.ncalls && !r.nevents && !r.nmessages);
    assert(!r.steps && !r.syscalls && !r.nvisited);
    assert(!memcmp(&r.bill.fee,&zero,sizeof zero));
    if (expected == BF_LOCAL) {
        assert(r.phase == BF_NONCE_CHECK && p->reads == 1);
        assert(bf_tx_hash(&hash,&tx,&one));
        assert(!memcmp(&r.hash,&hash,sizeof hash));
    } else {
        assert(r.phase == BF_INPUT && !p->reads);
    }
    assert(!bf_state_depth(p->state) && bf_state_counts(p->state,0,&c));
    assert(!c.modified_contracts && !c.nonce_updates && !c.storage_updates);
    assert(!c.class_updates && !c.compiled_updates && !c.declared);
    assert(!bf_weight(p->exec).transactions);
}

/* No contract can be at such an address, so Blockifier never accepts one either. */
static void impossible(Probe *p, BfTx tx)
{
    check(p,tx,BF_CANDIDATE,BF_REJECTED);
    check(p,tx,BF_REPLAY,BF_LOCAL);
}

/* apollo_gateway's stateless validator refuses these, but Blockifier has no such rule.
 * So a new block with one of them gets no verdict here. */
static void unusual(Probe *p, BfTx tx)
{
    check(p,tx,BF_CANDIDATE,BF_UNSUPPORTED);
    check(p,tx,BF_PREFLIGHT,BF_UNSUPPORTED);
    check(p,tx,BF_REPLAY,BF_LOCAL);
}

/* TransactionInfo::enforce_fee is false for it: Blockifier runs it without a fee. */
static void unpaid(Probe *p, BfTx tx)
{
    check(p,tx,BF_CANDIDATE,BF_UNSUPPORTED);
    check(p,tx,BF_PREFLIGHT,BF_UNSUPPORTED);
    check(p,tx,BF_REPLAY,BF_UNSUPPORTED);
    check(p,tx,BF_QUERY,BF_LOCAL);
}

static void current(Probe *p, BfTx base)
{
    BfTx tx;
    tx = base;
    tx.sender = zero;
    impossible(p,tx);
    tx.sender = one;
    impossible(p,tx);
    tx.sender.limb[0] = 2;
    check(p,tx,BF_CANDIDATE,BF_LOCAL);
    tx.sender = upper;
    impossible(p,tx);
    --tx.sender.limb[0];
    check(p,tx,BF_CANDIDATE,BF_LOCAL);
    tx = base;
    tx.paymaster_data = &one;
    tx.paymaster_data_len = 1;
    unusual(p,tx);
    tx = base;
    tx.account_deployment_data = &one;
    tx.account_deployment_data_len = 1;
    unusual(p,tx);
    tx = base;
    tx.nonce_da_mode = 1;
    unusual(p,tx);
    tx = base;
    tx.fee_da_mode = 1;
    unusual(p,tx);
    tx = base;
    tx.l1_only = 1;
    tx.bounds.l2 = tx.bounds.data = 0;
    tx.max_prices.l2 = tx.max_prices.data = zero;
    unusual(p,tx);
    tx.bounds.l1 = 0;
    unpaid(p,tx);
    tx = base;
    tx.max_prices.l1 = tx.max_prices.l2 = tx.max_prices.data = zero;
    unpaid(p,tx);
    tx.tip = 1;                 /* a price of the L2 gas too */
    check(p,tx,BF_CANDIDATE,BF_LOCAL);
    tx.tip = 0;
    tx.bounds.l1 = tx.bounds.data = 0;
    unpaid(p,tx);
    tx.max_prices.l1 = tx.max_prices.data = one;
    unpaid(p,tx);
    tx.bounds.data = 1;
    check(p,tx,BF_CANDIDATE,BF_LOCAL);
    tx.bounds.data = 0;
    tx.bounds.l1 = 1;
    check(p,tx,BF_CANDIDATE,BF_LOCAL);
    tx = base;
    tx.version = 1;
    tx.bounds.l1 = tx.bounds.l2 = tx.bounds.data = 0;
    tx.max_prices.l1 = tx.max_prices.l2 = tx.max_prices.data = zero;
    if (tx.kind == BF_DECLARE) tx.compiled_class_hash = zero;
    unpaid(p,tx);
    tx.max_fee = one;
    unusual(p,tx);
    tx = base;
    tx.query = 1;
    check(p,tx,BF_CANDIDATE,BF_REJECTED);
    check(p,tx,BF_REPLAY,BF_REJECTED);
    check(p,tx,BF_QUERY,BF_LOCAL);
}

static void malformed(Probe *p, BfTx tx)
{
    Felt hash;
    hash = one;
    assert(!bf_tx_hash(&hash,&tx,&one));
    assert(!memcmp(&hash,&one,sizeof hash));
    check(p,tx,BF_CANDIDATE,BF_REJECTED);
    check(p,tx,BF_REPLAY,BF_REJECTED);
}

static void boundaries(Probe *p, BfTx base)
{
    BfTx tx;
    Felt words[2];
    tx = base;
    tx.kind = ULONG_MAX;
    malformed(p,tx);
    tx = base;
    tx.max_fee = one;
    malformed(p,tx);
    tx = base;
    tx.paid_fee_on_l1 = one;
    malformed(p,tx);
    tx = base;
    tx.max_prices.data.limb[2] = 1;
    malformed(p,tx);
    tx = base;
    tx.calldata_len = 1;
    malformed(p,tx);
    tx.calldata_len = (size_t)-1;
    check(p,tx,BF_CANDIDATE,BF_LIMIT);
    tx = base;
    tx.signature_len = (size_t)-1;
    check(p,tx,BF_CANDIDATE,BF_LIMIT);

    /* A cached hash must never allow a changed or noncanonical word to
     * bypass validation, even in a field omitted from the signed hash. */
    words[0] = zero;
    words[1] = prime;
    --words[1].limb[0];
    tx = base;
    tx.signature = words;
    tx.signature_len = 2;
    check(p,tx,BF_CANDIDATE,BF_LOCAL);
    words[1] = prime;
    malformed(p,tx);
    tx = base;
    tx.calldata = words;
    tx.calldata_len = 2;
    malformed(p,tx);
    tx.calldata_len = 1;
    tx.kind = BF_DEPLOY_ACCOUNT;
    tx.class_hash = one;
    assert(bf_contract_address(&tx.sender,&zero,&tx.salt,&tx.class_hash,words,1));
    check(p,tx,BF_CANDIDATE,BF_LOCAL);
    words[0] = one;
    assert(bf_tx_valid(&tx));
    malformed(p,tx);
}

/* L1HandlerTransaction::execute_raw reverts an execution error even when
 * the target is undeployed. TransactionReceipt::reverted_l1_handler keeps
 * only the inbound payload and OS overhead. No fee transfer is attempted. */
static void missing_handler(Probe *p)
{
    static const Felt data[] = {{{9,0,0,0}},{{17,0,0,0}}};
    BfInput in;
    BfReceipt r;
    BfCounts c;
    memset(&in,0,sizeof in);
    in.tx.kind = BF_L1_HANDLER;
    in.tx.sender.limb[0] = 123;
    in.tx.paid_fee_on_l1 = one;
    assert(bf_selector(&in.tx.selector,"handle"));
    in.tx.calldata = data;
    in.tx.calldata_len = 2;
    p->space = BF_CLASS_HASH;
    p->address = in.tx.sender;
    p->reads = 0;
    in.tx.calldata_len = 0;
    assert(bf_execute(p->exec,&in,BF_CANDIDATE,&r) == BF_REJECTED);
    in.tx.calldata_len = 2;
    in.tx.version = 3;
    assert(bf_execute(p->exec,&in,BF_CANDIDATE,&r) == BF_REJECTED);
    in.tx.version = 0;
    in.tx.signature = &one;
    in.tx.signature_len = 1;
    assert(bf_execute(p->exec,&in,BF_CANDIDATE,&r) == BF_REJECTED);
    in.tx.signature = NULL;
    in.tx.signature_len = 0;
    in.tx.paid_fee_on_l1 = zero;
    assert(bf_execute(p->exec,&in,BF_CANDIDATE,&r) == BF_REJECTED && !p->reads);
    in.tx.paid_fee_on_l1 = one;
    assert(bf_execute(p->exec,&in,BF_REPLAY,&r) == BF_LOCAL);
    assert(r.phase == BF_EXECUTE && p->reads == 1);
    assert(!bf_weight(p->exec).transactions && !bf_state_depth(p->state));
    assert(bf_state_seed(p->state,BF_CLASS_HASH,&in.tx.sender,NULL,&zero));
    assert(bf_execute(p->exec,&in,BF_CANDIDATE,&r) == BF_REVERTED);
    assert(p->reads == 1);
    assert(bf_failure(p->exec) && bf_failure(p->exec)->status == CVM_ENDED);
    assert(bf_failure(p->exec)->detail.reason == CVM_WHY_NO_CONTRACT);
    assert(bf_failure(p->exec)->detail.call == CVM_NO_CALL);
    assert(bf_failure(p->exec)->text && strstr(bf_failure(p->exec)->text,
           "Transaction execution has failed:\n0: Error in the called contract "));
    assert(strstr(bf_failure(p->exec)->text,
           "Requested contract address 0x000000000000000000000000000000000000000000000000000000000000007b "
           "is not deployed.\n"));
    assert(r.status == BF_REVERTED && r.usage.kind == BF_FEE_L1_HANDLER);
    assert(!r.ncalls && !r.nevents && !r.nmessages && !r.nvisited);
    assert(!r.usage.sierra && !r.usage.reverted_sierra && !r.usage.reverted_steps);
    assert(r.usage.calldata == 1 && !memcmp(&r.bill.fee,&zero,sizeof zero));
    assert(r.bill.gas.l1 == 14643 && r.bill.gas.l2 == 165120 && !r.bill.gas.data);
    assert(!bf_state_depth(p->state) && bf_state_counts(p->state,0,&c));
    assert(!c.modified_contracts && !c.storage_updates && !c.nonce_updates);
    assert(bf_weight(p->exec).transactions == 1);
    assert(bf_execute(p->exec,&in,BF_REPLAY,&r) == BF_REVERTED);
    assert(bf_weight(p->exec).transactions == 2 && p->reads == 1);
}

int main(void)
{
    CvmEngine *engine;
    Probe p;
    BfLimits limits;
    BfBlock b;
    BfTx tx;
    memset(&b,0,sizeof b);
    memset(&tx,0,sizeof tx);
    b.chain_id = one;
    b.strk_prices.l1 = b.strk_prices.l2 = b.strk_prices.data = one;
    b.eth_prices = b.strk_prices;
    strcpy(b.version,"0.14.4");
    bf_limits(&limits);
    assert(!cvm_engine_create(CVM_ABI_VERSION,0,&engine));
    p.state = bf_state_create(read_fault,&p);
    p.exec = bf_create(BF_ABI_VERSION,engine,p.state,resolve,&p,&b,&limits);
    assert(p.exec);
    tx.kind = BF_INVOKE;
    tx.version = 3;
    tx.sender.limb[0] = 42;
    tx.bounds.l1 = tx.bounds.data = 100000;
    tx.bounds.l2 = 100000000;
    tx.max_prices = b.strk_prices;
    current(&p,tx);
    boundaries(&p,tx);
    tx.kind = BF_DECLARE;
    tx.class_hash = tx.compiled_class_hash = one;
    current(&p,tx);
    missing_handler(&p);
    bf_destroy(p.exec);
    bf_state_destroy(p.state);
    cvm_engine_destroy(engine);
    puts("Blockifier transaction admission boundaries passed");
    return 0;
}
