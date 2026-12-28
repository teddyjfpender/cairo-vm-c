/* Mainnet inputs and hashes adapted from starkware-libs/sequencer
 * (Apache-2.0). Paths and pinned revision in tx.md. */
#include "hash_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "test_tx.c:%d failed %s\n", __LINE__, #test); \
    exit(1); \
} } while (0)

static Felt f(const char *value)
{
    Felt result;
    CHECK(felt_parse(&result, value));
    return result;
}

static void expect(Felt actual, const char *expected)
{
    Felt wanted;
    char buf[FELT_HEX_SIZE];
    wanted = f(expected);
    if (memcmp(actual.limb, wanted.limb, sizeof actual.limb)) {
        felt_hex(buf, &actual);
        fprintf(stderr, "got %s, expected %s\n", buf, expected);
        exit(1);
    }
}

static BfHashCache cache;

static void vector(BfTx t, unsigned long block,
                   const char *expected, const char *query)
{
    Felt hash, id, deployer, warm;
    id = f("0x534e5f4d41494e"); /* SN_MAIN */
    deployer = f("0");
    if (t.kind == BF_DEPLOY || t.kind == BF_DEPLOY_ACCOUNT) {
        CHECK(bf_contract_address(&t.sender, &deployer, &t.salt, &t.class_hash,
                                  t.calldata, t.calldata_len));
        t.sender.limb[0] ^= 1;
        hash = f("17");
        CHECK(!bf_tx_hash(&hash, &t, &id));
        expect(hash, "17");
        t.sender.limb[0] ^= 1;
    }
    CHECK(bf_tx_hash(&hash, &t, &id));
    if (block == 1367) {
        Felt old;
        old = f(expected);
        CHECK(bf_tx_matches_archive(&old, &t, &id, block));
        CHECK(!bf_tx_matches_archive(&old, &t, &id, 1471));
        CHECK(bf_cached_matches_archive(&cache,&old,&t,&id,block));
        CHECK(!bf_cached_matches_archive(&cache,&old,&t,&id,1471));
        CHECK(bf_cached_matches_archive(&cache,&old,&t,&id,1470));
        CHECK(bf_cached_matches_archive(&cache,&hash,&t,&id,1470));
        /* A signature is forbidden even though neither hash includes it. */
        t.signature = &id;
        t.signature_len = 1;
        CHECK(!bf_cached_matches_archive(&cache,&old,&t,&id,1470));
        return;
    }
    expect(hash, expected);
    CHECK(bf_cached_hash(&cache,&warm,&t,&id));
    expect(warm, expected);
    CHECK(bf_cached_hash(&cache,&warm,&t,&id));
    expect(warm, expected);
    if (query) {
        t.query = 1;
        CHECK(bf_tx_hash(&hash, &t, &id));
        expect(hash, query);
        CHECK(bf_cached_hash(&cache,&warm,&t,&id));
        expect(warm, query);
    }
}

static void vectors(void)
{
    Felt args[21], proof[9];
    BfTx t;

    memset(&t, 0, sizeof t);
    t.kind = BF_INVOKE;
    t.sender = f("0x16ba3e98d91e73aa2037bf80fa55f82be38211530632dc7e9ac47223688e34e");
    t.selector = f("0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad");
    t.max_fee = f("0x892a33adefe4");
    args[0] = f("0x1");
    args[1] = f("0x16ba3e98d91e73aa2037bf80fa55f82be38211530632dc7e9ac47223688e34e");
    args[2] = f("0xf2f7c15cbe06c8d94597cd91fd7f3369eae842359235712def5584f8d270cd");
    args[3] = f("0x0");
    args[4] = f("0x1");
    args[5] = f("0x1");
    args[6] = f("0x33434ad846cdd5f23eb73ff09fe6fddd568284a0fb7d1be20ee482f044dabe2");
    args[7] = f("0x0");
    t.calldata = args;
    t.calldata_len = 8;
    vector(t, 206864,
           "0x7b199bef92f4d2dc7713c53927060b3388ccd6873dc084ee7c12cdac4209d3b",
           "0x3ac7f2ee20a3b32988b812dcfba3ace9d4f87702d2dc09ecdf3dabb15bf5b6e");

    memset(&t, 0, sizeof t);
    t.kind = BF_INVOKE;
    t.version = 1;
    t.sender = f("0x6f7afd58d20aedbdb694ff539d3280ae497c1a510caddcc6a06c97eebd001dc");
    t.nonce = f("0x62");
    t.max_fee = f("0x7f49b0d6d7c");
    args[0] = f("0x2");
    args[1] = f("0x68f5c6a61780768455de69077e07e89787839bf8166decfbf92b645209c0fb8");
    args[2] = f("0x219209e083275171774dab1df80982e9df2096516f06319c5c6d71ae0a8480c");
    args[3] = f("0x3");
    args[4] = f("0x1114c7103e12c2b2ecbd3a2472ba9c48ddcbf702b1c242dd570057e26212111");
    args[5] = f("0xb67495");
    args[6] = f("0x0");
    args[7] = f("0x1114c7103e12c2b2ecbd3a2472ba9c48ddcbf702b1c242dd570057e26212111");
    args[8] = f("0x15543c3708653cda9d418b4ccd3be11368e40636c10c44b18cfe756b6d88b29");
    args[9] = f("0x7");
    args[10] = f("0x30baaaf1b243f6e74c656f98dcb24b98687dcbe783d25f35854148c4c602d41");
    args[11] = f("0x0");
    args[12] = f("0xb67495");
    args[13] = f("0x0");
    args[14] = f("0x1");
    args[15] = f("0x3a1045717884ca9abbc2e");
    args[16] = f("0x0");
    t.calldata = args;
    t.calldata_len = 17;
    vector(t, 636864,
           "0x215b2e7efdedc5d9c056dd6a691b8117f292997d2cc8c15a9cebfa90620e35",
           "0x34cc38c334e26a3761851fdf631e3bcbc1ff6e8c5af1bcc21642f0023ce07aa");

    memset(&t, 0, sizeof t);
    t.kind = BF_INVOKE;
    t.version = 3;
    t.sender = f("0x69c0f9bcd79697bdceaf7748e3ff8f34aa39e4063ce44896af664c0c96f6c10");
    t.nonce = f("0x9d");
    t.l1_only = 1;
    t.bounds.l1 = 0xa9e;
    t.max_prices.l1 = f("0x7f2a1ad4f2f1");
    args[0] = f("0x1");
    args[1] = f("0x4c0a5193d58f74fbace4b74dcf65481e734ed1714121bdc571da345540efa05");
    args[2] = f("0x3943907ef0ef6f9d2e2408b05e520a66daaf74293dbf665e5a20b117676170e");
    args[3] = f("0x2");
    args[4] = f("0x49d36570d4e46f48e99674bd3fcc84644ddd6b96f7c741b1562b82f9e004dc7");
    args[5] = f("0x16345785d8a0000");
    t.calldata = args;
    t.calldata_len = 6;
    vector(t, 636864,
           "0x1d4735f4ba73a67be2f648d9b21cab3783383b8c229566b46b027c46012219",
           "0x63548034064bb4bc4aff845f0350e286e695225480627c1048d3216735bc9af");
    proof[0] = f("0x1");
    proof[1] = f("0x2");
    proof[2] = f("0x3");
    t.proof_facts = proof;
    t.proof_facts_len = 3;
    vector(t, 636864,
           "0x6d885b1a2b7cb7946480c63aa1697888a33e9ccd0b1516f41c41731a1628726",
           "0x4f6d9d6a88c714904736ad22f9ebda8fa93958c6a3be3bd23a5a0d7b6e67668");

    memset(&t, 0, sizeof t);
    t.kind = BF_DECLARE;
    t.sender = f("0x1");
    t.class_hash = f("0x7319e2f01b0947afd86c0bb0e95029551b32f6dc192c47b2e8b08415eebbc25");
    vector(t, 2700,
           "0x2f2ef64daffdc72bf33b34ad024891691b8eb1d0ab70cc7f8fb71f6fd5e1f22",
           "0x29486d2b24527399b8e6d00d36554c9b5af4262da1ef79a5550a9ee8702ff7");

    memset(&t, 0, sizeof t);
    t.kind = BF_DECLARE;
    t.version = 1;
    t.sender = f("0x3e2a6434cebce4475cdf8843859f2137259918171eba8d462e3d34c5c4fd110");
    t.class_hash = f("0x4dae654c7b6707667a178729b512d61494fe590ab4accc46923d6409b97e617");
    t.nonce = f("0x15");
    t.max_fee = f("0x1f04d0693837");
    vector(t, 346864,
           "0x70fb3ea4b786b752817a32d4835eaba19da495392df90f7f827cd9b60b2c925",
           "0x67ca9b823b4da32b06ec58ee1b2e87684d64f083b97b6bc14f64b5ef76533c2");

    memset(&t, 0, sizeof t);
    t.kind = BF_DECLARE;
    t.version = 2;
    t.sender = f("0x75341b8090a4257f22dafffe3a4cb882006bd26302720d6a80a1fde154a3430");
    t.class_hash = f("0x4d90a3b52871831b34bc936d9aee304b7205202e649dceef5ee4392659ab33");
    t.compiled_class_hash = f("0x3c1296b5f7e6a30bc0167bf30e0700eebb2e9a06228e24cc3ad386502125bcf");
    t.nonce = f("0x1f9");
    t.max_fee = f("0xb48df232e93750");
    vector(t, 446864,
           "0x7debe525c66a929048236c8f6da5903e4f141e5cb5e6cb23e9af33ecaabe062",
           "0x147b15cef8590ac21e43629bc7c99a8570b08a2b5675c4ee7cc2931e834b032");

    memset(&t, 0, sizeof t);
    t.kind = BF_DECLARE;
    t.version = 3;
    t.sender = f("0x46d3a562c606077c14c3479946e4145b7a372538875eb4e635e758fcd1d2c80");
    t.class_hash = f("0x7a9d1cd5dcf3d47b10e638eb1330d101f7d471f08eff9664b42dfa90f6973bf");
    t.compiled_class_hash = f("0x4fc6444f59a2fb0b2c67e1e22caba0edc3b48727e8a9cc19e59e5c3e5dc8270");
    t.nonce = f("0x3");
    t.l1_only = 1;
    t.bounds.l1 = 0xe38c2;
    t.max_prices.l1 = f("0x24e2649cc098");
    vector(t, 630721,
           "0x50ca961fd1b5f7f1ea1e8620ac980cc3c3fb4e434f0661c3a2d50893082b9fb",
           "0x71aa91a887080fa2fb1e473713123dca182eae42433c5422bbada8125819dc9");

    memset(&t, 0, sizeof t);
    t.kind = BF_DEPLOY_ACCOUNT;
    t.version = 1;
    t.class_hash = f("0x13bfe114fb1cf405bfc3a7f8dbe2d91db146c17521d40dcf57e16d6b59fa8e6");
    t.salt = f("0x54c617a2e91df5344958e0eb2c30c58a1134b3f8e59e88deba60a24f95c0a2c");
    t.max_fee = f("0x3a23c71d8b9");
    args[0] = f("0x54c617a2e91df5344958e0eb2c30c58a1134b3f8e59e88deba60a24f95c0a2c");
    t.calldata = args;
    t.calldata_len = 1;
    vector(t, 636864,
           "0x40e7ac7efc374f3d1241c6f991de2ea534d84e8be307420658353527226c5e4",
           "0xbdaff4caa84e6d32cfd7ff9b51c04d398df9bfeaa5ba3d4fafd327e4e8840e");

    memset(&t, 0, sizeof t);
    t.kind = BF_DEPLOY_ACCOUNT;
    t.version = 3;
    t.class_hash = f("0x13bfe114fb1cf405bfc3a7f8dbe2d91db146c17521d40dcf57e16d6b59fa8e6");
    t.salt = f("0x1f218cfa725d1679ff028c53d094a765dfd1de632787cab37ffe10f3915dcc7");
    t.l1_only = 1;
    t.bounds.l1 = 0x4c;
    t.max_prices.l1 = f("0x8ab967606cb9");
    args[0] = f("0x1f218cfa725d1679ff028c53d094a765dfd1de632787cab37ffe10f3915dcc7");
    t.calldata = args;
    t.calldata_len = 1;
    vector(t, 636864,
           "0x25cbbc1e197e1e6dd8886b4b359c2dbe26245a282547624d7e54e7c3e2cf15",
           "0xe035fefb0a5f799d4c4b651f86937a848e1394fb161c80148024e143f6839c");

    memset(&t, 0, sizeof t);
    t.kind = BF_DEPLOY;
    t.class_hash = f("0x25ec026985a3bf9d0cc1fe17326b245dfdc3ff89b8fde106542a3ea56c5a918");
    t.salt = f("0x77d0eb177b763933debc8596399528e720951662ad078752302f9c447fa59ef");
    args[0] = f("0x3e327de1c40540b98d05cbcb13552008e36f0ec8d61d46956d2f9752c294328");
    args[1] = f("0x79dc0da7c54b95f10aa182ad0a46400db63156920adb65eca2654c0945a463");
    args[2] = f("0x2");
    args[3] = f("0x77d0eb177b763933debc8596399528e720951662ad078752302f9c447fa59ef");
    args[4] = f("0x0");
    t.calldata = args;
    t.calldata_len = 5;
    vector(t, 6864,
           "0x44ce170a27953fec1809b3d2a03a44ad6b475355748a5f1c01db972f20b295e",
           "0x457120e60bc4a88d54bbc96046b71366c9fc35c7834d0b52d6cc314c4e075e0");

    memset(&t, 0, sizeof t);
    t.kind = BF_L1_HANDLER;
    t.sender = f("0x73314940630fd6dcda0d772d4c972c4e0a9946bef9dabf4ef84eda8ef542b82");
    t.selector = f("0x1b64b1b3b690b43b9b514fb81377518f4039cd3e4f4914d8a6bdf01d679fb19");
    t.nonce = f("0x18e94d");
    args[0] = f("0xae0ee0a63a2ce6baeeffe56e7714fb4efe48d419");
    args[1] = f("0x455448");
    args[2] = f("0xc27947400e26e534e677afc2e9b2ec1bab14fc89");
    args[3] = f("0x4af4754baf89f1b8b449215a8ea7ce558824a33a5393eaa3829658549f2bfa2");
    args[4] = f("0x9184e72a000");
    args[5] = f("0x0");
    t.calldata = args;
    t.calldata_len = 6;
    vector(t, 546864,
           "0x439e12f67962c353182d72b4af12c3f11eaba4b36e552aebcdcd6db66971bdb",
           NULL);

    memset(&t, 0, sizeof t);
    t.kind = BF_INVOKE;
    t.version = 3;
    t.sender = f("0x51258c78dba24ee15c3aed60fb6fbbfb91a7cb2f739c82e39871847823aa410");
    t.nonce = f("0x2");
    t.max_prices.l1 = f("0x816b7355ba6f");
    t.bounds.l2 = 0x700c740;
    t.max_prices.l2 = f("0x861c46800");
    t.bounds.data = 0x360;
    t.max_prices.data = f("0x4c0e358c66");
    args[0] = f("0x1");
    args[1] = f("0x40337b1af3c663e86e333bab5a4b28da8d4652a15a69beee2b677776ffe812a");
    args[2] = f("0x246333a752c1ac637ff1591c5c885e27d56060d241a29aad8475072da0777db");
    args[3] = f("0x11");
    args[4] = f("0x3");
    args[5] = f("0x0");
    args[6] = f("0x3281798780c9e6efc0ee82884b785d68842631b3f2803619bf7507d6065f4fb");
    args[7] = f("0x1");
    args[8] = f("0x30b5bc96ceb941beb82123f24621c4973884cb60a7679cc4a1ed633cca491ce");
    args[9] = f("0x0");
    args[10] = f("0x419f54c4dbeda02c50bee99eebbc316821ed92e3cc53ac41d18a5852c8c31b1");
    args[11] = f("0x3");
    args[12] = f("0x1eed60b8d483b3bede62d1cc0f32874aea30747e6943437c858359b41801bf7");
    args[13] = f("0x579a974f400c4f6a633117462be5470f01ccffb6ad70448bc3cd649097ea73f");
    args[14] = f("0x6669cc2d160a654555944c71584d9058265b6e8a686f497f43bddab8a2592d3");
    args[15] = f("0x4");
    args[16] = f("0x51258c78dba24ee15c3aed60fb6fbbfb91a7cb2f739c82e39871847823aa410");
    args[17] = f("0x30b5bc96ceb941beb82123f24621c4973884cb60a7679cc4a1ed633cca491ce");
    args[18] = f("0x1eed60b8d483b3bede62d1cc0f32874aea30747e6943437c858359b41801bf7");
    args[19] = f("0x579a974f400c4f6a633117462be5470f01ccffb6ad70448bc3cd649097ea73f");
    args[20] = f("0x6669cc2d160a654555944c71584d9058265b6e8a686f497f43bddab8a2592d3");
    t.calldata = args;
    t.calldata_len = 21;
    proof[0] = f("0x50524f4f4630");
    proof[1] = f("0x5649525455414c5f534e4f53");
    proof[2] = f("0x3e98c2d7703b03a7edb73ed7f075f97f1dcbaa8f717cdf6e1a57bf058265473");
    proof[3] = f("0x5649525455414c5f534e4f5330");
    proof[4] = f("0x89ae2e");
    proof[5] = f("0x397ebc55c4146288c6abca9bec8d3b3cc308ba73ac4ddac1fb6f8605d603d9c");
    proof[6] = f("0x70c7b342f93155315d1cb2da7a4e13a3c2430f51fb5696c1b224c3da5508dfb");
    proof[7] = f("0x1");
    proof[8] = f("0xbc200cc5fc8d6d0b0d7331c76d3416a75f4a527b24dae1a80c60329a54e347");
    t.proof_facts = proof;
    t.proof_facts_len = 9;
    vector(t, 9023035,
           "0x3f600e8af3f94178298d7f56a396b81a8083db1b2cc0f16eaa09f5d79221730",
           NULL);

    memset(&t, 0, sizeof t);
    t.kind = BF_DEPLOY;
    t.class_hash = f("0x71c3c99f5cf76fc19945d4b8b7d34c7c5528f22730d56192b50c6bbfd338a64");
    t.salt = f("0x1cb8f5514ceac8a6abdf232cd24ea9eacfb310eaba427432784b80b5f95bc8d");
    args[0] = f("0x5f28c66afd8a6799ddbe1933bce2c144625031aafa881fa38fa830790eff204");
    t.calldata = args;
    t.calldata_len = 1;
    vector(t, 1470,
           "0x2b30ab254aaac75326e5d6a1ed6f040ddd61902155381a754a849e9aa616153",
           NULL);

    memset(&t, 0, sizeof t);
    t.kind = BF_INVOKE;
    t.sender = f("0x67b664b0ea8df2687352cbd636cd0782bf8f563a0072b233853e3c5a70b5897");
    t.selector = f("0x79dc0da7c54b95f10aa182ad0a46400db63156920adb65eca2654c0945a463");
    args[0] = f("0x1cb8f5514ceac8a6abdf232cd24ea9eacfb310eaba427432784b80b5f95bc8d");
    args[1] = f("0x0");
    t.calldata = args;
    t.calldata_len = 2;
    vector(t, 1470,
           "0x1d7b514ed5f8d37c36bbb70db9df33994e0e77bb8d6f62790894f0b56462e62",
           NULL);

    memset(&t, 0, sizeof t);
    t.kind = BF_L1_HANDLER;
    t.sender = f("0xda8054260ec00606197a4103eb2ef08d6c8af0b6a808b610152d1ce498f8c3");
    t.selector = f("0xe3f5e9e1456ffa52a3fbc7e8c296631d4cc2120c0be1e2829301c0d8fa026b");
    t.nonce = f("0x6");
    args[0] = f("0x142273bcbfca76512b2a05aed21f134c4495208");
    args[1] = f("0xd9aa5ef3a8b31910ad5f26fcd782ce18bcfcfc45");
    args[2] = f("0x2");
    args[3] = f("0x453b0310bcdfa50d3c2e7f757e284ac6cd4171933a4e67d1bdcfdbc7f3cbc93");
    t.calldata = args;
    t.calldata_len = 4;
    vector(t, 1367,
           "0x76e77f01890b45e0b0e90e50e5e30cf6e401e7110ffb67ca9a55716d9bc1c0e",
           NULL);
}

/* Exercise empty and odd padding, changing buffers, both resource
 * encodings and every component of the cached fee policy. */
static void fee_vectors(void)
{
    Felt data[17], id, expected, got;
    BfTx t;
    size_t i, j;
    memset(&t,0,sizeof t);
    t.kind = BF_INVOKE;
    t.version = 3;
    t.sender = f("123");
    id = f("0x534e5f4d41494e");
    for (i = 0; i < 17; ++i) {
        data[i] = f("0x700000000000000000000000000000000000000000000000000000000000001");
        data[i].limb[1] = i;
    }
    for (i = 0; i <= 17; ++i) {
        t.calldata_len = i;
        t.calldata = i ? data : NULL;
        for (j = 0; j < 10; ++j) {
            switch (j) {
            case 0:
                memset(&t.bounds,0,sizeof t.bounds);
                memset(&t.max_prices,0,sizeof t.max_prices);
                t.tip = 0;
                t.l1_only = 1;
                break;
            case 1: t.l1_only = 0; break;
            case 2: ++t.tip; break;
            case 3: ++t.bounds.l1; break;
            case 4: ++t.bounds.l2; break;
            case 5: ++t.bounds.data; break;
            case 6: ++t.max_prices.l1.limb[1]; break;
            case 7: ++t.max_prices.l2.limb[1]; break;
            case 8: ++t.max_prices.data.limb[1]; break;
            default: ++data[0].limb[2]; break;
            }
            CHECK(bf_tx_hash(&expected,&t,&id));
            CHECK(bf_cached_hash(&cache,&got,&t,&id) && !memcmp(&got,&expected,sizeof got));
            CHECK(bf_cached_hash(&cache,&got,&t,&id) && !memcmp(&got,&expected,sizeof got));
        }
    }
    t.max_prices.data.limb[2] = 1;
    CHECK(!bf_cached_hash(&cache,&got,&t,&id));
    CHECK(!memcmp(&got,&expected,sizeof got));
}

/* Produce more distinct operands than slots in one set. Limb 1 does
 * not enter either index. Compare both paths to uncached calls as the same
 * input buffer changes and as the recency counter wraps. */
static void collisions(void)
{
    BfTx t;
    Felt data[7], id, wanted, actual;
    size_t i, j;
    memset(&t,0,sizeof t);
    t.kind = BF_INVOKE;
    t.sender = f("111");
    t.calldata = data;
    t.calldata_len = 7;
    id = f("0x534e5f4d41494e");
    for (i = 0; i < 7; ++i) data[i] = f("22");
    for (i = 0; i <= BF_HASH_WAYS; ++i) {
        data[0].limb[1] = i;
        data[4].limb[1] = i;
        for (j = 0; j < 2; ++j) {
            t.version = j ? 3 : 1;
            CHECK(bf_tx_hash(&wanted,&t,&id));
            if (i == BF_HASH_WAYS) cache.clock = ULONG_MAX;
            CHECK(bf_cached_hash(&cache,&actual,&t,&id));
            CHECK(!memcmp(&actual,&wanted,sizeof actual));
            CHECK(bf_cached_hash(&cache,&actual,&t,&id));
            CHECK(!memcmp(&actual,&wanted,sizeof actual));
        }
    }
    data[4].limb[3] = ULONG_MAX;
    CHECK(!bf_cached_hash(&cache,&actual,&t,&id));
    CHECK(!memcmp(&actual,&wanted,sizeof actual));
}

/* The pre-version deployment preimage omits salt and class hash. Changing
 * either without changing the sender must still fail address validation. */
static void old_deploy(void)
{
    BfTx t;
    Felt chain[5], pair[2], zero, old;
    size_t i;
    memset(&t,0,sizeof t);
    t.kind = BF_DEPLOY;
    t.class_hash = f("123");
    t.salt = f("456");
    zero = f("0");
    CHECK(bf_contract_address(&t.sender,&zero,&t.salt,&t.class_hash,NULL,0));
    chain[0] = f("0x6465706c6f79");   /* deploy */
    chain[1] = t.sender;
    CHECK(bf_selector(chain+2,"constructor"));
    pair[0] = pair[1] = zero;
    CHECK(cvm_engine_pedersen(cache.engine,chain+3,pair));  /* empty args */
    chain[4] = f("0x534e5f4d41494e");
    for (i = 0; i < 5; ++i) {
        pair[1] = chain[i];
        CHECK(cvm_engine_pedersen(cache.engine,pair,pair));
    }
    pair[1] = f("5");
    CHECK(cvm_engine_pedersen(cache.engine,&old,pair));
    CHECK(bf_cached_matches_archive(&cache,&old,&t,chain+4,1470));
    CHECK(!bf_cached_matches_archive(&cache,&old,&t,chain+4,1471));
    t.salt.limb[1] ^= 1;
    CHECK(!bf_cached_matches_archive(&cache,&old,&t,chain+4,1470));
    t.salt.limb[1] ^= 1;
    t.class_hash.limb[1] ^= 1;
    CHECK(!bf_cached_matches_archive(&cache,&old,&t,chain+4,1470));
}

static void selectors(void)
{
    Felt x;
    char name[273];
    CHECK(bf_selector(&x, "__default__"));
    expect(x, "0");
    CHECK(bf_selector(&x, "__l1_default__"));
    expect(x, "0");
    CHECK(bf_selector(&x, "__execute__"));
    expect(x, "0x15d40a3d6ca2ac30f4031e42be28da9b056fef9bb7357ac5e85627ee876e5ad");
    CHECK(bf_selector(&x, ""));
    expect(x, "0x1d2460186f7233c927e7db2dcc703c0e500b653ca82273b7bfad8045d85a470");
    CHECK(bf_selector(&x, "constructor"));
    expect(x, "0x28ffe4ff0f226a9107253e17a904099aa4f63a02a5621de0576e5aa71bc5194");
    memset(name, 'x', sizeof name);
    name[272] = 0;
    CHECK(bf_selector(&x, name));
    expect(x, "0x2bc2208643ac0c338f0aee0c5fce6b05e3deab879d939a413e8094ab5895377");
    name[137] = 0;
    CHECK(bf_selector(&x, name));
    expect(x, "0x1e0852c139fa337a5d3f746ab3b2d3400442195225e2f10c34702f8f37ae8d3");
    name[136] = 0;
    CHECK(bf_selector(&x, name));
    expect(x, "0xda8ef3747b7a7f01d08563aa11c72a2a668563fb928adc6e8d2a1ab4e36096");
    name[135] = 0;
    CHECK(bf_selector(&x, name));
    expect(x, "0x2570bdb055e663ea1cb57ac6f09194f4bc7b7070847971fc0b86710366dc34f");
}

static void invalid(void)
{
    BfTx t;
    Felt bad, hash, id, old;
    memset(&t, 0, sizeof t);
    hash = f("41");
    id = f("1");
    bad = f("0");
    bad.limb[3] = ULONG_MAX;
    CHECK(!bf_tx_valid(NULL));
    CHECK(!bf_tx_valid(&t));
    t.kind = BF_INVOKE;
    t.version = 2;
    CHECK(!bf_tx_valid(&t));
    t.version = 3;
    t.sender.limb[3] = 1UL << 59;
    CHECK(!bf_tx_valid(&t));
    t.sender = f("43");
    t.signature_len = 1;
    CHECK(!bf_tx_valid(&t));
    t.signature = &bad;
    CHECK(!bf_tx_hash(&hash, &t, &id));
    expect(hash, "41");
    t.signature = &id;
    t.signature_len = (size_t)-1;
    CHECK(!bf_tx_valid(&t));
    t.signature_len = 1;
    t.nonce_da_mode = 2;
    CHECK(!bf_tx_valid(&t));
    t.nonce_da_mode = 1;
    t.max_prices.l2.limb[2] = 1;
    CHECK(!bf_tx_valid(&t));
    t.max_prices.l2.limb[2] = 0;
    t.max_prices.l2.limb[1] = ULONG_MAX;
    t.l1_only = 1;
    CHECK(!bf_tx_valid(&t));
    t.l1_only = 0;
    t.bounds.l2 = ULONG_MAX;
    t.tip = ULONG_MAX;
    CHECK(bf_tx_hash(&hash, &t, &id));
    t.signature_len = 0;
    CHECK(bf_tx_matches_archive(&hash, &t, &id, 2000));
    t.max_prices.l2.limb[1] ^= 1;
    old = hash;
    CHECK(bf_tx_hash(&hash, &t, &id));
    CHECK(memcmp(&old, &hash, sizeof hash) != 0);
    t.selector = id;
    CHECK(!bf_tx_valid(&t));
    memset(&t, 0, sizeof t);
    t.kind = BF_L1_HANDLER;
    CHECK(!bf_tx_valid(&t));
    t.calldata = &id;
    t.calldata_len = 1;
    CHECK(bf_tx_valid(&t));
    id.limb[2] = 1UL << 32;
    CHECK(!bf_tx_valid(&t));
    CHECK(!bf_balance_key(&hash, &bad));
    CHECK(!bf_contract_address(&hash, &bad, &id, &id, NULL, 0));
}

/* A complete uncached bf_tx_hash for each lane is the oracle, including
 * the odd/even padding boundary. The other lane of a strided input is
 * deliberately not a transaction. Dirty buffers and colliding prefixes
 * also exercise duplicate misses, evictions and age wrap. */
static void batches(void)
{
    enum { N = BF_HASH_RUN };
    static const size_t lengths[] = {0,1,2,3,4,5,6,7,8,9,10,11,16,21,31,64};
    BfInput inputs[2*N];
    Felt expected[N], got[N+1], data[N][64], sig, id, sentinel;
    BfTx *t, saved;
    size_t i, j, n, stride, count, pass;
    id = f("0x534e5f4d41494e");
    sig = f("456");
    sentinel = f("999");
    for (stride = 1; stride <= 2; ++stride) {
        memset(inputs,0,sizeof inputs);
        for (i = 0; i < N; ++i) {
            t = &inputs[i*stride].tx;
            t->version = 3;
            t->kind = BF_INVOKE;
            t->sender.limb[0] = 17+i;
            t->nonce.limb[1] = i;
            t->tip = i % 3;
            t->bounds.l1 = t->bounds.data = ULONG_MAX-i;
            t->bounds.l2 = i;
            t->max_prices.l1.limb[1] = ULONG_MAX-i;
            t->max_prices.l2.limb[0] = 51+i;
            t->max_prices.data.limb[1] = i;
            t->signature = &sig;
            t->signature_len = 1;
            t->calldata_len = lengths[i % (sizeof lengths / sizeof *lengths)];
            t->calldata = i ? data[i] : NULL;
            for (j = 0; j < 64; ++j) {
                data[i][j] = f("0x800000000000011000000000000000000000000000000000000000000000000");
                if (!j) data[i][j].limb[3] = 0;
                data[i][j].limb[1] = j ? 0 : i;
            }
            CHECK(bf_tx_hash(expected+i,t,&id));
        }
        for (pass = 0; pass < 2; ++pass) {
            cache.clock = ULONG_MAX-4;
            for (n = 2; n <= N; ++n) {
                got[n] = sentinel;
                count = bf_hash_candidates(&cache,got,inputs,1+(n-1)*stride,stride,64,&id);
                CHECK(count == n && !memcmp(got,expected,n*sizeof *got));
                CHECK(!memcmp(got+n,&sentinel,sizeof sentinel));
            }
        }
        for (i = 1; i < N; ++i) inputs[i*stride] = inputs[0];
        CHECK(bf_hash_candidates(&cache,got,inputs,N*stride,stride,64,&id) == N);
        for (i = 0; i < N; ++i) CHECK(!memcmp(got+i,expected,sizeof *got));
    }
    /* The first unsupported or invalid transaction ends the prefix.
     * Never authenticate a noncanonical signature by its unsigned hash. */
    t = &inputs[8].tx;
    saved = *t;
    for (i = 0; i < 12; ++i) {
        *t = saved;
        got[4] = sentinel;
        switch (i) {
        case 0: t->query = 1; break;
        case 1: t->kind = BF_DECLARE; break;
        case 2: t->l1_only = 1; break;
        case 3: t->version = 1; break;
        case 4: t->fee_da_mode = 1; break;
        case 5: t->proof_facts_len = 1; break;
        case 6: t->sender = f("1"); break;
        case 7: t->max_prices.data.limb[2] = 1; break;
        case 8: t->calldata_len = 1; break;
        case 9: t->calldata_len = (size_t)-1; break;
        case 10: t->signature_len = 65; break;
        default:
            data[0][0].limb[3] = ULONG_MAX;
            t->signature = data[0];
            break;
        }
        CHECK(bf_hash_candidates(&cache,got,inputs,2*N,2,64,&id) == 4);
        CHECK(!memcmp(got+4,&sentinel,sizeof sentinel));
    }
    CHECK(!bf_hash_candidates(&cache,got,inputs,2*N,0,64,&id));
    CHECK(!bf_hash_candidates(&cache,got,inputs,2*N,(size_t)-1,64,&id));
    CHECK(!bf_hash_candidates(&cache,got,inputs,(size_t)-1,1,64,&id));
    id.limb[3] = ULONG_MAX;
    CHECK(!bf_hash_candidates(&cache,got,inputs,2*N,2,64,&id));
}

/* These three transactions share suffixes and even point their
 * signatures into calldata. After return the same addresses can name
 * different words. Cache identity must follow the values. */
static void shared_inputs(void)
{
    BfInput inputs[3], snapshot[3];
    Felt words[257], before[257], expected[3], got[3], id;
    BfTx *t;
    size_t i, pass;
    memset(inputs,0,sizeof inputs);
    memset(words,0,sizeof words);
    id = f("0x534e5f4d41494e");
    for (i = 0; i < 3; ++i) {
        t = &inputs[i].tx;
        t->kind = BF_INVOKE;
        t->version = 3;
        t->sender.limb[0] = 99+i;
        t->calldata = words+i;
        t->calldata_len = 256-i;
        t->signature = words+128;
        t->signature_len = 32;
    }
    memcpy(snapshot,inputs,sizeof inputs);
    for (pass = 0; pass < 2; ++pass) {
        words[255].limb[1] = 7+pass;
        memcpy(before,words,sizeof before);
        for (i = 0; i < 3; ++i)
            CHECK(bf_tx_hash(expected+i,&inputs[i].tx,&id));
        CHECK(bf_hash_candidates(&cache,got,inputs,3,1,256,&id) == 3);
        CHECK(!memcmp(got,expected,sizeof got));
        CHECK(!memcmp(snapshot,inputs,sizeof inputs));
        CHECK(!memcmp(before,words,sizeof words));
    }
    CHECK(!bf_hash_candidates(&cache,got,inputs,3,1,255,&id));
    t = &inputs[2].tx;
    t->calldata = words;
    t->calldata_len = 257;
    CHECK(bf_tx_valid(t));
    got[2] = id;
    CHECK(bf_hash_candidates(&cache,got,inputs,3,1,8192,&id) == 2);
    CHECK(!memcmp(got+2,&id,sizeof id));
    t->calldata_len = 256;
    t->signature = words+256;
    t->signature_len = 1;
    words[256].limb[3] = ULONG_MAX;
    CHECK(bf_hash_candidates(&cache,got,inputs,3,1,8192,&id) == 2);
    CHECK(!memcmp(got+2,&id,sizeof id));
}

int main(void)
{
    Felt key, direct, account, pair[2];
    CvmEngine *engine;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,CVM_ENGINE_TABLES,&engine));
    cache.engine = engine;
    /* OsChainInfo vectors for SN_MAIN. V3 matches #9023035 above. */
    pair[0] = f("0x534e5f4d41494e");
    pair[1] = f("0x04718f5a0fc34cc1af16a1cdee98ffb20c31f5cd61d6ab07201858f4287c938d");
    CHECK(bf_virtual_config(NULL,&direct,pair,pair+1,0));
    expect(direct,"0x70c7b342f93155315d1cb2da7a4e13a3c2430f51fb5696c1b224c3da5508dfb");
    CHECK(bf_virtual_config(&cache,&direct,pair,pair+1,1));
    expect(direct,"0x5b3bc83b3a47231aa5f15e73309ef7e09e087bd4ace767656fe5d713f6e2d7a");
    selectors();
    invalid();
    CHECK(bf_selector(pair, "ERC20_balances"));
    expect(pair[0], "0x3a4e8ec16e258a799fe707996fd5d21d42b29adc1499a370edf7f809d8c458a");
    pair[1] = account = f("31337");
    CHECK(cvm_pedersen(&direct, pair));
    CHECK(bf_balance_key(&key, &account));
    CHECK(!memcmp(&key, &direct, sizeof key));
    CHECK(bf_cached_key(&cache,&key,&account) && !memcmp(&key,&direct,sizeof key));
    CHECK(cvm_engine_pedersen(engine,pair,pair) && !memcmp(pair,&direct,sizeof direct));
    pair[1].limb[3] = ULONG_MAX;
    CHECK(!cvm_engine_pedersen(engine,pair,pair) && !memcmp(pair,&direct,sizeof direct));
    CHECK(!cvm_engine_pedersen(NULL,pair,pair));
    vectors();
    old_deploy();
    collisions();
    fee_vectors();
    batches();
    shared_inputs();
    cvm_engine_destroy(engine);
    puts("Blockifier transaction hashes, selectors and addresses passed");
    return 0;
}
