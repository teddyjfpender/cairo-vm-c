#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fee_internal.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "test_fee.c:%d: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)

typedef unsigned long Word;
static Felt word(Word x)
{
    Felt out;
    memset(&out, 0, sizeof out);
    out.limb[0] = x;
    return out;
}

static void expect(const Felt *fee, Word value)
{
    Felt x;
    x = word(value);
    CHECK(!memcmp(fee, &x, sizeof x));
}

static BfFeeSpec prices(void)
{
    BfFeeSpec spec;
    memset(&spec, 0, sizeof spec);
    spec.prices.l1 = word(100);
    spec.prices.l2 = word(13);
    spec.prices.data = word(5);
    spec.max_prices = spec.prices;
    spec.tip = 3;
    spec.blob = 1;
    return spec;
}

/* Mixed event, L1 message, storage allocation, class changes and reverted
 * computation. 31 DA words, 7 outbound payload words in two messages.
 * Both modes retain a 402000 L2 gas charge per allocated key. */
static void receipts(void)
{
    static const struct {
        int mode, blob, kind;
        Word steps, da, l1, l2, data, fee;
    } vectors[] = {
        {0, 0, 0, 4851, 14969, 77050, 4306844, 0, 76614504},
        {0, 0, 1, 3938, 14969, 77050, 4372444, 0, 77664104},
        {0, 0, 2, 5230, 14969, 77050, 4346844, 0, 77254504},
        {0, 1, 0, 8543, 992, 60428, 4666844, 1088, 80717744},
        {0, 1, 1, 7630, 992, 60428, 4772444, 1088, 82407344},
        {0, 1, 2, 8922, 992, 60428, 4706844, 1088, 81357744},
        {1, 0, 0, 4851, 14969, 77126, 1206000, 0, 27008600},
        {1, 1, 0, 8543, 992, 60513, 1206000, 1088, 25352740},
        {2, 0, 0, 4851, 14969, 77126, 1206000, 0, 23390600},
        {2, 0, 4, 3938, 14969, 77127, 1206000, 0, 0},
        {2, 1, 0, 8543, 992, 60513, 1206000, 1088, 21734740},
        {2, 1, 4, 7630, 992, 60515, 1206000, 1088, 0},
        {3, 0, 3, 1498, 14969, 108253, 3936604, 0, 0},
        {3, 1, 3, 5190, 992, 91631, 4336604, 1088, 0}
    };
    BfUsage u;
    BfBill b;
    BfVmUsage os;
    BfFeeSpec s;
    size_t i;
    memset(&u, 0, sizeof u);
    u.calldata = 13;
    u.event_keys = 5;
    u.event_data = 11;
    u.messages = 2;
    u.payload_words = 7;
    u.modified_contracts = 6;
    u.storage_updates = 7;
    u.class_updates = 1;
    u.compiled_updates = 2;
    u.allocated = 3;
    u.sierra = 8024;
    u.reverted_steps = 1842;
    u.reverted_sierra = 28500;
    u.vm.steps = 21670;
    u.vm.holes = 101;
    u.vm.builtins[CVM_ARENA] = 3;
    for (i = 0; i < sizeof vectors / sizeof vectors[0]; i++) {
        s = prices();
        s.mode = vectors[i].mode;
        if (s.mode == BF_FEE_HANDLER || s.mode == BF_FEE_LEGACY)
            s.tip = 0;
        s.blob = vectors[i].blob;
        u.kind = vectors[i].kind;
        u.signature = u.kind == BF_FEE_L1_HANDLER ? 0 : 2;
        u.code_bytes = u.kind == BF_FEE_DECLARE || u.kind == BF_FEE_DECLARE_V0 ? 145 : 0;
        CHECK(bf_fee_os(&u, s.blob, &os) == BF_FEE_OK);
        CHECK(os.steps == vectors[i].steps);
        CHECK(bf_fee_compute(&s, &u, &b) == BF_FEE_OK);
        CHECK(b.da.l2 == 0 && b.da.l1 == (s.blob ? 0 : vectors[i].da));
        CHECK(b.da.data == (s.blob ? vectors[i].da : 0));
        CHECK(b.gas.l1 == vectors[i].l1 && b.gas.l2 == vectors[i].l2);
        CHECK(b.gas.data == vectors[i].data);
        expect(&b.fee, vectors[i].fee);
    }
}

static void bounds(void)
{
    BfFeeSpec s;
    BfUsage u;
    BfBill b;
    Felt zero, balance, fee;
    char text[256];
    memset(&u, 0, sizeof u);
    u.modified_contracts = u.storage_updates = 1;
    s = prices();
    zero = word(0);
    CHECK(bf_fee_minimum(&s, &u, &s.bounds) == BF_FEE_OK);
    CHECK(s.bounds.l1 == 0 && s.bounds.l2 == 560000 && s.bounds.data == 128);
    balance = word(560000 * 16 + 128 * 5);
    CHECK(bf_fee_pre(&s, &u, &balance, &zero) == BF_FEE_OK);
    balance.limb[0]--;
    CHECK(bf_fee_pre(&s, &u, &balance, &zero) == BF_FEE_BALANCE);
    CHECK(bf_fee_pre(&s, &u, &zero, &balance) == BF_FEE_OK);
    s.bounds.l2--;
    CHECK(bf_fee_pre(&s, &u, &zero, &balance) == BF_FEE_BOUNDS);
    s.bounds.l2++;
    s.max_prices.l1 = word(99);
    CHECK(bf_fee_pre(&s, &u, &zero, &balance) == BF_FEE_PRICE);
    s.max_prices = s.prices;
    CHECK(bf_fee_compute(&s, &u, &b) == BF_FEE_OK);
    CHECK(bf_fee_post(&s, &b, NULL, NULL, &fee) == BF_FEE_OK);
    CHECK(bf_fee_post(&s, &b, &balance, &zero, &fee) == BF_FEE_BALANCE);
    CHECK(bf_fee_post_text(bf_current_schedule(),text,BF_FEE_BALANCE,&s,&b,&balance,&zero));
    CHECK(!strcmp(text,"Insufficient fee token balance. Fee: 8960640, balance: low/high 8960639/0."));
    expect(&fee, 8960640);
    /* Cap each resource independently before pricing. */
    s.bounds.l1 = 500;
    s.bounds.data = 10000;
    u.sierra = 1;
    CHECK(bf_fee_compute(&s, &u, &b) == BF_FEE_OK);
    CHECK(bf_fee_post(&s, &b, &zero, &zero, &fee) == BF_FEE_BOUNDS);
    CHECK(bf_fee_post_text(bf_current_schedule(),text,BF_FEE_BOUNDS,&s,&b,NULL,NULL));
    CHECK(!strcmp(text,"Insufficient max L2Gas: max amount: 560000, actual used: 560001."));
    expect(&fee, 8960640);
    /* L1-only v3 discounts round up. Test a divisor above 2^64. */
    s.mode = BF_FEE_L1;
    s.prices.l1 = word(1);
    s.prices.l1.limb[1] = 1;
    s.prices.data = s.prices.l1;
    s.prices.data.limb[0]++;
    s.max_prices = s.prices;
    s.bounds.l1 = 143;
    CHECK(bf_fee_pre(&s, &u, &zero, &balance) == BF_FEE_OK);
    CHECK(bf_fee_compute(&s, &u, &b) == BF_FEE_OK);
    CHECK(b.gas.l1 == 15 && b.gas.data == 128);
    CHECK(b.fee.limb[0] == 271 && b.fee.limb[1] == 143);
    CHECK(bf_fee_post(&s, &b, NULL, NULL, &fee) == BF_FEE_BOUNDS);
    CHECK(fee.limb[0] == 143 && fee.limb[1] == 143);
    CHECK(bf_fee_post_text(bf_current_schedule(),text,BF_FEE_BOUNDS,&s,&b,NULL,NULL));
    CHECK(!strcmp(text,"Insufficient max L1Gas: max amount: 143, actual used: 144."));
    s.bounds.l1++;
    CHECK(bf_fee_post(&s, &b, NULL, NULL, &fee) == BF_FEE_OK);
    s = prices();
    s.mode = BF_FEE_LEGACY;
    s.tip = 0;
    s.max_fee = word(2040);
    CHECK(bf_fee_pre(&s, &u, &zero, &balance) == BF_FEE_OK);
    CHECK(bf_fee_compute(&s, &u, &b) == BF_FEE_OK);
    CHECK(bf_fee_post(&s, &b, &zero, &balance, &fee) == BF_FEE_BOUNDS);
    expect(&fee, 2040);
    b.fee.limb[0] = b.fee.limb[1] = ULONG_MAX;
    CHECK(bf_fee_post_text(bf_current_schedule(),text,BF_FEE_BOUNDS,&s,&b,NULL,NULL));
    CHECK(!strcmp(text,"Insufficient max fee: max fee: 2040, actual fee: "
                       "340282366920938463463374607431768211455."));
    s.mode = BF_FEE_HANDLER;
    b.gas.l1 = 40000;
    b.gas.l2 = 100000000;
    b.gas.data = 20000;
    CHECK(bf_fee_post(&s, &b, NULL, NULL, &fee) == BF_FEE_OK);
    b.gas.data++;
    CHECK(bf_fee_post(&s, &b, NULL, NULL, &fee) == BF_FEE_BOUNDS);
    CHECK(bf_fee_post_text(bf_current_schedule(),text,BF_FEE_BOUNDS,&s,&b,NULL,NULL));
    CHECK(!strcmp(text,"Insufficient max L1DataGas: max amount: 20000, actual used: 20001."));
    b.gas.l1++;
    b.gas.l2++;
    CHECK(bf_fee_post_text(bf_current_schedule(),text,BF_FEE_BOUNDS,&s,&b,NULL,NULL));
    CHECK(!strcmp(text,"Insufficient max L1Gas: max amount: 40000, actual used: 40001."));
    expect(&fee, 0);
}

static void primitives(void)
{
    BfFeeSpec s;
    BfUsage u;
    BfBill b;
    BfVmUsage vm;
    Word debit;
    s = prices();
    s.blob = 0;
    memset(&u, 0, sizeof u);
    u.vm.builtins[CVM_ECDSA] = 10;
    u.vm.builtins[CVM_EC_OP] = 20;
    CHECK(bf_fee_compute(&s, &u, &b) == BF_FEE_OK);
    CHECK(b.gas.l1 == 0 && b.gas.l2 == 52 * 40000);
    u.vm.blake = 53;
    u.proof = 1;
    CHECK(bf_fee_compute(&s, &u, &b) == BF_FEE_OK);
    CHECK(b.gas.l2 == 53 * 40000 + 75000000);
    memset(&vm, 0, sizeof vm);
    CHECK(!bf_fee_syscall(&vm, BF_SYS_STORAGE_READ, 0, &debit) && debit == 14070);
    CHECK(!bf_fee_syscall(&vm, BF_SYS_STORAGE_WRITE, 0, &debit) && debit == 49970);
    CHECK(!bf_fee_syscall(&vm, BF_SYS_GET_EXECUTION_INFO, 0, &debit) && debit == 1240);
    CHECK(!bf_fee_syscall(&vm, BF_SYS_EMIT_EVENT, 0, &debit) && debit == 0);
    CHECK(!bf_fee_syscall(&vm, BF_SYS_DEPLOY, 3, &debit) && debit == 151670);
    CHECK(vm.steps == 2194 && vm.builtins[CVM_PEDERSEN] == 10);
    CHECK(vm.builtins[CVM_RANGE128] == 26);
    CHECK(!bf_fee_syscall(&vm, BF_SYS_KECCAK_ROUND, 0, &debit) && debit == 165137);
    CHECK(vm.builtins[CVM_KECCAK] == 1 && vm.builtins[CVM_BITWISE] == 6);
    CHECK(!bf_fee_syscall(NULL, BF_SYS_SEND_MESSAGE_TO_L1, 5, &debit) && debit == 5770);
    CHECK(bf_fee_syscall(&vm, BF_SYS_COUNT, 0, &debit) == BF_FEE_INVALID);
}

static void errors(void)
{
    BfFeeSpec s;
    BfUsage u;
    BfBill bill, saved;
    BfVmUsage vm;
    Felt zero, full;
    Word value;
    s = prices();
    memset(&u, 0, sizeof u);
    memset(&bill, 0x12, sizeof bill);
    saved = bill;
    s.prices.l2.limb[2] = 1;
    CHECK(bf_fee_compute(&s, &u, &bill) == BF_FEE_INVALID);
    s.prices.l2.limb[2] = 0;
    s.prices.l2.limb[1] = ULONG_MAX;
    CHECK(bf_fee_compute(&s, &u, &bill) == BF_FEE_OVERFLOW);
    s.prices.l2.limb[0] = ULONG_MAX;
    CHECK(bf_fee_compute(&s, &u, &bill) == BF_FEE_OVERFLOW);
    full = s.prices.l2;
    zero = word(0);
    s = prices();
    s.max_prices.l2 = full;
    s.bounds.l2 = ULONG_MAX;
    s.bounds.data = 128;
    CHECK(bf_fee_pre(&s, &u, &full, &zero) == BF_FEE_OK);
    full.limb[0]--;
    CHECK(bf_fee_pre(&s, &u, &full, &zero) == BF_FEE_BALANCE);
    u.compiled_updates = ULONG_MAX;
    CHECK(bf_fee_compute(&s, &u, &bill) == BF_FEE_OVERFLOW);
    u.compiled_updates = 0;
    u.vm.builtins[CVM_ARENA] = ULONG_MAX;
    CHECK(bf_fee_compute(&s, &u, &bill) == BF_FEE_OVERFLOW);
    u.vm.builtins[CVM_ARENA] = 0;
    u.reverted_sierra = ULONG_MAX;
    u.sierra = 1;
    CHECK(bf_fee_compute(&s, &u, &bill) == BF_FEE_OVERFLOW);
    CHECK(!memcmp(&bill, &saved, sizeof bill));
    vm = u.vm;
    vm.steps = ULONG_MAX;
    value = 1234;
    CHECK(bf_fee_syscall(&vm, BF_SYS_STORAGE_WRITE, 0, &value) == BF_FEE_OVERFLOW);
    CHECK(bf_fee_syscall(&vm, BF_SYS_DEPLOY, ULONG_MAX, &value) == BF_FEE_OVERFLOW);
    CHECK(vm.steps == ULONG_MAX && !vm.builtins[CVM_RANGE128] && value == 1234);
}

/* Exercise both sides of historical forks, including fourth components. */
static void versions(void)
{
    static const char *const versions[] = {
        "0.13.0", "0.13.1", "0.13.1.1", "0.13.2", "0.13.2.1",
        "0.13.3", "0.13.4", "0.13.5", "0.13.6",
        "0.14.0", "0.14.1", "0.14.2", "0.14.3", "0.14.4", "0.14.5"
    };
    BfFeeSpec s;
    BfUsage u;
    BfVmUsage vm;
    BfBill before, after;
    Felt fee;
    Word i, debit;
    const BfSchedule *v;
    BfSchedule copy;
    for (i = 0; i < sizeof versions / sizeof *versions; ++i) {
        v = bf_schedule(versions[i]);
        CHECK(v && !strcmp(v->version,versions[i]));
        CHECK(bf_schedule_known(v));
        copy = *v;
        CHECK(!bf_schedule_known(&copy));
    }
    CHECK(!bf_schedule(NULL) && !bf_schedule("") && !bf_schedule("0.13.2.0"));
    CHECK(bf_current_schedule() == bf_schedule("0.14.4"));
    CHECK(!bf_schedule("0.14.6") && !bf_schedule("0.14.4 ") && !bf_schedule("0.12.0"));
    memset(&u,0,sizeof u);
    s = prices();
    CHECK(bf_fee_compute_at(NULL,&s,&u,&before) == BF_FEE_INVALID);
    CHECK(!bf_fee_os_at(bf_schedule("0.13.0"),&u,1,&vm));
    CHECK(vm.steps == 3382 && vm.builtins[CVM_PEDERSEN] == 16);
    CHECK(!bf_fee_os(&u,0,&vm) && vm.steps == 4779);
    CHECK(!bf_fee_os_at(bf_schedule("0.14.5"),&u,0,&vm) && vm.steps == 4788);
    CHECK(!bf_fee_syscall_at(bf_schedule("0.13.0"),&vm,BF_SYS_SECP256K1_NEW,0,&debit));
    CHECK(vm.holes == 40 && debit == 40350);
    CHECK(!bf_fee_syscall_at(bf_schedule("0.13.3"),NULL,BF_SYS_STORAGE_WRITE,0,&debit));
    CHECK(debit == 5000);
    u.kind = BF_FEE_DECLARE;
    u.code_bytes = 1;
    CHECK(!bf_fee_compute_at(bf_schedule("0.13.1"),&s,&u,&before));
    CHECK(!bf_fee_compute_at(bf_schedule("0.13.1.1"),&s,&u,&after));
    CHECK(before.gas.l2 == after.gas.l2 + 35000 - 1280);
    expect(&before.fee,before.gas.l2 * 13);
    u.allocated = u.storage_updates = 1;
    CHECK(!bf_fee_compute_at(bf_schedule("0.14.1"),&s,&u,&before));
    CHECK(!bf_fee_compute_at(bf_schedule("0.14.2"),&s,&u,&after));
    CHECK(before.gas.l2 + 402000 == after.gas.l2);
    expect(&after.fee,after.gas.l2 * 16 + after.gas.data * 5);
    s.mode = BF_FEE_HANDLER;
    s.tip = 0;
    after.gas.l1 = 40001;
    CHECK(!bf_fee_post_at(bf_schedule("0.13.6"),&s,&after,NULL,NULL,&fee));
    CHECK(bf_fee_post_at(bf_schedule("0.14.0"),&s,&after,NULL,NULL,&fee) == BF_FEE_BOUNDS);
}

int main(void)
{
    receipts();
    bounds();
    primitives();
    errors();
    versions();
    puts("Blockifier fees: gas vectors, DA, pre/post bounds and overflow passed");
    return 0;
}
