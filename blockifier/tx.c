/* Transaction hash and ABI rules from starknet_api. See tx.md for sources. */
#include "hash_internal.h"
#include "keccak.h"
#include "poseidon.h"
#include <string.h>

static const Felt zero = {{0, 0, 0, 0}};
static const Felt one = {{1, 0, 0, 0}};

static int equal(const Felt *a, const Felt *b)
{
    return memcmp(a->limb, b->limb, sizeof a->limb) == 0;
}

static int u128(const Felt *f)
{
    return !(f->limb[2] | f->limb[3]);
}

static int address(const Felt *f)
{
    return f && !(f->limb[3] >> 59);
}

static int valid_array(const Felt *data, size_t n)
{
    size_t i;
    if ((n && !data) || n > LONG_MAX / sizeof *data)
        return 0;
    for (i = 0; i < n; ++i)
        if (!felt_valid(data + i))
            return 0;
    return 1;
}

/* A field element is smaller than twice (2^251 - 256). */
static void reduce_address(Felt *f)
{
    static const Felt limit = {{
        0xffffffffffffff00UL, ULONG_MAX, ULONG_MAX, 0x07ffffffffffffffUL
    }};
    int i;
    for (i = 3; i >= 0; --i) {
        if (f->limb[i] < limit.limb[i])
            return;
        if (f->limb[i] > limit.limb[i])
            break;
    }
    felt_sub(f, f, &limit);
}

/* Fixed protocol strings of at most 31 bytes. */
static Felt short_string(const char *s)
{
    size_t i, n;
    Felt f;
    f = zero;
    n = strlen(s);
    for (i = 0; i < n; ++i)
        f.limb[i/8] |= (unsigned long)(unsigned char)s[n-1-i] << (8 * (i%8));
    return f;
}

static void absorb_byte(Felt s[8], size_t i, unsigned long b)
{
    s[i/25].limb[i%25/8] ^= b << (8 * (i%25%8));
}

int bf_selector(Felt *out, const char *name)
{
    Felt s[8], result;
    size_t i;
    unsigned long b;
    if (!out || !name)
        return 0;
    if (!strcmp(name, "__default__") || !strcmp(name, "__l1_default__")) {
        *out = zero;
        return 1;
    }
    memset(s, 0, sizeof s);
    i = 0;
    while (*name) {
        absorb_byte(s, i++, (unsigned char)*name++);
        if (i == 136) {
            if (!cvm_keccak(s, s))
                return 0;
            i = 0;
        }
    }
    absorb_byte(s, i, 1);
    absorb_byte(s, 135, 128);
    if (!cvm_keccak(s, s))
        return 0;
    result = zero;
    for (i = 0; i < 32; ++i) {
        b = s[i/25].limb[i%25/8] >> (8 * (i%25%8));
        result.limb[3-i/8] |= (b & 255) << (8 * (7-i%8));
    }
    result.limb[3] &= 0x03ffffffffffffffUL;
    *out = result;
    return 1;
}

int bf_balance_key(Felt *out, const Felt *account, const CvmPedersenTable *table)
{
    Felt pair[2], key;
    if (!out || !address(account) || !bf_selector(pair, "ERC20_balances"))
        return 0;
    pair[1] = *account;
    if (!cvm_pedersen_fast(&key, pair, table))
        return 0;
    reduce_address(&key);
    *out = key;
    return 1;
}

/* Hash two spans as one. DeployAccountV1 prefixes its constructor args
 * with the class hash and salt, without an intervening length. */
static int pedersen(Felt *out, const Felt *prefix, size_t n,
                    const Felt *data, size_t len, const CvmPedersenTable *table)
{
    Felt pair[2];
    size_t i;
    pair[0] = zero;
    for (i = 0; i < n + len; ++i) {
        pair[1] = i < n ? prefix[i] : data[i-n];
        if (!cvm_pedersen_fast(pair, pair, table))
            return 0;
    }
    pair[1] = zero;
    pair[1].limb[0] = i;
    return cvm_pedersen_fast(out, pair, table);
}

int bf_cached_key(BfHashCache *cache, Felt *out, const Felt *account,
                  const CvmPedersenTable *table)
{
    BfBalanceKey *entry;
    Felt key;
    if (!cache) return bf_balance_key(out,account,table);
    entry = cache->balances + ((account->limb[0] ^ account->limb[2]) & 127);
    if (!entry->used || !equal(&entry->sender,account)) {
        if (!bf_balance_key(&key,account,table)) return 0;
        entry->key = key;
        entry->sender = *account;
        entry->used = 1;
    }
    *out = entry->key;
    return 1;
}

static int permute(BfHashCache *cache, Felt s[3])
{
    BfPermutation *entry;
    unsigned long key;
    if (!cache) return cvm_poseidon(s,s);
    key = s[0].limb[0] ^ s[1].limb[0]*257UL ^ s[2].limb[0];
    key ^= s[0].limb[3] ^ s[1].limb[3] ^ s[2].limb[3];
    entry = cache->permutations + ((key ^ (key>>32) ^ (key>>16)) & 255);
    if (entry->used && !memcmp(entry->in,s,sizeof entry->in)) {
        memcpy(s,entry->out,sizeof entry->out);
        return 1;
    }
    entry->used = 0;
    memcpy(entry->in,s,sizeof entry->in);
    if (!cvm_poseidon(s,s)) return 0;
    memcpy(entry->out,s,sizeof entry->out);
    entry->used = 1;
    return 1;
}

static int poseidon(BfHashCache *cache, Felt *out, const Felt *data, size_t len)
{
    Felt s[3];
    size_t i;
    memset(s, 0, sizeof s);
    for (i = 0; i + 1 < len; i += 2) {
        felt_add(s, s, data + i);
        felt_add(s + 1, s + 1, data + i + 1);
        if (!permute(cache,s))
            return 0;
    }
    if (len & 1)
        felt_add(s, s, data + i);
    felt_add(s + (len & 1), s + (len & 1), &one);
    if (!permute(cache,s))
        return 0;
    *out = s[0];
    return 1;
}

int bf_contract_address(Felt *out, const Felt *deployer, const Felt *salt,
                        const Felt *class_hash, const Felt *args, size_t count,
                        const CvmPedersenTable *table)
{
    Felt chain[5], result;
    if (!out || !address(deployer) || !salt || !felt_valid(salt) ||
        !class_hash || !felt_valid(class_hash) || !valid_array(args, count))
        return 0;
    chain[0] = short_string("STARKNET_CONTRACT_ADDRESS");
    chain[1] = *deployer;
    chain[2] = *salt;
    chain[3] = *class_hash;
    if (!pedersen(chain + 4, NULL, 0, args, count, table) ||
        !pedersen(&result, NULL, 0, chain, 5, table))
        return 0;
    reduce_address(&result);
    *out = result;
    return 1;
}

int bf_tx_fee_mode(const BfTx *tx)
{
    if (!tx)
        return -1;
    if (tx->kind == BF_L1_HANDLER)
        return BF_FEE_HANDLER;
    if (tx->version != 3)
        return BF_FEE_LEGACY;
    return tx->l1_only ? BF_FEE_L1 : BF_FEE_ALL;
}

static int valid_fee(const BfTx *t)
{
    if (!u128(&t->max_fee) || !u128(&t->paid_fee_on_l1) ||
        !u128(&t->max_prices.l1) || !u128(&t->max_prices.l2) ||
        !u128(&t->max_prices.data))
        return 0;
    if (t->kind != BF_L1_HANDLER && !equal(&t->paid_fee_on_l1, &zero))
        return 0;
    if ((t->version == 3 || t->kind == BF_DEPLOY || t->kind == BF_L1_HANDLER)
        && !equal(&t->max_fee, &zero))
        return 0;
    if (t->version != 3 && (t->l1_only || t->tip || t->bounds.l1 ||
        !equal(&t->max_prices.l1, &zero) || t->nonce_da_mode || t->fee_da_mode ||
        t->paymaster_data_len || t->account_deployment_data_len || t->proof_facts_len))
        return 0;
    if ((t->version != 3 || t->l1_only) &&
        (t->bounds.l2 || t->bounds.data ||
         !equal(&t->max_prices.l2, &zero) || !equal(&t->max_prices.data, &zero)))
        return 0;
    return t->l1_only <= 1 && t->nonce_da_mode <= 1 && t->fee_da_mode <= 1;
}

int bf_tx_valid(const BfTx *t)
{
    int deployment;
    if (!t || t->version > 3 || t->query > 1 || !address(&t->sender) ||
        !felt_valid(&t->nonce) || !felt_valid(&t->selector) ||
        !felt_valid(&t->class_hash) || !felt_valid(&t->compiled_class_hash) ||
        !felt_valid(&t->salt) || !valid_fee(t))
        return 0;
    switch (t->kind) {
    case BF_DECLARE:
        if (t->calldata_len)
            return 0;
        break;
    case BF_INVOKE:
        if (t->version == 2)
            return 0;
        break;
    case BF_DEPLOY_ACCOUNT:
        if ((t->version != 1 && t->version != 3) || t->account_deployment_data_len)
            return 0;
        break;
    case BF_L1_HANDLER:
        if (t->query || t->version || t->signature_len || !t->calldata_len)
            return 0;
        break;
    case BF_DEPLOY:
        if (t->version || t->signature_len)
            return 0;
        break;
    default:
        return 0;
    }
    deployment = t->kind == BF_DEPLOY || t->kind == BF_DEPLOY_ACCOUNT;
    if ((!deployment && !equal(&t->salt, &zero)) ||
        (!deployment && t->kind != BF_DECLARE && !equal(&t->class_hash, &zero)) ||
        ((t->kind != BF_DECLARE || t->version < 2) && !equal(&t->compiled_class_hash, &zero)) ||
        (t->kind != BF_INVOKE && t->proof_facts_len) ||
        (t->version == 0 && t->kind != BF_L1_HANDLER && !equal(&t->nonce, &zero)) ||
        (t->kind != BF_L1_HANDLER && !(t->kind == BF_INVOKE && !t->version)
         && !equal(&t->selector, &zero)))
        return 0;
    if (!valid_array(t->calldata, t->calldata_len) ||
        !valid_array(t->signature, t->signature_len) ||
        !valid_array(t->paymaster_data, t->paymaster_data_len) ||
        !valid_array(t->account_deployment_data, t->account_deployment_data_len) ||
        !valid_array(t->proof_facts, t->proof_facts_len))
        return 0;
    return t->kind != BF_L1_HANDLER ||
           (!t->calldata[0].limb[3] && !(t->calldata[0].limb[2] >> 32));
}

static Felt resource(const char *name, unsigned long amount, Felt price)
{
    Felt label;
    label = short_string(name);
    price.limb[2] = amount;
    price.limb[3] = label.limb[0];
    return price;
}

static int hash_v3(BfHashCache *cache, Felt *out, const BfTx *t, Felt chain[11], const Felt *id)
{
    Felt costs[4];
    size_t n;
    costs[0] = zero;
    costs[0].limb[0] = t->tip;
    costs[1] = resource("L1_GAS", t->bounds.l1, t->max_prices.l1);
    costs[2] = resource("L2_GAS", t->bounds.l2, t->max_prices.l2);
    costs[3] = resource("L1_DATA", t->bounds.data, t->max_prices.data);
    if (!poseidon(cache, chain + 3, costs, t->l1_only ? 3 : 4) ||
        !poseidon(cache, chain + 4, t->paymaster_data, t->paymaster_data_len))
        return 0;
    chain[5] = *id;
    chain[6] = t->nonce;
    chain[7] = zero;
    chain[7].limb[0] = (t->nonce_da_mode << 32) | t->fee_da_mode;
    n = 8;
    if (t->kind != BF_DEPLOY_ACCOUNT &&
        !poseidon(cache, chain + n++, t->account_deployment_data, t->account_deployment_data_len))
        return 0;
    if (t->kind != BF_DECLARE && !poseidon(cache, chain + n++, t->calldata, t->calldata_len))
        return 0;
    if (t->kind != BF_INVOKE) {
        chain[n++] = t->class_hash;
        chain[n++] = t->kind == BF_DECLARE ? t->compiled_class_hash : t->salt;
    } else if (t->proof_facts_len && !poseidon(cache, chain + n++, t->proof_facts, t->proof_facts_len)) {
        return 0;
    }
    return poseidon(cache, out, chain, n);
}

static int hash_legacy(Felt *out, const BfTx *t, Felt chain[11],
                       const Felt *id, const CvmPedersenTable *table)
{
    Felt prefix[2];
    size_t n;
    chain[3] = t->selector;
    if (t->kind == BF_DEPLOY && !bf_selector(chain + 3, "constructor"))
        return 0;
    prefix[0] = t->class_hash;
    prefix[1] = t->salt;
    n = 0;
    if (t->kind == BF_DEPLOY_ACCOUNT)
        n = 2;
    else if (t->kind == BF_DECLARE && t->version)
        n = 1;
    if (!pedersen(chain + 4, prefix, n, t->calldata, t->calldata_len, table))
        return 0;
    chain[5] = t->max_fee;
    chain[6] = *id;
    n = 7;
    if (t->kind == BF_DECLARE && !t->version)
        chain[n++] = t->class_hash;
    else if (t->kind == BF_L1_HANDLER || t->version)
        chain[n++] = t->nonce;
    if (t->version == 2)
        chain[n++] = t->compiled_class_hash;
    return pedersen(out, NULL, 0, chain, n, table);
}

int bf_tx_hash(Felt *out, const BfTx *t, const Felt *id, const CvmPedersenTable *table)
{
    return bf_cached_hash(NULL,out,t,id,table);
}

int bf_cached_hash(BfHashCache *cache, Felt *out, const BfTx *t, const Felt *id,
                   const CvmPedersenTable *table)
{
    static const char *const names[] = {
        "", "invoke", "declare", "deploy_account", "l1_handler", "deploy"
    };
    Felt chain[11], derived, result;
    int ok;
    if (!out || !id || !felt_valid(id) || !bf_tx_valid(t))
        return 0;
    if (t->kind == BF_DEPLOY_ACCOUNT || t->kind == BF_DEPLOY) {
        if (!bf_contract_address(&derived, &zero, &t->salt, &t->class_hash,
                                 t->calldata, t->calldata_len, table) ||
            !equal(&derived, &t->sender))
            return 0;
    }
    chain[0] = short_string(names[t->kind]);
    chain[1] = zero;
    chain[1].limb[0] = t->version;
    chain[1].limb[2] = t->query;
    chain[2] = t->sender;
    if (t->version == 3)
        ok = hash_v3(cache, &result, t, chain, id);
    else
        ok = hash_legacy(&result, t, chain, id, table);
    if (!ok)
        return 0;
    *out = result;
    return 1;
}

int bf_tx_matches_archive(const Felt *expected, const BfTx *t, const Felt *id,
                          unsigned long block, const CvmPedersenTable *table)
{
    Felt chain[6], hash, mainnet;
    if (!expected || !felt_valid(expected) || !bf_tx_hash(&hash, t, id, table))
        return 0;
    if (equal(expected, &hash))
        return 1;
    mainnet = short_string("SN_MAIN");
    if (t->version || (equal(&mainnet, id) && block > 1470) ||
        (t->kind != BF_DEPLOY && t->kind != BF_INVOKE && t->kind != BF_L1_HANDLER))
        return 0;
    chain[0] = short_string(t->kind == BF_DEPLOY ? "deploy" : "invoke");
    chain[1] = t->sender;
    chain[2] = t->selector;
    if (t->kind == BF_DEPLOY && !bf_selector(chain + 2, "constructor"))
        return 0;
    if (!pedersen(chain + 3, NULL, 0, t->calldata, t->calldata_len, table))
        return 0;
    chain[4] = *id;
    if (!pedersen(&hash, NULL, 0, chain, 5, table))
        return 0;
    if (equal(&hash, expected))
        return 1;
    if (t->kind != BF_L1_HANDLER)
        return 0;
    chain[0] = short_string("l1_handler");
    chain[5] = t->nonce;
    return pedersen(&hash, NULL, 0, chain, 6, table) && equal(&hash, expected);
}
