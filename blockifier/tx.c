/* Transaction hash and ABI rules from starknet_api. See tx.md for sources. */
#include "hash_internal.h"
#include "curve.h"
#include "permute.h"
#include <openssl/evp.h>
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

int bf_selector(Felt *out, const char *name)
{
    unsigned long s[25];
    Felt result;
    size_t i;
    if (!out || !name)
        return 0;
    if (!strcmp(name, "__default__") || !strcmp(name, "__l1_default__")) {
        *out = zero;
        return 1;
    }
    memset(s, 0, sizeof s);
    i = 0;
    while (*name) {
        s[i/8] ^= (unsigned long)(unsigned char)*name++ << (8 * (i%8));
        if (++i == 136) {
            bf_keccak_f(s);
            i = 0;
        }
    }
    s[i/8] ^= 1UL << (8 * (i%8));
    s[16] ^= 1UL << 63;
    bf_keccak_f(s);
    result = zero;
    for (i = 0; i < 32; ++i)
        result.limb[3-i/8] |= (s[i/8] >> (8 * (i%8)) & 255) << (8 * (7-i%8));
    result.limb[3] &= 0x03ffffffffffffffUL;
    *out = result;
    return 1;
}

/* Repeated calldata chains occur in deployment addresses and in the
 * alternative historical hash forms. Store pairs by value since out can
 * alias in[0]. Insertion follows a successful call of the public VM API.
 * Clock wrap can turn an entry into a miss. Hits always check both words. */
static int pair_hash(BfHashCache *cache, Felt *out, const Felt in[2])
{
    BfPedersen *set, *entry;
    Felt value;
    unsigned long key;
    size_t i;
    if (!cache || !cache->engine) return cvm_pedersen(out,in);
    key = in[0].limb[0] ^ in[1].limb[0] ^ in[0].limb[3] ^ in[1].limb[3];
    set = cache->pairs[(key ^ (key>>32) ^ (key>>16)) % BF_PAIR_SETS];
    entry = set;
    for (i = 0; i < BF_HASH_WAYS; ++i) {
        if (set[i].age && !memcmp(set[i].in,in,sizeof set[i].in)) {
            set[i].age = ++cache->clock;
            *out = set[i].out;
            return 1;
        }
        if (set[i].age < entry->age) entry = set+i;
    }
    if (!cvm_engine_pedersen(cache->engine,&value,in)) return 0;
    memcpy(entry->in,in,sizeof entry->in);
    entry->out = value;
    entry->age = ++cache->clock;
    *out = value;
    return 1;
}

static int balance_key(BfHashCache *cache, Felt *out, const Felt *account)
{
    Felt pair[2], key;
    if (!out || !address(account) || !bf_selector(pair, "ERC20_balances"))
        return 0;
    pair[1] = *account;
    if (!pair_hash(cache,&key,pair))
        return 0;
    reduce_address(&key);
    *out = key;
    return 1;
}

int bf_balance_key(Felt *out, const Felt *account)
{
    return balance_key(NULL,out,account);
}

/* Hash two spans as one. DeployAccountV1 prefixes its constructor args
 * with the class hash and salt, without an intervening length. */
static int pedersen(BfHashCache *cache, Felt *out, const Felt *prefix, size_t n,
                    const Felt *data, size_t len)
{
    Felt pair[2];
    size_t i;
    pair[0] = zero;
    for (i = 0; i < n + len; ++i) {
        pair[1] = i < n ? prefix[i] : data[i-n];
        if (!pair_hash(cache,pair,pair))
            return 0;
    }
    pair[1] = zero;
    pair[1].limb[0] = i;
    return pair_hash(cache,out,pair);
}

int bf_cached_key(BfHashCache *cache, Felt *out, const Felt *account)
{
    BfBalanceKey *entry;
    Felt key;
    if (!cache) return bf_balance_key(out,account);
    if (!out || !address(account)) return 0;
    entry = cache->balances + ((account->limb[0] ^ account->limb[2]) & 127);
    if (!entry->used || !equal(&entry->sender,account)) {
        if (!balance_key(cache,&key,account)) return 0;
        entry->key = key;
        entry->sender = *account;
        entry->used = 1;
    }
    *out = entry->key;
    return 1;
}

/* Keep the first two absorptions apart from the rest. Large calldata
 * would otherwise evict shared prefixes of calls and fee bounds. Include
 * the resource amount in the index. Only a full state match is a hit. */
static BfPermutation *permutation_slot(BfHashCache *cache, const Felt s[3], size_t offset,
                                       int *hit)
{
    BfPermutation *set, *entry;
    unsigned long key;
    size_t i;
    key = s[0].limb[0] ^ s[1].limb[0]*257UL ^ s[2].limb[0];
    key ^= s[0].limb[3] ^ s[1].limb[3] ^ s[2].limb[3];
    key ^= s[0].limb[2]*41UL ^ s[1].limb[2];
    key ^= (key>>32) ^ (key>>16);
    set = cache->permutations[offset < 4 ? key % BF_PREFIX_SETS :
                              BF_PREFIX_SETS + key % BF_SUFFIX_SETS];
    entry = set;
    for (i = 0; i < BF_HASH_WAYS; ++i) {
        if (set[i].age && !memcmp(set[i].in,s,sizeof set[i].in)) {
            *hit = 1;
            return set+i;
        }
        if (set[i].age < entry->age) entry = set+i;
    }
    *hit = 0;
    return entry;
}

static void permute(BfHashCache *cache, Felt s[3], size_t offset)
{
    BfPermutation *entry;
    int hit;
    if (!cache) {
        bf_poseidon(s);
        return;
    }
    entry = permutation_slot(cache,s,offset,&hit);
    if (hit) {
        memcpy(s,entry->out,sizeof entry->out);
    } else {
        memcpy(entry->in,s,sizeof entry->in);
        bf_poseidon(s);
        memcpy(entry->out,s,sizeof entry->out);
    }
    entry->age = ++cache->clock;
}

/* OsChainInfo::compute_virtual_os_config_hash. The V4 encoding uses
 * most-significant word first, little-endian bytes within each word.
 * A felt below 2^63 takes two words. Others use eight with a marker. */
int bf_virtual_config(BfHashCache *cache, Felt *out, const Felt *id,
                      const Felt *strk, int version4)
{
    static const Felt radix = {{0,1,0,0}};
    unsigned char data[96], digest[32];
    unsigned int size;
    unsigned long word;
    size_t n, i, j, words;
    Felt input[3], x, limb;
    input[0] = short_string(version4 ? "StarknetOsConfig4" : "StarknetOsConfig3");
    input[1] = *id;
    input[2] = *strk;
    if (!version4) return pedersen(cache,out,NULL,0,input,3);
    n = 0;
    for (i = 0; i < 3; ++i) {
        x = input[i];
        words = (x.limb[3] | x.limb[2] | x.limb[1] | (x.limb[0] >> 63)) ? 8 : 2;
        for (j = words; j > 0; --j) {
            word = x.limb[(j-1)/2] >> (32*((j-1)%2));
            if (j == 8) word |= 0x80000000UL;
            data[n++] = (unsigned char)word;
            data[n++] = (unsigned char)(word >> 8);
            data[n++] = (unsigned char)(word >> 16);
            data[n++] = (unsigned char)(word >> 24);
        }
    }
    if (!EVP_Digest(data,n,digest,&size,EVP_blake2s256(),NULL) || size != 32) return 0;
    /* Reduce the full little-endian digest. Each limb fits in a felt. */
    x = limb = zero;
    for (i = sizeof digest; i; i -= 8) {
        limb.limb[0] = 0;
        for (j = 0; j < 8; ++j)
            limb.limb[0] = (limb.limb[0] << 8) | digest[i-j-1];
        felt_mul(&x,&x,&radix);
        felt_add(&x,&x,&limb);
    }
    *out = x;
    return 1;
}

static Felt poseidon(BfHashCache *cache, const Felt *data, size_t len)
{
    Felt s[3];
    size_t i;
    /* Inputs have passed valid_preimage. The first absorption has a
     * zero state, so a pair is a copy. Keep the uncached path as a
     * straightforward reference, including odd and empty padding. */
    if (cache && !len && cache->have_empty) return cache->empty;
    memset(s, 0, sizeof s);
    i = 0;
    if (cache && len >= 2) {
        s[0] = data[0];
        s[1] = data[1];
        permute(cache,s,0);
        i = 2;
    }
    for (; i + 1 < len; i += 2) {
        felt_add(s, s, data + i);
        felt_add(s + 1, s + 1, data + i + 1);
        permute(cache,s,i);
    }
    if (len & 1)
        felt_add(s, s, data + i);
    felt_add(s + (len & 1), s + (len & 1), &one);
    permute(cache,s,i);
    if (cache && !len) {
        cache->empty = s[0];
        cache->have_empty = 1;
    }
    return s[0];
}

int bf_contract_address(Felt *out, const Felt *deployer, const Felt *salt,
                        const Felt *class_hash, const Felt *args, size_t count)
{
    return bf_cached_address(NULL,out,deployer,salt,class_hash,args,count);
}

int bf_cached_address(BfHashCache *cache, Felt *out, const Felt *deployer, const Felt *salt,
                      const Felt *class_hash, const Felt *args, size_t count)
{
    Felt chain[5], result;
    if (!out || !address(deployer) || !salt || !felt_valid(salt) ||
        !class_hash || !felt_valid(class_hash) || !valid_array(args, count))
        return 0;
    chain[0] = short_string("STARKNET_CONTRACT_ADDRESS");
    chain[1] = *deployer;
    chain[2] = *salt;
    chain[3] = *class_hash;
    if (!pedersen(cache, chain + 4, NULL, 0, args, count) ||
        !pedersen(cache, &result, NULL, 0, chain, 5))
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

static void fee_words(Felt costs[4], const BfTx *t)
{
    costs[0] = zero;
    costs[0].limb[0] = t->tip;
    costs[1] = resource("L1_GAS", t->bounds.l1, t->max_prices.l1);
    costs[2] = resource("L2_GAS", t->bounds.l2, t->max_prices.l2);
    costs[3] = resource("L1_DATA", t->bounds.data, t->max_prices.data);
}

static Felt hash_v3(BfHashCache *cache, const BfTx *t, Felt chain[11], const Felt *id)
{
    Felt costs[4];
    size_t n;
    fee_words(costs,t);
    /* Repeated fee policies otherwise probe the permutation table
     * three times. The two encodings differ even with zero prices. */
    n = t->l1_only ? 3 : 4;
    if (cache && cache->cost_len == n && !memcmp(cache->costs,costs,n*sizeof *costs))
        chain[3] = cache->cost_hash;
    else {
        chain[3] = poseidon(cache, costs, n);
        if (cache) {
            memcpy(cache->costs,costs,n*sizeof *costs);
            cache->cost_hash = chain[3];
            cache->cost_len = n;
        }
    }
    chain[4] = poseidon(cache, t->paymaster_data, t->paymaster_data_len);
    chain[5] = *id;
    chain[6] = t->nonce;
    chain[7] = zero;
    chain[7].limb[0] = (t->nonce_da_mode << 32) | t->fee_da_mode;
    n = 8;
    if (t->kind != BF_DEPLOY_ACCOUNT)
        chain[n++] = poseidon(cache, t->account_deployment_data, t->account_deployment_data_len);
    if (t->kind != BF_DECLARE)
        chain[n++] = poseidon(cache, t->calldata, t->calldata_len);
    if (t->kind != BF_INVOKE) {
        chain[n++] = t->class_hash;
        chain[n++] = t->kind == BF_DECLARE ? t->compiled_class_hash : t->salt;
    } else if (t->proof_facts_len) {
        chain[n++] = poseidon(cache, t->proof_facts, t->proof_facts_len);
    }
    return poseidon(cache, chain, n);
}

/* Current account payload envelope. Archive hashing and replay retain
 * support for old bounds and version-specific fields. */
int bf_candidate_shape(const BfTx *t)
{
    const unsigned long *a;
    a = t->sender.limb;
    if (t->version != 3 || t->kind == BF_L1_HANDLER || t->l1_only ||
        t->nonce_da_mode || t->fee_da_mode || t->paymaster_data_len ||
        t->account_deployment_data_len) return 0;
    if (t->kind != BF_INVOKE && t->kind != BF_DECLARE) return 1;
    /* ContractAddress::validate, 2 <= sender < 2^251 - 256. */
    if (!(a[1] | a[2] | a[3]) && a[0] < 2) return 0;
    return a[3] < 0x07ffffffffffffffUL ||
           (a[3] == 0x07ffffffffffffffUL &&
            (a[2] != ULONG_MAX || a[1] != ULONG_MAX || a[0] < ULONG_MAX-255UL));
}

/* The scalar hash_v3 above is the independent schedule. A batch groups
 * only misses of the same permutation. Each sponge still absorbs its own
 * pairs in order, followed by exactly one padded pair. */
typedef struct {
    Felt state[3];
    const Felt *words;
    size_t len, pos;
    Felt *out;
} Sponge;

static void begin_hash(Sponge *job, const Felt *words, size_t len, Felt *out)
{
    memset(job->state,0,sizeof job->state);
    job->words = words;
    job->len = len;
    job->pos = 0;
    job->out = out;
}

/* Stop just before the next missing permutation. A NULL out marks a
 * completed job. pos is at most len+2, also for zero-length input. */
static int next_miss(BfHashCache *cache, Sponge *job, int outer)
{
    BfPermutation *entry;
    const Felt *a, *b;
    Felt *s;
    size_t i;
    int hit;
    if (!job->out) return 0;
    s = job->state;
    while ((i = job->pos) <= job->len) {
        /* Each outer chain follows its fee and calldata sponges.
         * Absorb the next pair only once its producer has finished. */
        if (outer && ((i == 2 && job[-2].out) || (i == 8 && job[-1].out))) return 0;
        a = i == job->len ? &one : job->words+i;
        b = i+1 < job->len ? job->words+i+1 : i+1 == job->len ? &one : &zero;
        if (!i) {
            s[0] = *a;
            s[1] = *b;
        } else {
            felt_add(s,s,a);
            felt_add(s+1,s+1,b);
        }
        job->pos += 2;
        entry = permutation_slot(cache,s,i,&hit);
        if (!hit) return 1;
        entry->age = ++cache->clock;
        memcpy(s,entry->out,sizeof entry->out);
    }
    *job->out = s[0];
    job->out = NULL;
    return 0;
}

static int run_hashes(BfHashCache *cache, Sponge *jobs, size_t n)
{
    enum { WIDTH = 8 };
    Felt states[3*WIDTH];
    Sponge *pending[3*BF_HASH_RUN], *job;
    size_t lane[3*BF_HASH_RUN], i, j, m, count;
    BfPermutation *entry;
    int hit;
    for (;;) {
        m = count = 0;
        for (i = 0; i < n && count < WIDTH; ++i) {
            job = jobs+i;
            if (!next_miss(cache,job,i%3 == 2)) continue;
            /* A shared prefix may miss in several chains at once. */
            for (j = 0; j < count; ++j)
                if (!memcmp(states+3*j,job->state,sizeof job->state)) break;
            if (j == count) {
                memcpy(states+3*j,job->state,sizeof job->state);
                ++count;
            }
            pending[m] = job;
            lane[m++] = j;
        }
        /* Producers precede consumers. A blocked outer chain implies
         * at least one pending producer in this sweep. */
        if (!count) return 1;
        if (!bf_poseidon_many(states,count)) return 0;
        for (i = 0; i < m; ++i) {
            job = pending[i];
            /* Re-probe after earlier writes. Never reserve a victim
             * across probes or make an incomplete state visible. */
            entry = permutation_slot(cache,job->state,job->pos-2,&hit);
            memcpy(entry->in,job->state,sizeof entry->in);
            memcpy(job->state,states+3*lane[i],sizeof job->state);
            memcpy(entry->out,job->state,sizeof entry->out);
            entry->age = ++cache->clock;
        }
    }
}

/* remaining counts contiguous inputs from first to the end of the
 * payload. A worker consumes only its stride. Never read ahead through
 * an ineligible envelope or an unbounded speculative array. Partial
 * batches and unsupported shapes fall back to the scalar attempt. */
size_t bf_hash_candidates(BfHashCache *cache, Felt *out, const BfInput *first,
                          size_t remaining, size_t stride, size_t cells, const Felt *id)
{
    enum { LOOKAHEAD_WORDS = 256 };
    Felt chain[BF_HASH_RUN][10], costs[BF_HASH_RUN][4], prefix, version, empty;
    Sponge jobs[3*BF_HASH_RUN];
    const BfTx *t;
    size_t i, n, order[BF_HASH_RUN], k;
    if (!cache || !out || !first || !stride || !remaining ||
        remaining > (size_t)-1/sizeof *first || !id || !felt_valid(id)) return 0;
    if (cells > LOOKAHEAD_WORDS) cells = LOOKAHEAD_WORDS;
    for (n = 0; n < BF_HASH_RUN && n <= (remaining-1)/stride; ++n) {
        t = &first[n*stride].tx;
        if (t->kind != BF_INVOKE || t->query || !bf_candidate_shape(t) ||
            t->proof_facts_len || t->calldata_len > cells || t->signature_len > cells ||
            !bf_tx_valid(t)) break;
    }
    if (n < 2) return 0;
    prefix = short_string("invoke");
    version = zero;
    version.limb[0] = 3;
    empty = poseidon(cache,NULL,0);
    /* Start long calldata chains early so their tails can run with
     * shorter work. The only permutation of transaction indexes is
     * local here. The final destination still uses the original slot. */
    for (i = 0; i < n; ++i) {
        for (k = i; k && first[order[k-1]*stride].tx.calldata_len <
             first[i*stride].tx.calldata_len; --k)
            order[k] = order[k-1];
        order[k] = i;
    }
    for (i = 0; i < n; ++i) {
        t = &first[order[i]*stride].tx;
        fee_words(costs[i],t);
        chain[i][0] = prefix;
        chain[i][1] = version;
        chain[i][2] = t->sender;
        begin_hash(jobs+3*i,costs[i],4,chain[i]+3);
        chain[i][4] = empty;
        chain[i][5] = *id;
        chain[i][6] = t->nonce;
        chain[i][7] = zero;
        chain[i][8] = empty;
        begin_hash(jobs+3*i+1,t->calldata,t->calldata_len,chain[i]+9);
        begin_hash(jobs+3*i+2,chain[i],10,out+order[i]);
    }
    return run_hashes(cache,jobs,3*n) ? n : 0;
}

static int hash_legacy(BfHashCache *cache, Felt *out, const BfTx *t,
                       Felt chain[11], const Felt *id)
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
    if (!pedersen(cache, chain + 4, prefix, n, t->calldata, t->calldata_len))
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
    return pedersen(cache, out, NULL, 0, chain, n);
}

int bf_tx_hash(Felt *out, const BfTx *t, const Felt *id)
{
    return bf_cached_hash(NULL,out,t,id);
}

/* Both archive formats require canonical fields and the derived address,
 * even when the historical preimage omits a field such as the maximum fee. */
static int valid_preimage(BfHashCache *cache, const BfTx *t, const Felt *id)
{
    Felt derived;
    if (!id || !felt_valid(id) || !bf_tx_valid(t)) return 0;
    return (t->kind != BF_DEPLOY_ACCOUNT && t->kind != BF_DEPLOY) ||
           (bf_cached_address(cache,&derived,&zero,&t->salt,&t->class_hash,
                              t->calldata,t->calldata_len) && equal(&derived,&t->sender));
}

static int versioned(BfHashCache *cache, Felt *out, const BfTx *t, const Felt *id)
{
    static const char *const names[] = {
        "", "invoke", "declare", "deploy_account", "l1_handler", "deploy"
    };
    Felt chain[11], result;
    chain[0] = short_string(names[t->kind]);
    chain[1] = zero;
    chain[1].limb[0] = t->version;
    chain[1].limb[2] = t->query;
    chain[2] = t->sender;
    if (t->version == 3)
        result = hash_v3(cache, t, chain, id);
    else if (!hash_legacy(cache, &result, t, chain, id))
        return 0;
    *out = result;
    return 1;
}

int bf_cached_hash(BfHashCache *cache, Felt *out, const BfTx *t, const Felt *id)
{
    return out && valid_preimage(cache,t,id) && versioned(cache,out,t,id);
}

int bf_tx_matches_archive(const Felt *expected, const BfTx *t, const Felt *id,
                          unsigned long block)
{
    return bf_cached_matches_archive(NULL,expected,t,id,block);
}

static int deprecated(BfHashCache *cache, const Felt *expected, const BfTx *t, const Felt *id)
{
    Felt chain[6], hash;
    chain[0] = short_string(t->kind == BF_DEPLOY ? "deploy" : "invoke");
    chain[1] = t->sender;
    chain[2] = t->selector;
    if (t->kind == BF_DEPLOY && !bf_selector(chain + 2, "constructor"))
        return 0;
    if (!pedersen(cache, chain + 3, NULL, 0, t->calldata, t->calldata_len))
        return 0;
    chain[4] = *id;
    if (!pedersen(cache, &hash, NULL, 0, chain, 5))
        return 0;
    if (equal(&hash, expected))
        return 1;
    if (t->kind != BF_L1_HANDLER)
        return 0;
    chain[0] = short_string("l1_handler");
    chain[5] = t->nonce;
    return pedersen(cache, &hash, NULL, 0, chain, 6) && equal(&hash, expected);
}

int bf_cached_matches_archive(BfHashCache *cache, const Felt *expected, const BfTx *t,
                              const Felt *id, unsigned long block)
{
    Felt hash, mainnet;
    int old;
    if (!expected || !felt_valid(expected) || !valid_preimage(cache,t,id)) return 0;
    old = !t->version && (t->kind == BF_DEPLOY || t->kind == BF_INVOKE ||
                          t->kind == BF_L1_HANDLER);
    /* Probe the likely form first. Both are valid up to and including
     * height 1470. Beyond it only other networks permit the old form. */
    if (old && block <= 1470 && deprecated(cache,expected,t,id)) return 1;
    if (!versioned(cache,&hash,t,id)) return 0;
    if (equal(&hash,expected)) return 1;
    if (!old || block <= 1470) return 0;
    mainnet = short_string("SN_MAIN");
    return !equal(&mainnet,id) && deprecated(cache,expected,t,id);
}
