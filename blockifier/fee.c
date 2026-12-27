/* Fee, DA, resource bounds and OS overhead for protocol 0.14.4.
 * Source map, version pin and input conventions: fee.md. */
#include <limits.h>
#include <string.h>
#include <stdio.h>
#include "fee_internal.h"

typedef unsigned long Word;
static const Felt zero = {{0, 0, 0, 0}};
static const Felt max128 = {{ULONG_MAX, ULONG_MAX, 0, 0}};

static int add(Word *acc, Word x)
{
    if (*acc > ULONG_MAX - x)
        return 0;
    *acc += x;
    return 1;
}

static int scaled_add(Word *acc, Word x, Word factor)
{
    if (factor && x > ULONG_MAX / factor)
        return 0;
    return add(acc, x * factor);
}

static Word ceil_div(Word x, Word y)
{
    return x / y + (x % y != 0);
}

/* Calculate a rounded ratio without overflowing a full-width numerator.
 * Factors and divisors here are all compile-time fee schedule constants. */
static int ratio(Word *acc, Word x, Word n, Word d, int round_up)
{
    Word tail;
    tail = (x % d) * n;
    return scaled_add(acc, x / d, n)
        && add(acc, round_up ? ceil_div(tail, d) : tail / d);
}

static int fits(const Felt *x)
{
    return x && x->limb[2] == 0 && x->limb[3] == 0;
}

static int nonzero(const Felt *x)
{
    return (x->limb[1] | x->limb[0]) != 0;
}

static int less(const Felt *x, const Felt *y)
{
    if (x->limb[1] != y->limb[1])
        return x->limb[1] < y->limb[1];
    return x->limb[0] < y->limb[0];
}

static int prices_valid(const BfPrices *p)
{
    return fits(&p->l1) && fits(&p->l2) && fits(&p->data);
}

static int live_prices(const BfPrices *p)
{
    return prices_valid(p) && nonzero(&p->l1) && nonzero(&p->l2)
        && nonzero(&p->data);
}

/* The largest product is 64 x 128 bits. All intermediates are below
 * the Cairo prime, so these operations are ordinary integer arithmetic.
 * Check actual cost; only the committed maximum is saturating. */
static void multiply(Felt *out, const Felt *price, Word amount)
{
    Felt factor;
    if (!amount) {
        *out = zero;
        return;
    }
    factor = zero;
    factor.limb[0] = amount;
    felt_mul(out, price, &factor);
}

static int cost(const BfPrices *p, const BfGas *g, Word tip, int saturate,
                Felt *result)
{
    Felt l2_price, value, item;
    value = zero;
    value.limb[0] = tip;
    felt_add(&l2_price, &p->l2, &value);
    if (!fits(&l2_price)) {
        if (!saturate)
            return 0;
        l2_price = max128;
    }
    multiply(&value, &p->l1, g->l1);
    multiply(&item, &p->data, g->data);
    felt_add(&value, &value, &item);
    multiply(&item, &l2_price, g->l2);
    felt_add(&value, &value, &item);
    if (!fits(&value) && !saturate)
        return 0;
    *result = fits(&value) ? value : max128;
    return 1;
}

/* Old V3 L1-only bounds use ceil(data fee / L1 gas price), plus
 * ceil(L2 / 40000). Handle 128-bit values without compiler extensions. */
static int discounted(const BfPrices *p, const BfGas *g, Word *out)
{
    Felt fee, product;
    Word lo, hi, mid;
    multiply(&fee, &p->data, g->data);
    if (!fits(&fee))
        return 0;
    if (!fee.limb[1] && !p->l1.limb[1]) {
        lo = ceil_div(fee.limb[0], p->l1.limb[0]);
    } else {
        lo = 0;
        hi = ULONG_MAX;
        multiply(&product, &p->l1, hi);
        if (fits(&product) && less(&product, &fee))
            return 0;
        while (lo < hi) {
            mid = lo + (hi - lo) / 2;
            multiply(&product, &p->l1, mid);
            if (fits(&product) && less(&product, &fee))
                lo = mid + 1;
            else
                hi = mid;
        }
    }
    *out = g->l1;
    return add(out, lo) && add(out, ceil_div(g->l2, 40000));
}

/* Rows follow BfSyscall. Each row describes an OS resource vector
 * and optionally one vector per calldata word. */
typedef struct {
    Word steps, range, pedersen, bitwise, keccak, steps_arg, pedersen_arg;
} SysRow;

static const SysRow syscall_rows[] = {
    {901, 18, 0, 0, 0, 0, 0}, /* CallContract */
    {713, 19, 0, 0, 0, 0, 0}, /* DelegateCall */
    {692, 15, 0, 0, 0, 0, 0}, /* DelegateL1Handler */
    {1173, 21, 7, 0, 0, 8, 1}, /* Deploy */
    {47, 1, 0, 0, 0, 0, 0}, /* EmitEvent */
    {106, 3, 0, 0, 0, 0, 0}, /* GetBlockHash */
    {40, 0, 0, 0, 0, 0, 0}, /* GetBlockNumber */
    {38, 0, 0, 0, 0, 0, 0}, /* GetBlockTimestamp */
    {125, 2, 0, 0, 0, 0, 0}, /* GetCallerAddress */
    {75, 1, 0, 0, 0, 0, 0}, /* GetClassHashAt */
    {125, 2, 0, 0, 0, 0, 0}, /* GetContractAddress */
    {111, 2, 0, 0, 0, 0, 0}, /* GetExecutionInfo */
    {34, 0, 0, 0, 0, 0, 0}, /* GetSequencerAddress */
    {125, 2, 0, 0, 0, 0, 0}, /* GetTxInfo */
    {44, 0, 0, 0, 0, 0, 0}, /* GetTxSignature */
    {100, 0, 0, 0, 0, 0, 0}, /* Keccak */
    {223, 45, 0, 6, 1, 0, 0}, /* KeccakRound */
    {874, 18, 0, 0, 0, 0, 0}, /* LibraryCall */
    {659, 15, 0, 0, 0, 0, 0}, /* LibraryCallL1Handler */
    {1307, 20, 9, 0, 0, 8, 1}, /* MetaTxV0 */
    {92, 1, 0, 0, 0, 0, 0}, /* ReplaceClass */
    {400, 29, 0, 0, 0, 0, 0}, /* Secp256k1Add */
    {384, 30, 0, 0, 0, 0, 0}, /* Secp256k1GetPointFromX */
    {197, 11, 0, 0, 0, 0, 0}, /* Secp256k1GetXy */
    {76495, 7045, 0, 0, 0, 0, 0}, /* Secp256k1Mul */
    {445, 35, 0, 0, 0, 0, 0}, /* Secp256k1New */
    {585, 57, 0, 0, 0, 0, 0}, /* Secp256r1Add */
    {503, 44, 0, 0, 0, 0, 0}, /* Secp256r1GetPointFromX */
    {199, 11, 0, 0, 0, 0, 0}, /* Secp256r1GetXy */
    {125336, 13961, 0, 0, 0, 0, 0}, /* Secp256r1Mul */
    {564, 49, 0, 0, 0, 0, 0}, /* Secp256r1New */
    {127, 1, 0, 0, 0, 6, 0}, /* SendMessageToL1 */
    {1854, 65, 0, 1115, 0, 0, 0}, /* Sha256ProcessBlock */
    {4737, 65, 0, 3320, 0, 0, 0}, /* Sha512ProcessBlock */
    {240, 1, 0, 0, 0, 0, 0}, /* StorageRead */
    {599, 1, 0, 0, 0, 0, 0}, /* StorageWrite */
};

typedef char CheckSysRows[
    sizeof syscall_rows / sizeof syscall_rows[0] == BF_SYS_COUNT ? 1 : -1];

BfFeeStatus bf_fee_syscall(BfVmUsage *vm, BfSyscall syscall,
                           Word calldata, Word *debit)
{
    const SysRow *r;
    Word charge, steps, pedersen;
    BfVmUsage next;
    if ((unsigned)syscall >= BF_SYS_COUNT || (!vm && !debit))
        return BF_FEE_INVALID;
    r = &syscall_rows[syscall];
    charge = 100 * r->steps + 70 * r->range + 4050 * r->pedersen
        + 583 * r->bitwise + 136189 * r->keccak;
    if (syscall != BF_SYS_KECCAK_ROUND)
        charge = charge > 10000 ? charge - 10000 : 0;
    if (!scaled_add(&charge, calldata, 100 * r->steps_arg + 4050 * r->pedersen_arg))
        return BF_FEE_OVERFLOW;
    if (vm) {
        steps = r->steps;
        pedersen = r->pedersen;
        next = *vm;
        if (!scaled_add(&steps, calldata, r->steps_arg)
            || !scaled_add(&pedersen, calldata, r->pedersen_arg)
            || !add(&next.steps, steps)
            || !add(&next.builtins[CVM_RANGE128], r->range)
            || !add(&next.builtins[CVM_PEDERSEN], pedersen)
            || !add(&next.builtins[CVM_BITWISE], r->bitwise)
            || !add(&next.builtins[CVM_KECCAK], r->keccak))
            return BF_FEE_OVERFLOW;
        *vm = next;
    }
    if (debit)
        *debit = charge;
    return BF_FEE_OK;
}

/* Fee resources for execute_txs_inner and compute_os_kzg_commitment_info.
 * Calldata scaling rounds each primitive separately. */
typedef struct {
    Word steps, range, pedersen, poseidon, steps_arg, pedersen_arg, poseidon_arg;
    Word divisor;
} TxRow;
static const TxRow tx_rows[] = {
    {4779, 110,  4, 11, 11, 0, 1, 2}, /* Invoke */
    {3938,  92,  4, 15,  0, 0, 0, 1}, /* Declare */
    {4989, 113, 10, 10, 37, 2, 1, 2}, /* DeployAccount */
    {1329,  19, 11,  0, 13, 1, 0, 1}, /* L1 handler */
    {3938,  92,  4, 15,  0, 0, 0, 1}  /* Declare v0 */
};

static int overhead(BfVmUsage *vm, int kind, Word len, Word words, int blob)
{
    const TxRow *r;
    Word *b;
    r = &tx_rows[kind];
    b = vm->builtins;
    if (!add(&vm->steps, r->steps)
        || !add(&b[CVM_RANGE128], r->range)
        || !add(&b[CVM_PEDERSEN], r->pedersen)
        || !add(&b[CVM_POSEIDON], r->poseidon)
        || !ratio(&vm->steps, len, r->steps_arg, r->divisor, 1)
        || !ratio(&b[CVM_PEDERSEN], len, r->pedersen_arg, r->divisor, 1)
        || !ratio(&b[CVM_POSEIDON], len, r->poseidon_arg, r->divisor, 1))
        return 0;
    if (!blob)
        return 1;
    return scaled_add(&vm->steps, words, 113)
        && scaled_add(&b[CVM_RANGE128], words, 17)
        && scaled_add(&vm->steps, words / 10, 55)
        && add(&vm->steps, 18 * ((words % 10) / 2) + 3 * (words % 2) + 21)
        && add(&b[CVM_POSEIDON], words / 2 + 1);
}

/* Costs in hundredths of one L1 gas unit by CvmBuiltin. Arena instances
 * contribute ten steps instead. A Blake opcode is priced at ceil(3334 /
 * 40000) per instance. The maximum is taken after aggregating all frames. */
static int vm_charge(const BfVmUsage *vm, Word reverted, Word *out)
{
    static const Word rates[CVM_MUL_MOD + 1] = {
        0, 0, 4, 4, 16, 8, 8, 256, 512, 0, 512, 4, 4
    };
    unsigned i;
    Word steps, most, charge;
    steps = vm->steps;
    if (!add(&steps, vm->holes) || !add(&steps, reverted)
        || !scaled_add(&steps, vm->builtins[CVM_ARENA], 10))
        return 0;
    most = ceil_div(steps, 400);
    if (most < vm->blake)
        most = vm->blake;
    for (i = CVM_RANGE128; i <= CVM_MUL_MOD; ++i) {
        charge = 0;
        if (!ratio(&charge, vm->builtins[i], rates[i], 100, 1))
            return 0;
        if (charge > most)
            most = charge;
    }
    *out = most;
    return 1;
}

static int da_charge(BfGas *da, Word words, Word contracts, int blob)
{
    Word discount;
    memset(da, 0, sizeof *da);
    if (blob)
        return scaled_add(&da->data, words, 32);
    /* Calldata discounts for the packed updates and payer balance,
     * saturating at zero for an empty state diff. */
    discount = 240;
    if (!scaled_add(&da->l1, words, 551)
        || !scaled_add(&discount, contracts, 312))
        return 0;
    da->l1 = da->l1 > discount ? da->l1 - discount : 0;
    return 1;
}

static int archival(BfGas *gas, const BfUsage *u, int all)
{
    Word args, events;
    args = u->calldata;
    events = u->event_data;
    if (!add(&args, u->signature) || !scaled_add(&events, u->event_keys, 2))
        return 0;
    if (all)
        return scaled_add(&gas->l2, args, 5120)
            && scaled_add(&gas->l2, events, 5120)
            && scaled_add(&gas->l2, u->code_bytes, 1280)
            && scaled_add(&gas->l2, u->proof, 75000000);
    /* Deprecated mode floors each of these components independently. */
    return ratio(&gas->l1, args, 128, 1000, 0)
        && ratio(&gas->l1, events, 128, 1000, 0)
        && ratio(&gas->l1, u->code_bytes, 32, 1000, 0);
}

static int messages(BfGas *gas, const BfUsage *u)
{
    Word words, inbound;
    inbound = u->kind == BF_FEE_L1_HANDLER;
    words = u->payload_words;
    if (!scaled_add(&words, u->messages, 3)
        || (inbound && (!add(&words, 5) || !add(&words, u->calldata))))
        return 0;
    /* Starknet and SHARP memory cost, storage counters, and log events. */
    return scaled_add(&gas->l1, words, 512 + 612)
        && scaled_add(&gas->l1, u->messages, 20000 + 4 * 375 + 2 * 256)
        && scaled_add(&gas->l1, u->payload_words, 256)
        && (!inbound || (add(&gas->l1, 5000 + 5 * 375 + 3 * 256)
                        && scaled_add(&gas->l1, u->calldata, 256)));
}

static int profile(const BfFeeSpec *s, const BfUsage *u)
{
    return s && u && s->mode >= BF_FEE_ALL && s->mode <= BF_FEE_HANDLER
        && (s->blob == 0 || s->blob == 1)
        && u->kind >= BF_FEE_INVOKE && u->kind <= BF_FEE_DECLARE_V0
        && (u->kind == BF_FEE_L1_HANDLER) == (s->mode == BF_FEE_HANDLER)
        && (u->kind != BF_FEE_DECLARE_V0 || s->mode == BF_FEE_LEGACY)
        && (!u->proof || (u->proof == 1 && s->mode == BF_FEE_ALL
                          && u->kind == BF_FEE_INVOKE))
        && (s->mode < BF_FEE_LEGACY || !s->tip);
}

static int da_words(const BfUsage *u, Word *words)
{
    *words = u->class_updates;
    return scaled_add(words, u->modified_contracts, 2)
        && scaled_add(words, u->storage_updates, 2)
        && scaled_add(words, u->compiled_updates, 2);
}

BfFeeStatus bf_fee_os(const BfUsage *u, int blob, BfVmUsage *out)
{
    BfVmUsage vm;
    Word words;
    if (!out || !u || u->kind < BF_FEE_INVOKE || u->kind > BF_FEE_DECLARE_V0
        || (blob != 0 && blob != 1))
        return BF_FEE_INVALID;
    memset(&vm, 0, sizeof vm);
    if (!da_words(u, &words) || !overhead(&vm, u->kind, u->calldata, words, blob))
        return BF_FEE_OVERFLOW;
    *out = vm;
    return BF_FEE_OK;
}

BfFeeStatus bf_fee_minimum(const BfFeeSpec *s, const BfUsage *u, BfGas *out)
{
    Word words, cost_l1;
    BfVmUsage vm;
    BfGas gas;
    if (!out || !profile(s, u) || s->mode == BF_FEE_HANDLER)
        return BF_FEE_INVALID;
    words = u->kind == BF_FEE_DEPLOY_ACCOUNT ? 5 : 4;
    memset(&vm, 0, sizeof vm);
    /* gas_usage::estimate_minimal_gas_vector uses only OS step counts,
     * including KZG steps even for calldata DA. */
    if (!overhead(&vm, u->kind, u->calldata, words, 1)
        || !da_charge(&gas, words, 1, s->blob))
        return BF_FEE_OVERFLOW;
    cost_l1 = ceil_div(vm.steps, 400);
    if (s->mode == BF_FEE_ALL ? !scaled_add(&gas.l2, cost_l1, 40000)
                              : !add(&gas.l1, cost_l1))
        return BF_FEE_OVERFLOW;
    *out = gas;
    return BF_FEE_OK;
}

BfFeeStatus bf_fee_gas(const BfFeeSpec *s, const BfUsage *u, BfBill *out)
{
    BfVmUsage vm;
    BfBill bill;
    Word words, cost_l1, sierra;
    int all;
    if (!out || !profile(s, u) || u->vm.builtins[CVM_NONE]
        || (!u->messages && u->payload_words))
        return BF_FEE_INVALID;
    all = s->mode == BF_FEE_ALL || s->mode == BF_FEE_HANDLER;
    vm = u->vm;
    sierra = u->sierra;
    if (!da_words(u, &words)
        || !da_charge(&bill.da, words, u->modified_contracts, s->blob)
        || !overhead(&vm, u->kind, u->calldata, words, s->blob)
        || !vm_charge(&vm, u->reverted_steps, &cost_l1)
        || !add(&sierra, u->reverted_sierra))
        return BF_FEE_OVERFLOW;
    bill.gas = bill.da;
    bill.fee = zero;
    if (!archival(&bill.gas, u, all) || !messages(&bill.gas, u)
        || !scaled_add(&bill.gas.l2, u->allocated, 402000)
        || !(s->blob ? scaled_add(&bill.gas.data, u->allocated, 32)
                     : scaled_add(&bill.gas.l1, u->allocated, 551)))
        return BF_FEE_OVERFLOW;
    if (all) {
        if (!scaled_add(&bill.gas.l2, cost_l1, 40000)
            || !add(&bill.gas.l2, sierra))
            return BF_FEE_OVERFLOW;
    } else if (!add(&bill.gas.l1, cost_l1)
               || !add(&bill.gas.l1, ceil_div(sierra, 40000)))
        return BF_FEE_OVERFLOW;
    *out = bill;
    return BF_FEE_OK;
}

BfFeeStatus bf_fee_compute(const BfFeeSpec *s, const BfUsage *u, BfBill *out)
{
    BfBill bill;
    BfFeeStatus rc;
    if (!out || !s || !live_prices(&s->prices))
        return BF_FEE_INVALID;
    rc = bf_fee_gas(s, u, &bill);
    if (rc != BF_FEE_OK)
        return rc;
    if (u->kind != BF_FEE_DECLARE_V0 && u->kind != BF_FEE_L1_HANDLER
        && !cost(&s->prices, &bill.gas, s->tip, 0, &bill.fee))
        return BF_FEE_OVERFLOW;
    *out = bill;
    return BF_FEE_OK;
}

static int covers(const Felt *low, const Felt *high, const Felt *fee)
{
    return nonzero(high) || !less(low, fee);
}

static int within(const BfGas *g, const BfGas *bounds)
{
    return g->l1 <= bounds->l1 && g->l2 <= bounds->l2 && g->data <= bounds->data;
}

BfFeeStatus bf_fee_pre(const BfFeeSpec *s, const BfUsage *u,
                       const Felt *low, const Felt *high)
{
    BfGas minimum, committed;
    BfFeeStatus rc;
    Felt limit, amount;
    Word l1;
    if (!s || !live_prices(&s->prices) || !fits(low) || !fits(high)
        || !fits(&s->max_fee) || !prices_valid(&s->max_prices))
        return BF_FEE_INVALID;
    rc = bf_fee_minimum(s, u, &minimum);
    if (rc != BF_FEE_OK)
        return rc;
    if (s->mode == BF_FEE_LEGACY) {
        if (!cost(&s->prices, &minimum, 0, 0, &amount))
            return BF_FEE_OVERFLOW;
        limit = s->max_fee;
        if (less(&limit, &amount))
            return BF_FEE_BOUNDS;
    } else {
        committed = s->bounds;
        if (s->mode == BF_FEE_L1) {
            if (!discounted(&s->prices, &minimum, &l1))
                return BF_FEE_OVERFLOW;
            if (l1 > committed.l1)
                return BF_FEE_BOUNDS;
            committed.data = committed.l2 = 0;
        } else {
            if (!within(&minimum, &committed))
                return BF_FEE_BOUNDS;
            if (less(&s->max_prices.l2, &s->prices.l2)
                || less(&s->max_prices.data, &s->prices.data))
                return BF_FEE_PRICE;
        }
        if (less(&s->max_prices.l1, &s->prices.l1))
            return BF_FEE_PRICE;
        /* Resource cap prices exclude tip. Committed L2 cost includes it. */
        cost(&s->max_prices, &committed, s->tip, 1, &limit);
    }
    return covers(low, high, &limit) ? BF_FEE_OK : BF_FEE_BALANCE;
}

static const BfGas handler_bounds = {40000, 100000000, 20000};

BfFeeStatus bf_fee_post(const BfFeeSpec *s, const BfBill *bill,
                        const Felt *low, const Felt *high, Felt *recommended)
{
    BfGas clipped;
    BfFeeStatus status;
    Felt fee;
    Word l1;
    if (!s || !bill || !recommended || !fits(&bill->fee) || !fits(&s->max_fee)
        || !live_prices(&s->prices) || s->mode < BF_FEE_ALL
        || s->mode > BF_FEE_HANDLER || ((low || high) && (!fits(low) || !fits(high))))
        return BF_FEE_INVALID;
    status = BF_FEE_OK;
    fee = bill->fee;
    if (s->mode == BF_FEE_HANDLER) {
        *recommended = zero;
        return within(&bill->gas, &handler_bounds) ? BF_FEE_OK : BF_FEE_BOUNDS;
    }
    if (s->mode == BF_FEE_LEGACY) {
        if (less(&s->max_fee, &fee)) {
            fee = s->max_fee;
            status = BF_FEE_BOUNDS;
        }
    } else {
        clipped = s->bounds;
        if (s->mode == BF_FEE_L1) {
            if (!discounted(&s->prices, &bill->gas, &l1))
                return BF_FEE_OVERFLOW;
            if (l1 > s->bounds.l1) {
                clipped.l2 = clipped.data = 0;
                status = BF_FEE_BOUNDS;
            }
        } else if (!within(&bill->gas, &s->bounds)) {
            if (bill->gas.l1 < clipped.l1)
                clipped.l1 = bill->gas.l1;
            if (bill->gas.l2 < clipped.l2)
                clipped.l2 = bill->gas.l2;
            if (bill->gas.data < clipped.data)
                clipped.data = bill->gas.data;
            status = BF_FEE_BOUNDS;
        }
        if (status == BF_FEE_BOUNDS && !cost(&s->prices, &clipped, s->tip, 0, &fee))
            return BF_FEE_OVERFLOW;
    }
    if (status == BF_FEE_OK && low && !covers(low, high, &fee))
        status = BF_FEE_BALANCE;
    *recommended = fee;
    return status;
}

/* The largest fee or half of a balance is 2^128-1 (39 digits). Divide
 * four base-2^32 digits by ten without wider-than-word operations. */
static const char *decimal(char buf[40], Felt x)
{
    Word carry, part, shift;
    int i, pos = 39;
    buf[pos] = 0;
    do {
        carry = 0;
        for (i = 3; i >= 0; --i) {
            shift = i%2*32;
            part = (carry << 32) | ((x.limb[i/2] >> shift) & 0xffffffffUL);
            x.limb[i/2] &= ~(0xffffffffUL << shift);
            x.limb[i/2] |= (part/10) << shift;
            carry = part%10;
        }
        buf[--pos] = (char)('0'+carry);
    } while (nonzero(&x));
    return buf+pos;
}

/* FeeCheckError in Blockifier's fee/fee_checks.rs. Each fixed template
 * fits 256 bytes with at most three 39-digit amounts. The first excess
 * wins, in resource order. Discounts use exactly the same rounding as
 * the bound check. */
size_t bf_fee_post_text(char out[256], BfFeeStatus status, const BfFeeSpec *s,
                        const BfBill *bill, const Felt *low, const Felt *high)
{
    char a[40], b[40], c[40];
    BfGas gas, cap;
    const char *name;
    Word maximum, actual;
    if (status == BF_FEE_BALANCE && low && high)
        return (size_t)sprintf(out,"Insufficient fee token balance. Fee: %s, balance: low/high %s/%s.",
                               decimal(a,bill->fee),decimal(b,*low),decimal(c,*high));
    if (status != BF_FEE_BOUNDS) return 0;
    if (s->mode == BF_FEE_LEGACY)
        return (size_t)sprintf(out,"Insufficient max fee: max fee: %s, actual fee: %s.",
                               decimal(a,s->max_fee),decimal(b,bill->fee));
    gas = bill->gas;
    cap = s->mode == BF_FEE_HANDLER ? handler_bounds : s->bounds;
    if (s->mode == BF_FEE_L1 && !discounted(&s->prices,&bill->gas,&gas.l1)) return 0;
    if (gas.l1 > cap.l1) {
        name = "L1Gas";
        maximum = cap.l1;
        actual = gas.l1;
    } else if (gas.l2 > cap.l2) {
        name = "L2Gas";
        maximum = cap.l2;
        actual = gas.l2;
    } else if (gas.data > cap.data) {
        name = "L1DataGas";
        maximum = cap.data;
        actual = gas.data;
    } else return 0;
    return (size_t)sprintf(out,"Insufficient max %s: max amount: %lu, actual used: %lu.",
                           name,maximum,actual);
}
