/* Reuse the signed fixture's exact account, token, block, envelope and
 * receipt serialization. The corpus supplies only calldata and signatures. */
#include "../../../blockifier/signed/driver.c"

typedef struct { BfInput input; BfStatus expected; } Entry;

/* Array order is final ledger order. Track presence separately so recipients
 * mentioned only by reverted calls appear with their zero balances. */
enum { PAYER, PRIMARY, OTHERS, SEQUENCER = OTHERS + 512, SLOTS };
typedef struct { Felt key; unsigned long amount; int seen; } Balance;

static unsigned long parse_batch(Ledger *l, Entry *batch, size_t count, Felt *w, size_t words,
                                 Balance balances[SLOTS])
{
    size_t i, j, k, n, calls, to[4], slot;
    unsigned long paid, amount, total, addr;
    Felt transfer, *p, *call;
    REQUIRE(bf_selector(&transfer,"transfer"));
    balances[PAYER].key = l->keys[0];
    balances[PRIMARY].key = l->keys[1];
    balances[SEQUENCER].key = l->keys[2];
    balances[PAYER].seen = balances[PRIMARY].seen = balances[SEQUENCER].seen = 1;
    paid = 0;
    k = 1;
    for (i = 0; i < count; ++i) {
        REQUIRE(words - k >= 4 && same(w[k],num(i)));
        n = w[k+3].limb[0];
        REQUIRE(n <= words - k - 4 && same(w[k+3],num(n)));
        p = w + k + 4;
        prepare(l,&batch[i].input,w+k+1,i,p,n);
        k += 4 + n;
        batch[i].expected = BF_INCLUDED;
        if (!i) {
            REQUIRE(n == 1 && same(p[0],l->owner));
            continue;
        }
        REQUIRE(n >= 7 && n <= 25);
        calls = p[0].limb[0];
        REQUIRE(calls <= 4 && n == 1 + 6*calls && same(p[0],num(calls)));
        total = 0;
        for (j = 0; j < calls; ++j) {
            call = p + 1 + 6*j;
            REQUIRE(same(call[0],l->b.strk) && same(call[1],transfer) && same(call[2],num(3)));
            REQUIRE(same(call[5],num(0)));
            slot = PRIMARY;
            if (!same(call[3],l->recipient)) {
                addr = call[3].limb[0];
                REQUIRE(same(call[3],num(addr)) && addr >= 0x1000 && addr <= 0x11ff);
                slot = OTHERS + addr - 0x1000;
                if (!balances[slot].seen) {
                    REQUIRE(bf_balance_key(&balances[slot].key,call+3));
                    balances[slot].seen = 1;
                }
            }
            to[j] = slot;
            amount = call[4].limb[0];
            REQUIRE(same(call[4],num(amount)) && amount <= ULONG_MAX-total);
            total += amount;
        }
        if (total > INITIAL) batch[i].expected = BF_REVERTED;
        else {
            REQUIRE(total <= INITIAL-paid);
            paid += total;
            for (j = 0; j < calls; ++j) balances[to[j]].amount += p[5+6*j].limb[0];
        }
    }
    REQUIRE(k == words);
    return paid;
}

int bf_signed_block(const CvmEngine *engine, const CvmClass *account, const CvmClass *token,
                    Felt *w, size_t words, unsigned long rounds)
{
    Ledger l;
    Entry *batch;
    BfReceipt r;
    BfStatus status;
    Felt high, one;
    Balance balances[SLOTS];
    unsigned long round, start, elapsed, paid;
    size_t i, count;

    REQUIRE(words && rounds <= 10000);
    count = w[0].limb[0];
    REQUIRE(count >= 3 && count <= 10000 && same(w[0],num(count)));
    batch = calloc(count,sizeof *batch);
    REQUIRE(batch);
    memset(&l,0,sizeof l);
    memset(balances,0,sizeof balances);
    l.account = account;
    l.token = token;
    paid = 0;
    one = num(1);
    for (round = 0; round <= rounds; ++round) {
        l.fees = 0;
        init(&l,engine);
        if (!round) paid = parse_batch(&l,batch,count,w,words,balances);
        start = now();
        for (i = 0; i < count; ++i) {
            status = bf_execute(l.e,&batch[i].input,BF_CANDIDATE,&r);
            REQUIRE(status == batch[i].expected);
            l.fees += r.bill.fee.limb[0];
            if (!round) dump(i,&r);
        }
        elapsed = now()-start;
        REQUIRE(bf_weight(l.e).transactions == count && !bf_state_depth(l.state));
        REQUIRE(same(read_state(&l,BF_NONCE,l.sender,NULL),num(count)));
        REQUIRE(same(read_state(&l,BF_CLASS_HASH,l.sender,NULL),l.account_hash));
        REQUIRE(l.fees <= INITIAL-paid);
        if (!round) {
            balances[PAYER].amount = INITIAL - paid - l.fees;
            balances[SEQUENCER].amount = l.fees;
        }
        REQUIRE(l.fees == balances[SEQUENCER].amount);
        for (i = 0; i < SLOTS; ++i) {
            if (!balances[i].seen) continue;
            REQUIRE(same(read_state(&l,BF_STORAGE,l.b.strk,&balances[i].key),num(balances[i].amount)));
            felt_add(&high,&balances[i].key,&one);
            REQUIRE(same(read_state(&l,BF_STORAGE,l.b.strk,&high),num(0)));
        }
        if (round)
            printf("{\"round\":%lu,\"ns\":%lu}\n",round,elapsed);
        else {
            printf("{\"nonce\":%lu,\"balances\":[",(unsigned long)count);
            for (i = 0; i < SLOTS; ++i)
                if (balances[i].seen) printf("%s%lu",i ? "," : "",balances[i].amount);
            puts("]}");
        }
        bf_destroy(l.e);
        bf_state_destroy(l.state);
    }
    free(batch);
    return 0;
}
