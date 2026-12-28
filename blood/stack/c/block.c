/* Reuse the signed fixture's exact account, token, block, envelope and
 * receipt serialization. The corpus supplies only calldata and signatures. */
#include "../../../blockifier/signed/driver.c"

typedef struct { BfInput input; BfStatus expected; } Entry;

static unsigned long parse_batch(Ledger *l, Entry *batch, size_t count, Felt *w, size_t words)
{
    size_t i, j, k, n, calls;
    unsigned long paid, amount, total;
    Felt transfer, *p;
    REQUIRE(bf_selector(&transfer,"transfer"));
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
        for (j = 1; j < n; j += 6) {
            REQUIRE(same(p[j],l->b.strk) && same(p[j+1],transfer) && same(p[j+2],num(3)));
            REQUIRE(same(p[j+3],l->recipient) && same(p[j+5],num(0)));
            amount = p[j+4].limb[0];
            REQUIRE(same(p[j+4],num(amount)) && amount <= ULONG_MAX-total);
            total += amount;
        }
        if (total > INITIAL) batch[i].expected = BF_REVERTED;
        else {
            REQUIRE(total <= INITIAL-paid);
            paid += total;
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
    unsigned long round, start, elapsed, paid, balances[3];
    size_t i, count;

    REQUIRE(words && rounds <= 10000);
    count = w[0].limb[0];
    REQUIRE(count >= 3 && count <= 10000 && same(w[0],num(count)));
    batch = calloc(count,sizeof *batch);
    REQUIRE(batch);
    memset(&l,0,sizeof l);
    l.account = account;
    l.token = token;
    paid = 0;
    one = num(1);
    for (round = 0; round <= rounds; ++round) {
        l.fees = 0;
        init(&l,engine);
        if (!round) paid = parse_batch(&l,batch,count,w,words);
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
        balances[0] = INITIAL - paid - l.fees;
        balances[1] = paid;
        balances[2] = l.fees;
        for (i = 0; i < 3; ++i) {
            REQUIRE(same(read_state(&l,BF_STORAGE,l.b.strk,l.keys+i),num(balances[i])));
            felt_add(&high,l.keys+i,&one);
            REQUIRE(same(read_state(&l,BF_STORAGE,l.b.strk,&high),num(0)));
        }
        if (round)
            printf("{\"round\":%lu,\"ns\":%lu}\n",round,elapsed);
        else
            printf("{\"nonce\":%lu,\"balances\":[%lu,%lu,%lu]}\n",
                   (unsigned long)count,balances[0],balances[1],balances[2]);
        bf_destroy(l.e);
        bf_state_destroy(l.state);
    }
    free(batch);
    return 0;
}
