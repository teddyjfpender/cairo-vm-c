/* Fixed vectors from affine Stark-curve arithmetic and an independent
 * Patricia tree construction. Child nodes deliberately precede parents.
 * Parent hash 3, historical hash 13, unchanged class root 5, contract
 * sibling 85. All three involve an existing storage value 11.
 *  - Insert key 7 next to 6, sharing the first 250 bits.
 *  - Insert 12 beside 10 beneath the right branch, left subtree hash 42.
 *  - Insert 2^32+1 beside 2^250+17, diverging at the root.
 */
#include "patricia.h"
#include "account.h"
#include "poseidon.h"
#include <json-c/json.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

static const char *const vectors[] = {
    "{\"height\":17,\"old\":\"0x6bf89e59076d6e16f9f0f5882597f309eb2cdf1e4e6a3919ee39227fb0768fc"
    "\",\"next\":\"0x7f104067721c36b290a6af24e4dd1279e523868105f7e2e62ecbfd93d604996\",\"proof\":"
    "{\"classes_proof\":[],\"contracts_proof\":{\"nodes\":[{\"node_hash\":\"0x3a9074405cd0b534affb1"
    "fdc97da4107f38561aa4b6b58f69797a765b442c56\",\"node\":{\"child\":\"0x1efe9d4d9789012dba7067"
    "035b30ad8f5cdc7cf65e152a15d4f74433aaa496c\",\"path\":\"0x1\",\"length\":250}},{\"node_hash\":\""
    "0x7c0038517b72dee9cdb96a71a8cbf9235096a9e928c1fcd733edfa0b262653\",\"node\":{\"left\":\"0x3"
    "a9074405cd0b534affb1fdc97da4107f38561aa4b6b58f69797a765b442c56\",\"right\":\"0x55\"}}],\"co"
    "ntract_leaves_data\":[{\"class_hash\":\"0x0\",\"nonce\":\"0x0\",\"storage_root\":\"0x4577d87c4742"
    "00a28dda20e858d99c0839c82e619600dc48475a8f2e04387ed\"}]},\"contracts_storage_proofs\":[["
    "{\"node_hash\":\"0x4577d87c474200a28dda20e858d99c0839c82e619600dc48475a8f2e04387ed\",\"nod"
    "e\":{\"child\":\"0xb\",\"path\":\"0x6\",\"length\":251}}]],\"global_roots\":{\"block_hash\":\"0x3\",\"c"
    "lasses_tree_root\":\"0x5\",\"contracts_tree_root\":\"0x7c0038517b72dee9cdb96a71a8cbf9235096"
    "a9e928c1fcd733edfa0b262653\"}}}",

    "{\"height\":22,\"old\":\"0x1d449fb89e027035eea050973c808825c002d6f9d1a0b71f8f4177f5a80077\""
    ",\"next\":\"0x424a9cca7bd8cc1a9b03a4414fadc40abb3e9689580248a9a7a5ba4d37c2d85\",\"proof\":{"
    "\"classes_proof\":[],\"contracts_proof\":{\"nodes\":[{\"node_hash\":\"0x616764211bb73c30da5bff"
    "b5a09c6f30ec9faf6d0cd5c1624a7118974bb7c87\",\"node\":{\"child\":\"0x630f6d0ee019d415a4e643e"
    "e9febdc29df00c5c9a4e5df6ca4a489948950b75\",\"path\":\"0x1\",\"length\":250}},{\"node_hash\":\"0"
    "x41e2e3b941d52f84528a8a9b1c92106ca58f8f7a1e93d54b6b0bf17664e9019\",\"node\":{\"left\":\"0x6"
    "16764211bb73c30da5bffb5a09c6f30ec9faf6d0cd5c1624a7118974bb7c87\",\"right\":\"0x55\"}}],\"co"
    "ntract_leaves_data\":[{\"class_hash\":\"0x0\",\"nonce\":\"0x0\",\"storage_root\":\"0x4dcbacadbddf"
    "83469492396c9a7375a65b2b7605d29fb250d8e6184a285c7b3\"}]},\"contracts_storage_proofs\":[["
    "{\"node_hash\":\"0x21b323b72a97c70d1803c0e331caac98ed678715167cefeb0f625023533975b\",\"nod"
    "e\":{\"child\":\"0xb\",\"path\":\"0x2\",\"length\":3}},{\"node_hash\":\"0x61a9c0092b2643edafaf0099d"
    "322721aa028cc5dcc5b1f5c9963bb1f1aef0cc\",\"node\":{\"left\":\"0x2a\",\"right\":\"0x21b323b72a97"
    "c70d1803c0e331caac98ed678715167cefeb0f625023533975b\"}},{\"node_hash\":\"0x4dcbacadbddf83"
    "469492396c9a7375a65b2b7605d29fb250d8e6184a285c7b3\",\"node\":{\"child\":\"0x61a9c0092b2643e"
    "dafaf0099d322721aa028cc5dcc5b1f5c9963bb1f1aef0cc\",\"path\":\"0x0\",\"length\":247}}]],\"glob"
    "al_roots\":{\"block_hash\":\"0x3\",\"classes_tree_root\":\"0x5\",\"contracts_tree_root\":\"0x41e2"
    "e3b941d52f84528a8a9b1c92106ca58f8f7a1e93d54b6b0bf17664e9019\"}}}",

    "{\"height\":4294967307,\"old\":\"0x620f699c68922865e2935fe8f20a6dbe0bba42ce57b65779440105a"
    "3896e052\",\"next\":\"0x4d9193c50748d0c03f5476a4e4e1e2524f43a0c643e303b9e3c58ca69ae33bf\","
    "\"proof\":{\"classes_proof\":[],\"contracts_proof\":{\"nodes\":[{\"node_hash\":\"0x412a4a0e4d6aa"
    "caf54d1b1fd4ed05d84ba3b3b60bee011715ebf36e40da0109\",\"node\":{\"child\":\"0x560259c1deae59"
    "9b2b72d423d2643e946ea09ce71ffaf64d8bbdbc348dc0697\",\"path\":\"0x1\",\"length\":250}},{\"node"
    "_hash\":\"0x3c442c3eed931078eb3e6c0b1d0a0e475c84ee4e4139eeb42dcfb04e8d453a8\",\"node\":{\"l"
    "eft\":\"0x412a4a0e4d6aacaf54d1b1fd4ed05d84ba3b3b60bee011715ebf36e40da0109\",\"right\":\"0x5"
    "5\"}}],\"contract_leaves_data\":[{\"class_hash\":\"0x0\",\"nonce\":\"0x0\",\"storage_root\":\"0x365"
    "9136f968a02c4460d2e948d17aacbee9780c3aad5511991a47759f37f6e1\"}]},\"contracts_storage_p"
    "roofs\":[[{\"node_hash\":\"0x3659136f968a02c4460d2e948d17aacbee9780c3aad5511991a47759f37f"
    "6e1\",\"node\":{\"child\":\"0xb\",\"path\":\"0x400000000000000000000000000000000000000000000000"
    "000000000000011\",\"length\":251}}]],\"global_roots\":{\"block_hash\":\"0x3\",\"classes_tree_ro"
    "ot\":\"0x5\",\"contracts_tree_root\":\"0x3c442c3eed931078eb3e6c0b1d0a0e475c84ee4e4139eeb42d"
    "cfb04e8d453a8\"}}}"
};

/* The same write as vector 0, now under a parent that also contains
 * the alias contract. Addresses 1 and 2 share a 249-bit zero prefix.
 * Counter 179 at key 0 has a sibling subtree of hash 81 at height 3. */
static const char alias_fixture[] =
    "{\"height\":17,\"old\":\"0x6ad55bd717c8072dced984b6219ccf41a3e75163d91dd97415621cb71229785"
    "\",\"next\":\"0x2a11e020d74ced08271e7c53ef49164e4be4e08f993d39c7d7bb64c43f38c6e\",\"proof\":"
    "{\"classes_proof\":[],\"contracts_proof\":{\"nodes\":[{\"node_hash\":\"0x32dae7226b1f57f315576"
    "ad0b9f6c50f58c17c9e9ba01c0e1ba59db2bd81447\",\"node\":{\"child\":\"0x6c426aacb0f06164d01e1f"
    "0acdcdc8e504518f2d0387833fe3e2919c58e515f\",\"path\":\"0x0\",\"length\":249}},{\"node_hash\":\""
    "0x6c426aacb0f06164d01e1f0acdcdc8e504518f2d0387833fe3e2919c58e515f\",\"node\":{\"left\":\"0x"
    "3a9074405cd0b534affb1fdc97da4107f38561aa4b6b58f69797a765b442b5d\",\"right\":\"0x1263ee5e3"
    "858332b8f1a5e1414cf7ea4fea22c8542d07f87a50fe9b227d4850\"}},{\"node_hash\":\"0x3a9074405cd"
    "0b534affb1fdc97da4107f38561aa4b6b58f69797a765b442b5d\",\"node\":{\"child\":\"0x1efe9d4d9789"
    "012dba7067035b30ad8f5cdc7cf65e152a15d4f74433aaa496c\",\"path\":\"0x1\",\"length\":1}}],\"cont"
    "ract_leaves_data\":[{\"class_hash\":\"0x0\",\"nonce\":\"0x0\",\"storage_root\":\"0x4577d87c474200"
    "a28dda20e858d99c0839c82e619600dc48475a8f2e04387ed\"}]},\"contracts_storage_proofs\":[[{\""
    "node_hash\":\"0x4577d87c474200a28dda20e858d99c0839c82e619600dc48475a8f2e04387ed\",\"node\""
    ":{\"child\":\"0xb\",\"path\":\"0x6\",\"length\":251}}]],\"global_roots\":{\"block_hash\":\"0x3\",\"cla"
    "sses_tree_root\":\"0x5\",\"contracts_tree_root\":\"0x32dae7226b1f57f315576ad0b9f6c50f58c17c"
    "9e9ba01c0e1ba59db2bd81447\"}},\"alias\":{\"classes_proof\":[],\"contracts_proof\":{\"nodes\":["
    "{\"node_hash\":\"0x32dae7226b1f57f315576ad0b9f6c50f58c17c9e9ba01c0e1ba59db2bd81447\",\"nod"
    "e\":{\"child\":\"0x6c426aacb0f06164d01e1f0acdcdc8e504518f2d0387833fe3e2919c58e515f\",\"path"
    "\":\"0x0\",\"length\":249}},{\"node_hash\":\"0x6c426aacb0f06164d01e1f0acdcdc8e504518f2d038783"
    "3fe3e2919c58e515f\",\"node\":{\"left\":\"0x3a9074405cd0b534affb1fdc97da4107f38561aa4b6b58f6"
    "9797a765b442b5d\",\"right\":\"0x1263ee5e3858332b8f1a5e1414cf7ea4fea22c8542d07f87a50fe9b22"
    "7d4850\"}},{\"node_hash\":\"0x1263ee5e3858332b8f1a5e1414cf7ea4fea22c8542d07f87a50fe9b227d"
    "4850\",\"node\":{\"child\":\"0x3ef12a5ee3323f61463f058fa5478d74bc42e7a8d56dc79c1438e6564a98"
    "1d5\",\"path\":\"0x0\",\"length\":1}}],\"contract_leaves_data\":[{\"class_hash\":\"0x0\",\"nonce\":\""
    "0x0\",\"storage_root\":\"0x75248cc8e2e8b5cc2531102454daee581c081ef04128f8835d991b3fa8c0a7"
    "8\"}]},\"contracts_storage_proofs\":[[{\"node_hash\":\"0x4b1eadda14b85cd83e5068942f2cca1335"
    "34fd24b1e9969b864bfe0e30f9e9a\",\"node\":{\"child\":\"0xb3\",\"path\":\"0x0\",\"length\":3}},{\"nod"
    "e_hash\":\"0x6246ff79c31aae0e0afaa10a62a39e0fad93ff6f2b5475df72cebcb66a40e02\",\"node\":{\""
    "left\":\"0x4b1eadda14b85cd83e5068942f2cca133534fd24b1e9969b864bfe0e30f9e9a\",\"right\":\"0x"
    "51\"}},{\"node_hash\":\"0x75248cc8e2e8b5cc2531102454daee581c081ef04128f8835d991b3fa8c0a78"
    "\",\"node\":{\"child\":\"0x6246ff79c31aae0e0afaa10a62a39e0fad93ff6f2b5475df72cebcb66a40e02\""
    ",\"path\":\"0x0\",\"length\":247}}]],\"global_roots\":{\"block_hash\":\"0x3\",\"classes_tree_root\""
    ":\"0x5\",\"contracts_tree_root\":\"0x32dae7226b1f57f315576ad0b9f6c50f58c17c9e9ba01c0e1ba59"
    "db2bd81447\"}},\"value\":\"0xb3\",\"after\":{\"block_hash\":\"0x4\",\"classes_tree_root\":\"0x5\",\"c"
    "ontracts_tree_root\":\"0x129f1a1c5794302698581454d45aa0524ee57d1df1296bacac066d3862b733"
    "0\"}}";

#define REQUIRE(expr) do { if (!(expr)) { \
    fprintf(stderr, "test_patricia.c:%d: failed %s\n", __LINE__, #expr); exit(1); \
} } while (0)

static struct json_object *at(struct json_object *root, const char *path)
{
    struct json_object *out = NULL;
    REQUIRE(json_pointer_get(root, path, &out) == 0 && out);
    return out;
}

/* Compile this same test against a prior patricia.c with
 * -DSNOS_INDEPENDENT_OPENS to benchmark its uncached entry point. */
#ifdef SNOS_INDEPENDENT_OPENS
#define snos_account_open_reusing(previous, ...) snos_account_open(__VA_ARGS__)
#else

/* The 0xacdc leaf is the vector in starkware-libs/sequencer 8834bbc5
 * crates/starknet_committer/src/hash_function/hash_test.rs. The remaining
 * digests were computed independently using the Hades round constants
 * SHA256("Hades" + decimal index) mod p. Class keys share a 245-bit prefix
 * beginning with one, then diverge and each end in a five-bit edge. */
static const char class_fixture[] =
    "{\"classes_proof\":[{\"node_hash\":\"0x1a165f007eaae3fe16ace3f3ef5512224e3bab5cb9b8783"
    "c06cc25569e82047\",\"node\":{\"child\":\"0x49ed9a06987e7e55770d6c4d7d16b819ad984bf4aed5"
    "52042847380cc31210d\",\"path\":\"0x6\",\"length\":5}},{\"node_hash\":\"0x162976f74dbf1f2760"
    "8cb5a226baca780cfe3df650d02bdb85d96e0b2a7b0a4\",\"node\":{\"left\":\"0x1a165f007eaae3fe"
    "16ace3f3ef5512224e3bab5cb9b8783c06cc25569e82047\",\"right\":\"0x5e575b23d1458d9a98d9f"
    "707898709f39dec518f5758095c7d98efd8994df8a\"}},{\"node_hash\":\"0x5e575b23d1458d9a98d"
    "9f707898709f39dec518f5758095c7d98efd8994df8a\",\"node\":{\"child\":\"0x3c48f9a3e0e9bd5a"
    "61a64f0f6572543457d4c707a733f7ee3e5d6c30f431b62\",\"path\":\"0xb\",\"length\":5}},{\"node"
    "_hash\":\"0xc96d240f2a5986945310fefd3a35515ff6e26f1aebbca8fe32026788da871f\",\"node\":"
    "{\"child\":\"0x162976f74dbf1f27608cb5a226baca780cfe3df650d02bdb85d96e0b2a7b0a4\",\"pat"
    "h\":\"0x10000000000000000000000000000000000000000000000000000000000000\",\"length\":24"
    "5}}],\"contracts_proof\":{\"nodes\":[],\"contract_leaves_data\":[]},\"contracts_storage_"
    "proofs\":[],\"global_roots\":{\"block_hash\":\"0x3\",\"contracts_tree_root\":\"0x5\",\"classe"
    "s_tree_root\":\"0xc96d240f2a5986945310fefd3a35515ff6e26f1aebbca8fe32026788da871f\"}}";

/* Independently walk and hash the returned preimages. The production
 * lookup only reads verified facts. A missing inner node must never be
 * interpreted as a divergent edge or an empty subtree. */
#include "test_walk.h"

static void check_classes(void)
{
    struct json_object *proof = json_tokener_parse(class_fixture);
    const Felt parent = {{3}}, zero = {{0}};
    const Felt keys[] = {{{6,0,0,1UL<<58}}, {{43,0,0,1UL<<58}}};
    /* A compiled hash can occupy the full field, a class key only 251 bits. */
    const Felt compiled[] = {{{0xacdc}}, {{0,0,0,(1UL<<59)+17}}};
    Felt old;
    REQUIRE(felt_parse(&old,"0x721b48563a466ed1d76a068434b19e29dc950c427284d1782dd46e2baee2523"));
    REQUIRE(snos_class_open(proof,&old,&parent,keys,compiled,2));
    SnosClassIndex *index = snos_class_open_index(proof,&old,&parent,keys,compiled,2);
    REQUIRE(index && snos_class_root(index) && !snos_class_root(NULL));
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,compiled,0));
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,compiled,SNOS_MAX_KEYS+1));
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,NULL,2));
    REQUIRE(!snos_class_open(proof,&old,&parent,NULL,compiled,2));
    REQUIRE(!snos_class_open(proof,&old,&zero,keys,compiled,2));
    REQUIRE(!snos_class_open(proof,&zero,&parent,keys,compiled,2));
    REQUIRE(!snos_class_open(proof,&old,&parent,(Felt[]){keys[1],keys[0]},
                             (Felt[]){compiled[1],compiled[0]},2));
    Felt bad = compiled[1];
    ++bad.limb[0];
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,(Felt[]){compiled[0],bad},2));
    REQUIRE(!snos_class_open_index(proof,&old,&parent,keys,(Felt[]){compiled[0],bad},2));
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,(Felt[]){compiled[0],zero},2));
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,(Felt[]){compiled[0],parent},2));
    bad = keys[1];
    ++bad.limb[0]; /* a divergent edge proves no class at the requested key */
    REQUIRE(!snos_class_open(proof,&old,&parent,(Felt[]){keys[0],bad},compiled,2));
    bad = keys[1];
    bad.limb[3] |= 1UL<<59;
    REQUIRE(!snos_class_open(proof,&old,&parent,(Felt[]){keys[0],bad},compiled,2));

    struct json_object *rows = at(proof,"/classes_proof");
    REQUIRE(json_object_array_add(rows,json_object_get(at(rows,"/0"))) == 0);
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,compiled,2));
    REQUIRE(json_object_array_del_idx(rows,4,1) == 0);
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,compiled,1)); /* extra right edge */
    REQUIRE(json_object_array_del_idx(rows,2,1) == 0);
    REQUIRE(!snos_class_open(proof,&old,&parent,keys,compiled,2)); /* missing right edge */
    REQUIRE(snos_class_open(proof,&old,&parent,keys,compiled,1));
    REQUIRE(!snos_class_open(proof,&old,&parent,(Felt[]){keys[0],keys[0]},
                             (Felt[]){compiled[0],compiled[0]},2));
    json_object_put(proof);
    /* Both branches survive source mutation and release. */
    Felt tag;
    REQUIRE(felt_parse(&tag,"0x434f4e54524143545f434c4153535f4c4541465f5630"));
    for (size_t i = 0; i < 2; ++i) {
        Felt got = walk(NULL,NULL,index,*snos_class_root(index),keys[i],NULL);
        Felt want[3] = {tag,compiled[i],{{2}}};
        REQUIRE(cvm_poseidon(want,want) && !memcmp(want,&got,sizeof got));
    }
    SnosPreimage missing = {.kind=SNOS_PATRICIA_EDGE,.edge={.length=123}};
    REQUIRE(!snos_class_preimage(index,&zero,&missing));
    REQUIRE(!snos_class_preimage(NULL,&old,&missing));
    REQUIRE(!snos_class_preimage(index,NULL,&missing));
    REQUIRE(!snos_class_preimage(index,snos_class_root(index),NULL));
    REQUIRE(missing.kind == SNOS_PATRICIA_EDGE && missing.edge.length == 123);
    snos_class_index_free(index);
    snos_class_index_free(NULL);

    static const struct { const char *path, *value; } faults[] = {
        {"/global_roots/classes_tree_root", "\"0x1\""},
        {"/global_roots/contracts_tree_root", "\"0x6\""},
        {"/global_roots/block_hash", "\"0x4\""},
        {"/classes_proof/0/node/length", "4"},
        {"/classes_proof/0/node/path", "\"0x26\""},
        {"/classes_proof/0/node/child", "\"0xacdc\""},
        {"/classes_proof/1/node/right", "\"0x17\""},
        {"/classes_proof/2/node_hash", "\"0x1\""},
        {"/classes_proof/3/node/path", "\"0x0\""},
        {"/classes_proof", "[]"},
        {"/contracts_proof/nodes", "[{}]"},
        {"/contracts_proof/contract_leaves_data", "[{}]"},
        {"/contracts_storage_proofs", "[[]]"}
    };
    for (size_t i = 0; i < sizeof faults / sizeof *faults; ++i) {
        proof = json_tokener_parse(class_fixture);
        struct json_object *v = json_tokener_parse(faults[i].value);
        REQUIRE(v && json_pointer_set(&proof,faults[i].path,v) == 0);
        REQUIRE(!snos_class_open(proof,&old,&parent,keys,compiled,2));
        REQUIRE(!snos_class_open_index(proof,&old,&parent,keys,compiled,2));
        json_object_put(proof);
    }
}

/* The same authenticated edge opens 1 and proves nonmembership for 3.
 * Advance twice more after releasing all initial accounts and JSON. */
static void check_snapshots(void)
{
    struct json_object *root = json_tokener_parse(vectors[0]);
    struct json_object *proof = at(root,"/proof");
    const Felt addr = {{1}}, deploy = {{3}}, keys[] = {{{6}},{{7}}}, zero = {{0}};
    SnosInput s = {.height=17,.parent_hash={{3}},.block_hash={{4}}};
    REQUIRE(felt_parse(&s.old_root,json_object_get_string(at(root,"/old"))));
    SnosAccount *a = snos_account_open(proof,&s.old_root,&s.parent_hash,&addr,keys,2,NULL);
    REQUIRE(snos_account_exists(a));
    REQUIRE(!snos_account_absent(proof,&s.old_root,&s.parent_hash,&deploy,keys,2,NULL));
    json_object_object_add(at(proof,"/contracts_proof"),"contract_leaves_data",json_object_new_array());
    json_object_object_add(proof,"contracts_storage_proofs",json_object_new_array());
    REQUIRE(!snos_account_absent(proof,&s.old_root,&s.parent_hash,&addr,keys,2,NULL));
    SnosAccount *b = snos_account_absent(proof,&s.old_root,&s.parent_hash,&deploy,keys,2,NULL);
    REQUIRE(b && !snos_account_exists(b));
    Felt value;
    REQUIRE(snos_storage(b,keys,&value) && !memcmp(&value,&zero,sizeof value));
    REQUIRE(!snos_storage(b,&zero,&value));
    json_object_array_del_idx(at(proof,"/contracts_proof/nodes"),0,1);
    REQUIRE(!snos_account_absent(proof,&s.old_root,&s.parent_hash,&deploy,keys,2,NULL));
    json_object_put(root);
    SnosParent *p = snos_parent_create(&s,(SnosAccount *[]){a,b},2);
    Felt old_contracts, classes = {{7}};
    REQUIRE(!snos_parent_roots(NULL,&old_contracts,&classes));
    REQUIRE(!snos_parent_roots(p,NULL,&classes) && !snos_parent_roots(p,&classes,&classes));
    REQUIRE(classes.limb[0] == 7 && snos_parent_roots(p,&old_contracts,&classes));
    REQUIRE(classes.limb[0] == 5 && !snos_leaf_hash(NULL));
    Felt before = walk(p,NULL,NULL,old_contracts,addr,NULL);
    REQUIRE(!memcmp(&before,snos_leaf_hash(a),sizeof before));
    Felt absent = walk(p,NULL,NULL,old_contracts,deploy,NULL);
    REQUIRE(!memcmp(&absent,&zero,sizeof absent) && !memcmp(snos_leaf_hash(b),&zero,sizeof zero));
    Felt original_storage = snos_leaf(a)->storage_root;
    Felt occupied = walk(NULL,a,NULL,original_storage,keys[0],NULL);
    REQUIRE(occupied.limb[0] == 11);
    SnosPreimage missing = {.kind=SNOS_PATRICIA_EDGE,.edge={.length=99}};
    REQUIRE(!snos_parent_preimage(p,&(Felt){{85}},&missing)); /* opaque sibling */
    REQUIRE(!snos_parent_preimage(p,&original_storage,&missing));
    REQUIRE(!snos_storage_preimage(a,&old_contracts,&missing));
    REQUIRE(!snos_storage_preimage(b,&original_storage,&missing));
    REQUIRE(!snos_parent_preimage(NULL,&old_contracts,&missing));
    REQUIRE(!snos_storage_preimage(NULL,&original_storage,&missing));
    REQUIRE(!snos_parent_preimage(p,NULL,&missing) && !snos_parent_preimage(p,&old_contracts,NULL));
    REQUIRE(!snos_storage_preimage(a,NULL,&missing) && !snos_storage_preimage(a,&original_storage,NULL));
    REQUIRE(missing.kind == SNOS_PATRICIA_EDGE && missing.edge.length == 99);
    SnosChange rows[] = {
        {.address=deploy,.key=keys[0],.after={{8}}},
        {.address=deploy,.after={{19}},.nonce=SNOS_DEPLOY},
        {.address=addr,.key=keys[1],.after={{13}}}
    };
    REQUIRE(p && !snos_parent_root(p,rows,1,NULL,&value));
    REQUIRE(!snos_parent_root(p,(SnosChange[]){{.address=addr,.after={{19}},
                                               .nonce=SNOS_DEPLOY}},1,NULL,&value));
    REQUIRE(!snos_parent_advance(p,&s,rows,3,NULL,2));
    REQUIRE(snos_parent_root(p,rows,3,NULL,&s.new_root));
    SnosParent *next = snos_parent_advance(p,&s,rows,3,NULL,2);
    REQUIRE(next && !snos_parent_matches(next,&s));
    REQUIRE(!snos_account_exists(b) && snos_storage(a,keys+1,&value) && value.limb[0] == 0);
    REQUIRE(!snos_parent_root(next,rows+1,1,NULL,&value));
    snos_parent_free(p);
    snos_account_free(a);
    snos_account_free(b);
    const SnosAccount *opened = snos_parent_get(next,&deploy);
    Felt contracts;
    REQUIRE(snos_parent_roots(next,&contracts,&classes));
    const SnosAccount *updated = snos_parent_get(next,&addr);
    Felt after = walk(next,NULL,NULL,contracts,addr,NULL);
    REQUIRE(!memcmp(&after,snos_leaf_hash(updated),sizeof after));
    after = walk(next,NULL,NULL,contracts,deploy,NULL);
    REQUIRE(!memcmp(&after,snos_leaf_hash(opened),sizeof after));
    after = walk(NULL,updated,NULL,snos_leaf(updated)->storage_root,keys[1],NULL);
    REQUIRE(after.limb[0] == 13);
    /* Original facts remain backed by retained accounts. */
    after = walk(next,NULL,NULL,old_contracts,addr,NULL);
    REQUIRE(!memcmp(&after,&before,sizeof after));
    after = walk(NULL,updated,NULL,original_storage,keys[0],NULL);
    REQUIRE(!memcmp(&after,&occupied,sizeof after));
    REQUIRE(snos_account_exists(opened) && snos_leaf(opened)->class_hash.limb[0] == 19);
    REQUIRE(snos_storage(opened,keys,&value) && value.limb[0] == 8);
    REQUIRE(!snos_storage(opened,&zero,&value));
    Felt original = s.new_root;
    for (size_t i = 0; i < 2; ++i) {
        s.parent_hash = s.block_hash;
        ++s.block_hash.limb[0];
        s.old_root = s.new_root;
        ++s.height;
        SnosChange edit = {.address=deploy,.key=keys[0],.before={{i ? 0 : 8}},.after={{i ? 8 : 0}}};
        REQUIRE(snos_parent_matches(next,&s));
        REQUIRE(snos_parent_root(next,&edit,1,NULL,&s.new_root));
        p = snos_parent_advance(next,&s,&edit,1,NULL,1);
        REQUIRE(p);
        snos_parent_free(next);
        next = p;
    }
    REQUIRE(!memcmp(&original,&s.new_root,sizeof original));
    snos_parent_free(next);
}

static struct json_object *hex_word(Felt value)
{
    char hex[FELT_HEX_SIZE];
    felt_hex(hex,&value);
    return json_object_new_string(hex);
}

/* Extend a sparse opening twice, first adding a key, then adding a
 * neighboring contract to the advanced snapshot. The reference result
 * applies both writes in a single transition from the original parent. */
static void check_extend(void)
{
    struct json_object *root = json_tokener_parse(alias_fixture);
    struct json_object *proof = at(root,"/proof"), *alias = at(root,"/alias");
    const Felt addr = {{1}}, other = {{2}}, keys[] = {{{6}},{{7}}}, zero = {{0}};
    SnosInput s = {.height=17,.parent_hash={{3}},.block_hash={{4}}};
    REQUIRE(felt_parse(&s.old_root,json_object_get_string(at(root,"/old"))));
    REQUIRE(felt_parse(&s.new_root,json_object_get_string(at(root,"/next"))));
    SnosAccount *a = snos_account_open(proof,&s.old_root,&s.parent_hash,&addr,keys,1,NULL);
    SnosAccount *b = snos_account_open_reusing(a,proof,&s.old_root,&s.parent_hash,&addr,keys,2,NULL);
    SnosAccount *c = snos_account_open(alias,&s.old_root,&s.parent_hash,&other,&zero,1,NULL);
    REQUIRE(a && b && c);
    SnosParent *p = snos_parent_create(&s,&a,1);
    SnosChange edits[] = {{.address=addr,.key=keys[1],.after={{13}}},
                          {.address=other,.before={{179}},.after={{180}}}};
    Felt expected, value;
    REQUIRE(p && !snos_parent_root(p,edits,1,NULL,&value));
    REQUIRE(!snos_parent_extend(NULL,&a,1) && !snos_parent_extend(p,NULL,1));
    REQUIRE(!snos_parent_extend(p,&a,0) && !snos_parent_extend(p,&a,65537));
    REQUIRE(!snos_parent_extend(p,(SnosAccount *[]){NULL},1));
    REQUIRE(!snos_parent_extend(p,&a,1));
    REQUIRE(!snos_parent_extend(p,(SnosAccount *[]){b,b},2));
    REQUIRE(!snos_parent_extend(p,(SnosAccount *[]){c,b},2));
    SnosParent *all = snos_parent_extend(p,(SnosAccount *[]){b,c},2);
    REQUIRE(all && snos_parent_root(all,edits,2,NULL,&expected));
    snos_parent_free(all);
    SnosParent *expanded = snos_parent_extend(p,&b,1);
    REQUIRE(expanded && !snos_parent_extend(expanded,&a,1));
    REQUIRE(!snos_parent_get(p,&other) && !snos_storage(snos_parent_get(p,&addr),keys+1,&value));
    snos_parent_free(p);
    snos_account_free(a);
    snos_account_free(b);
    SnosParent *next = snos_parent_advance(expanded,&s,edits,1,NULL,1);
    REQUIRE(next && !snos_parent_extend(next,&c,1));
    snos_parent_free(expanded);

    /* The alias storage and its final edge are unchanged. Replace the
     * two ancestor records and the header with the new authenticated ones. */
    Felt contracts, classes;
    SnosPreimage edge, branch;
    REQUIRE(snos_parent_roots(next,&contracts,&classes));
    REQUIRE(snos_parent_preimage(next,&contracts,&edge) && edge.kind == SNOS_PATRICIA_EDGE);
    REQUIRE(snos_parent_preimage(next,&edge.edge.child,&branch) && branch.kind == SNOS_PATRICIA_BINARY);
    struct json_object *rows = at(alias,"/contracts_proof/nodes");
    json_object_object_add(at(rows,"/0"),"node_hash",hex_word(contracts));
    json_object_object_add(at(rows,"/0/node"),"child",hex_word(edge.edge.child));
    json_object_object_add(at(rows,"/1"),"node_hash",hex_word(edge.edge.child));
    json_object_object_add(at(rows,"/1/node"),"left",hex_word(branch.binary.left));
    json_object_object_add(at(alias,"/global_roots"),"block_hash",hex_word(s.block_hash));
    json_object_object_add(at(alias,"/global_roots"),"contracts_tree_root",hex_word(contracts));
    REQUIRE(!snos_account_open_reusing(c,alias,&s.new_root,&s.parent_hash,&other,&zero,1,NULL));
    REQUIRE(!snos_account_open_reusing(c,alias,&s.old_root,&s.block_hash,&other,&zero,1,NULL));
    SnosAccount *fresh = snos_account_open_reusing(c,alias,&s.new_root,&s.block_hash,&other,
                                                   &zero,1,NULL);
    REQUIRE(fresh);
    json_object_object_add(at(rows,"/2/node"),"path",hex_word(addr));
    REQUIRE(!snos_account_open_reusing(c,alias,&s.new_root,&s.block_hash,&other,&zero,1,NULL));
    json_object_put(root);
    snos_account_free(c);
    SnosParent *ready = snos_parent_extend(next,&fresh,1);
    REQUIRE(ready && !snos_parent_get(next,&other));
    snos_account_free(fresh);
    snos_parent_free(next);
    REQUIRE(snos_storage(snos_parent_get(ready,&addr),keys+1,&value) && value.limb[0]==13);
    REQUIRE(snos_storage(snos_parent_get(ready,&other),&zero,&value) && value.limb[0]==179);
    REQUIRE(snos_parent_root(ready,edits+1,1,NULL,&value) && !memcmp(&expected,&value,sizeof value));
    snos_parent_free(ready);
}

static Felt test_pair(Felt left, Felt right, const CvmPedersenTable *table)
{
    Felt out;
    REQUIRE(cvm_pedersen_fast(&out,(Felt[]){left,right},table));
    return out;
}

/* Build a complete seven-level storage trie beneath one edge. Its 128
 * records cover four verification batches, including a final edge. */
static void check_parallel_open(void)
{
    struct json_object *root = json_tokener_parse(vectors[0]);
    struct json_object *proof = at(root,"/proof"), *nodes = json_object_new_array();
    struct json_object *contracts = at(proof,"/contracts_proof/nodes");
    CvmPedersenTable *table = cvm_pedersen_table_new();
    REQUIRE(table);
    enum { N = 128 };
    Felt keys[N], hashes[N];
    const Felt zero = {{0}}, addr = {{1}}, parent = {{3}}, classes = {{5}};
    for (size_t i = 0; i < N; ++i) {
        keys[i] = (Felt){{i}};
        hashes[i] = (Felt){{11+i}};
    }
    for (size_t n = N; n > 1; n /= 2) {
        for (size_t i = 0; i < n; i += 2) {
            struct json_object *row = json_object_new_object(), *node = json_object_new_object();
            json_object_object_add(node,"left",hex_word(hashes[i]));
            json_object_object_add(node,"right",hex_word(hashes[i+1]));
            hashes[i/2] = test_pair(hashes[i],hashes[i+1],table);
            json_object_object_add(row,"node",node);
            json_object_object_add(row,"node_hash",hex_word(hashes[i/2]));
            json_object_array_add(nodes,row);
        }
    }
    struct json_object *edge = at(proof,"/contracts_storage_proofs/0/0");
    json_object_object_add(at(edge,"/node"),"length",json_object_new_int(244));
    json_object_object_add(at(edge,"/node"),"child",hex_word(hashes[0]));
    json_object_object_add(at(edge,"/node"),"path",hex_word(zero));
    Felt storage = test_pair(hashes[0],zero,table);
    felt_add(&storage,&storage,&(Felt){{244}});
    json_object_object_add(edge,"node_hash",hex_word(storage));
    json_object_array_add(nodes,json_object_get(edge));
    json_object_array_put_idx(at(proof,"/contracts_storage_proofs"),0,nodes);
    json_object_object_add(at(proof,"/contracts_proof/contract_leaves_data/0"),
                           "storage_root",hex_word(storage));
    Felt leaf = test_pair(test_pair(test_pair(zero,storage,table),zero,table),zero,table);
    Felt branch = test_pair(leaf,addr,table);
    felt_add(&branch,&branch,&(Felt){{250}});
    Felt accounts = test_pair(branch,(Felt){{85}},table);
    json_object_object_add(at(contracts,"/0/node"),"child",hex_word(leaf));
    json_object_object_add(at(contracts,"/0"),"node_hash",hex_word(branch));
    json_object_object_add(at(contracts,"/1/node"),"left",hex_word(branch));
    json_object_object_add(at(contracts,"/1"),"node_hash",hex_word(accounts));
    json_object_object_add(at(proof,"/global_roots"),"contracts_tree_root",hex_word(accounts));
    Felt state[3] = {zero,accounts,zero};
    REQUIRE(felt_parse(state,"0x535441524b4e45545f53544154455f5630") && cvm_poseidon(state,state));
    felt_add(state,state,&classes);
    felt_add(state+1,state+1,&addr);
    REQUIRE(cvm_poseidon(state,state));

    REQUIRE(!snos_account_open_parallel(NULL,proof,state,&parent,&addr,keys,N,table,0));
    REQUIRE(!snos_account_open_parallel(NULL,proof,state,&parent,&addr,keys,N,table,65));
    SnosAccount *a = snos_account_open_parallel(NULL,proof,state,&parent,&addr,keys,N,table,4);
    REQUIRE(a);
    SnosAccount *b = snos_account_open_parallel(a,proof,state,&parent,&addr,keys,N,table,64);
    REQUIRE(b);
    snos_account_free(a);
    /* Corrupt a non-first batch while leaving its claimed hash in place. */
    json_object_object_add(at(nodes,"/101/node"),"right",hex_word(addr));
    REQUIRE(!snos_account_open_parallel(b,proof,state,&parent,&addr,keys,N,table,4));
    REQUIRE(!snos_account_open_parallel(NULL,proof,state,&parent,&addr,keys,N,table,4));
    json_object_put(root);
    for (size_t i = 0; i < N; ++i) {
        Felt value;
        REQUIRE(snos_storage(b,keys+i,&value) && !memcmp(&value,&(Felt){{11+i}},sizeof value));
    }
    snos_account_free(b);
    cvm_pedersen_table_free(table);
}

/* Split the same divergent edge many times. The first transition builds
 * a large overlay. Later rounds must read it after the previous snapshot
 * and the original openings have already been released. */
static void check_parallel_advance(void)
{
    enum { N = 270 };
    struct json_object *root = json_tokener_parse(vectors[0]);
    struct json_object *proof = at(root,"/proof");
    json_object_object_add(at(proof,"/contracts_proof"),"contract_leaves_data",json_object_new_array());
    json_object_object_add(proof,"contracts_storage_proofs",json_object_new_array());
    SnosInput s = {.height=17,.parent_hash={{3}},.block_hash={{4}}};
    REQUIRE(felt_parse(&s.old_root,json_object_get_string(at(root,"/old"))));
    CvmPedersenTable *table = cvm_pedersen_table_new();
    REQUIRE(table);
    SnosAccount *accounts[N];
    SnosChange rows[N];
    Felt key = {{7}};
    for (size_t i = 0; i < N; ++i) {
        Felt address = {{i+2}};
        if (i >= N-3) address.limb[i-(N-3)+1] = 1;
        accounts[i] = snos_account_absent(proof,&s.old_root,&s.parent_hash,&address,&key,1,table);
        REQUIRE(accounts[i]);
        rows[N-1-i] = (SnosChange){.address=address,.after={{11+i}},.nonce=SNOS_DEPLOY};
    }
    json_object_put(root);
    SnosParent *p = snos_parent_create(&s,accounts,N);
    REQUIRE(p);
    for (size_t round = 0; round < 3; ++round) {
        REQUIRE(snos_parent_root(p,rows,N,table,&s.new_root));
        SnosParent *next = snos_parent_advance(p,&s,rows,N,table,6);
        REQUIRE(next);
        snos_parent_free(p);
        if (!round) for (size_t i = 0; i < N; ++i) snos_account_free(accounts[i]);
        p = next;
        s.parent_hash = s.block_hash;
        ++s.block_hash.limb[0];
        ++s.height;
        s.old_root = s.new_root;
        Felt contracts, classes;
        REQUIRE(snos_parent_roots(p,&contracts,&classes) && classes.limb[0] == 5);
        for (size_t i = 0; i < N; ++i) {
            Felt value, address = rows[i].address;
            const SnosAccount *a = snos_parent_get(p,&address);
            REQUIRE(snos_account_exists(a) && snos_storage(a,&key,&value));
            REQUIRE(!memcmp(&value,&(Felt){{round}},sizeof value));
            Felt hash = walk(p,NULL,NULL,contracts,address,table);
            REQUIRE(!memcmp(&hash,snos_leaf_hash(a),sizeof hash));
            Felt stored = walk(NULL,a,NULL,snos_leaf(a)->storage_root,key,table);
            REQUIRE(!memcmp(&stored,&value,sizeof stored));
            rows[i] = (SnosChange){.address=address,.key=key,.before=value,.after={{round+1}}};
        }
    }
    snos_parent_free(p);
    cvm_pedersen_table_free(table);
}

/* A single compressed edge can open many absent keys. Exercise the
 * offline cap, including a journal larger than one RPC response. */
static void check_large_opening(void)
{
    struct json_object *root = json_tokener_parse(vectors[0]);
    struct json_object *proof = at(root,"/proof");
    const Felt addr = {{1}}, zero = {{0}};
    Felt keys[SNOS_MAX_OPEN_KEYS], probe[SNOS_MAX_KEYS] = {{{99}}}, value;
    SnosInput s = {.parent_hash={{3}}};
    REQUIRE(felt_parse(&s.old_root,json_object_get_string(at(root,"/old"))));
    for (size_t i = 0; i < SNOS_MAX_OPEN_KEYS; ++i) keys[i] = (Felt){{i}};
    REQUIRE(!snos_account_open(proof,&s.old_root,&s.parent_hash,&addr,keys,
                               SNOS_MAX_OPEN_KEYS+1,NULL));
    SnosAccount *a = snos_account_open(proof,&s.old_root,&s.parent_hash,&addr,keys,
                                        SNOS_MAX_OPEN_KEYS,NULL);
    REQUIRE(a && snos_storage(a,keys+SNOS_MAX_OPEN_KEYS-1,&value));
    REQUIRE(!memcmp(&value,&zero,sizeof value));
    REQUIRE(!snos_deletion_keys(a,keys+6,1,probe) && probe[0].limb[0] == 99);
    SnosParent *p = snos_parent_create(&s,&a,1);
    REQUIRE(p);
    enum { N = SNOS_MAX_KEYS+1 };
    SnosChange rows[N];
    for (size_t i = 0; i < N; ++i)
        rows[i] = (SnosChange){.address=addr,.key=keys[i],.before={{i == 6 ? 11 : 0}},
                               .after={{i+1}}};
    Felt result;
    REQUIRE(snos_parent_root(p,rows,N,NULL,&result));
    rows[N-1].before = addr;
    REQUIRE(!snos_parent_root(p,rows,N,NULL,&value));
    REQUIRE(!memcmp(&value,&zero,sizeof value));
    snos_parent_free(p);
    snos_account_free(a);
    json_object_put(root);
}
#endif

static void check_reuse(void)
{
    struct json_object *root = json_tokener_parse(alias_fixture);
    struct json_object *proof = at(root, "/proof"), *alias = at(root, "/alias");
    const Felt parent = {{3}}, addr = {{1}}, other = {{2}}, keys[] = {{{6}},{{7}}};
    const Felt zero = {{0}}, occupied = {{11}}, counter = {{179}};
    Felt old, next, out;
    REQUIRE(felt_parse(&old,json_object_get_string(at(root,"/old"))));
    REQUIRE(felt_parse(&next,json_object_get_string(at(root,"/next"))));
    SnosAccount *a = snos_account_open(proof,&old,&parent,&addr,keys,1,NULL);
    SnosAccount *b = snos_account_open_reusing(a,proof,&old,&parent,&addr,keys,2,NULL);
    SnosAccount *c = snos_account_open_reusing(b,alias,&old,&parent,&other,&zero,1,NULL);
    REQUIRE(a && b && c);
    snos_account_free(a);
    REQUIRE(snos_storage(b,keys,&out) && !memcmp(&out,&occupied,sizeof out));
    REQUIRE(snos_storage(b,keys+1,&out) && !memcmp(&out,&zero,sizeof out));
    REQUIRE(snos_storage(c,&zero,&out) && !memcmp(&out,&counter,sizeof out));
    REQUIRE(!snos_account_open_reusing(b,proof,&next,&parent,&addr,keys,1,NULL));
    REQUIRE(!snos_account_open_reusing(b,proof,&old,&other,&addr,keys,1,NULL));
    REQUIRE(!snos_account_open_reusing(b,proof,&old,&parent,&other,keys,1,NULL));
    /* All nodes keep their original hashes. Reusing by hash alone would
     * accept altered sibling data on a traversed branch or a shorter edge. */
    static const struct { const char *path, *value; } faults[] = {
        {"/proof/contracts_proof/nodes/1/node/right", "\"0x12\""},
        {"/proof/contracts_proof/nodes/0/node/length", "248"},
        {"/proof/contracts_proof/contract_leaves_data/0/nonce", "\"0x1\""},
        {"/proof/contracts_storage_proofs/0/0/node/child", "\"0xc\""},
        {"/proof/contracts_storage_proofs/0/0/node/path", "\"0x7\""},
        {"/proof/global_roots/classes_tree_root", "\"0x6\""},
        {"/proof/contracts_storage_proofs", "[[]]"}
    };
    for (size_t i = 0; i < sizeof faults / sizeof *faults; ++i) {
        struct json_object *bad = json_tokener_parse(alias_fixture);
        struct json_object *v = json_tokener_parse(faults[i].value);
        REQUIRE(v && json_pointer_set(&bad,faults[i].path,v)==0);
        REQUIRE(!snos_account_open_reusing(b,at(bad,"/proof"),&old,&parent,&addr,keys,2,NULL));
        json_object_put(bad);
    }
    json_object_put(root);
    SnosInput s = {.parent_hash=parent,.old_root=old};
    SnosParent *p = snos_parent_create(&s,(SnosAccount *[]){b,c},2);
    SnosChange rows[] = {
        {.address=addr,.key=keys[1],.after={{13}}},
        {.address=other,.before=counter,.after={{180}}}
    };
    REQUIRE(p && snos_parent_root(p,rows,1,NULL,&out) && !memcmp(&out,&next,sizeof out));
    Felt reversed;
    REQUIRE(snos_parent_root(p,rows,2,NULL,&out));
    REQUIRE(snos_parent_root(p,(SnosChange[]){rows[1],rows[0]},2,NULL,&reversed));
    REQUIRE(!memcmp(&out,&reversed,sizeof out));
    REQUIRE(!snos_parent_root(p,(SnosChange[]){rows[1],rows[0],rows[1]},3,NULL,&out));
    REQUIRE(!memcmp(&out,&reversed,sizeof out));
#ifndef SNOS_INDEPENDENT_OPENS
    /* Preserve address order across different work sizes and an unsorted
     * journal. A failure in either group must leave the supplied root alone. */
    SnosChange mixed[] = {rows[1],rows[0],
        {.address=addr,.key=keys[0],.before=occupied,.after={{10}}}};
    CvmPedersenTable *table = cvm_pedersen_table_new();
    Felt serial, parallel;
    REQUIRE(table && snos_parent_root(p,mixed,3,NULL,&serial));
    const size_t workers[] = {1,2,6,64};
    for (size_t i = 0; i < sizeof workers / sizeof *workers; ++i) {
        REQUIRE(snos_parent_root_parallel(p,rows,1,table,workers[i],&parallel));
        REQUIRE(!memcmp(&parallel,&next,sizeof next));
        REQUIRE(snos_parent_root_parallel(p,rows,2,NULL,workers[i],&parallel));
        REQUIRE(!memcmp(&parallel,&out,sizeof out));
        REQUIRE(snos_parent_root_parallel(p,mixed,3,table,workers[i],&parallel));
        REQUIRE(!memcmp(&parallel,&serial,sizeof serial));
        for (size_t j = 0; j < 3; ++j) {
            SnosChange bad[] = {mixed[0],mixed[1],mixed[2]};
            bad[j].before = parent;
            REQUIRE(!snos_parent_root_parallel(p,bad,3,table,workers[i],&parallel));
            REQUIRE(!memcmp(&parallel,&serial,sizeof serial));
        }
    }
    REQUIRE(!snos_parent_root_parallel(p,mixed,3,table,0,&parallel));
    REQUIRE(!snos_parent_root_parallel(p,mixed,3,table,65,&parallel));
    REQUIRE(!snos_parent_root_parallel(p,(SnosChange[]){rows[0],rows[1],rows[0]},3,
                                       table,2,&parallel));
    REQUIRE(!memcmp(&parallel,&serial,sizeof serial));
    cvm_pedersen_table_free(table);
#endif
    snos_parent_free(p);
    snos_account_free(b);
    snos_account_free(c);
}

/* Process CPU time, excluding JSON parsing and table construction. Each
 * measured operation consumes the same previously parsed proof or journal. */
static void benchmark(void)
{
    const unsigned rounds = 500;
    struct json_object *root = json_tokener_parse(alias_fixture);
    struct json_object *proof = at(root,"/proof"), *alias = at(root,"/alias");
    const Felt parent = {{3}}, addr = {{1}}, other = {{2}}, keys[] = {{{6}},{{7}}};
    const Felt zero = {{0}}, value = {{179}};
    CvmPedersenTable *table = cvm_pedersen_table_new();
    Felt old, next, out;
    REQUIRE(table && felt_parse(&old,json_object_get_string(at(root,"/old"))));
    REQUIRE(felt_parse(&next,json_object_get_string(at(root,"/next"))));
    SnosAccount *a = snos_account_open(proof,&old,&parent,&addr,keys,1,table);
    SnosAccount *b = snos_account_open(proof,&old,&parent,&addr,keys,2,table);
    SnosInput s = {.parent_hash=parent,.old_root=old};
    SnosParent *p = snos_parent_create(&s,&b,1);
    SnosChange row = {.address=addr,.key=keys[1],.after={{13}}};
    REQUIRE(a && b && p);
    clock_t t0 = clock();
    for (unsigned i = 0; i < rounds; ++i) REQUIRE(snos_verify_alias(alias,&old,&parent,&value));
    clock_t t1 = clock();
    for (unsigned i = 0; i < rounds; ++i) {
        SnosAccount *r = snos_account_open_reusing(a,proof,&old,&parent,&addr,keys,2,table);
        REQUIRE(r && snos_storage(r,keys+1,&out) && !memcmp(&out,&zero,sizeof out));
        snos_account_free(r);
    }
    clock_t t2 = clock();
    for (unsigned i = 0; i < rounds; ++i) {
        SnosAccount *r = snos_account_open_reusing(a,alias,&old,&parent,&other,&zero,1,table);
        REQUIRE(r && snos_storage(r,&zero,&out) && !memcmp(&out,&value,sizeof out));
        snos_account_free(r);
    }
    clock_t t3 = clock();
    for (unsigned i = 0; i < rounds; ++i)
        REQUIRE(snos_parent_root(p,&row,1,table,&out) && !memcmp(&out,&next,sizeof out));
    clock_t t4 = clock();
    double us = 1e6 / (CLOCKS_PER_SEC * (double)rounds);
    printf("rounds=%u alias_us=%.3f reopen_us=%.3f neighbor_us=%.3f root_us=%.3f\n",
           rounds,(t1-t0)*us,(t2-t1)*us,(t3-t2)*us,(t4-t3)*us);
#ifndef SNOS_INDEPENDENT_OPENS
    Felt history = {{13}};
    clock_t t5 = clock();
    for (unsigned i = 0; i < rounds; ++i)
        REQUIRE(snos_verify_alias_with_table(alias,&old,&parent,&value,table));
    clock_t t6 = clock();
    for (unsigned i = 0; i < rounds; ++i)
        REQUIRE(snos_empty_transition(proof,&old,&next,17,&history,&parent));
    clock_t t7 = clock();
    for (unsigned i = 0; i < rounds; ++i)
        REQUIRE(snos_empty_transition_with_table(proof,&old,&next,17,&history,&parent,table));
    clock_t t8 = clock();
    printf("rounds=%u alias_table_us=%.3f empty_us=%.3f empty_table_us=%.3f\n",
           rounds,(t6-t5)*us,(t7-t6)*us,(t8-t7)*us);
#endif
    snos_parent_free(p);
    snos_account_free(a);
    snos_account_free(b);
    cvm_pedersen_table_free(table);
    json_object_put(root);
}

/* Compare the compressed walk against roots from the one-bit walk at
 * bb745fd. Delete the only old leaf, with and without inserting eight
 * new keys whose splits straddle every limb boundary. */
static void check_boundaries(void)
{
    struct json_object *root = json_tokener_parse(vectors[0]);
    const Felt parent = {{3}}, addr = {{1}}, keys[] = {
        {{6}}, {{7}}, {{1UL<<63}}, {{0,1}}, {{0,1UL<<63}}, {{0,0,1}},
        {{0,0,1UL<<63}}, {{0,0,0,1}}, {{0,0,0,1UL<<58}}
    };
    enum { N = sizeof keys / sizeof keys[0] };
    Felt old, expected, actual;
    REQUIRE(felt_parse(&old,json_object_get_string(at(root,"/old"))));
    SnosAccount *a = snos_account_open(at(root,"/proof"),&old,&parent,&addr,keys,N,NULL);
    SnosInput s = {.old_root=old,.parent_hash=parent};
    SnosParent *p = snos_parent_create(&s,&a,1);
    REQUIRE(p);
    SnosChange rows[N];
    for (size_t i = 0; i < N; ++i)
        rows[i] = (SnosChange){.address=addr,.key=keys[i],.before={{i ? 0 : 11}},
                               .after={{i ? i+100 : 0}}};
    REQUIRE(felt_parse(&expected,"0x620aa2e49f8dfb6489b331b89e7c0c21f8d74a717d0b9ce715d911969d0b20d"));
    REQUIRE(snos_parent_root(p,rows,N,NULL,&actual) && !memcmp(&expected,&actual,sizeof actual));
    REQUIRE(felt_parse(&expected,"0x17ed19b594ef188c9689f421157d19f0dd160172373862f469269ed75dadf6"));
    REQUIRE(snos_parent_root(p,rows,1,NULL,&actual) && !memcmp(&expected,&actual,sizeof actual));
    snos_parent_free(p);
    snos_account_free(a);
    json_object_put(root);
}

static void check_vector(const char *fixture)
{
    struct json_object *root = json_tokener_parse(fixture);
    struct json_object *proof = at(root, "/proof");
    uint64_t h = json_object_get_uint64(at(root, "/height"));
    Felt a, b, historical = {{13}}, parent = {{3}};
    REQUIRE(felt_parse(&a, json_object_get_string(at(root, "/old"))));
    REQUIRE(felt_parse(&b, json_object_get_string(at(root, "/next"))));
    Felt addr = {{1}}, key = {{h-10}}, out;
    SnosAccount *account = snos_account_open(proof,&a,&parent,&addr,&key,1,NULL);
    REQUIRE(account && snos_storage(account,&key,&out) && !memcmp(&out,&(Felt){{0}},sizeof out));
    SnosInput input = {.parent_hash=parent,.old_root=a};
    SnosParent *index = snos_parent_create(&input,&account,1);
    SnosChange change = {.address=addr,.key=key,.after=historical};
    Felt derived;
    REQUIRE(index && snos_parent_root(index,&change,1,NULL,&derived));
    REQUIRE(!memcmp(&derived,&b,sizeof b));
    REQUIRE(!snos_parent_root(index,(SnosChange[]){change,change},2,NULL,&derived));
    change.before = historical;
    REQUIRE(!snos_parent_root(index,&change,1,NULL,&derived));
    REQUIRE(!memcmp(&derived,&b,sizeof b));
    snos_parent_free(index);
    snos_account_free(account);
    REQUIRE(!snos_account_open(proof,&b,&parent,&addr,&key,1,NULL));
    REQUIRE(!snos_account_open(proof,&a,&parent,&parent,&key,1,NULL));
    REQUIRE(!snos_account_open(proof,&a,&parent,&addr,(Felt[]){key,key},2,NULL));
    REQUIRE(snos_empty_transition(proof, &a, &b, h, &historical, &parent));
#ifndef SNOS_INDEPENDENT_OPENS
    CvmPedersenTable *table = cvm_pedersen_table_new();
    REQUIRE(table && snos_empty_transition_with_table(proof,&a,&b,h,&historical,&parent,table));
    REQUIRE(!snos_empty_transition_with_table(proof,&a,&a,h,&historical,&parent,table));
    REQUIRE(!snos_empty_transition_with_table(proof,&a,&b,h,&parent,&historical,table));
    cvm_pedersen_table_free(table);
#endif
    REQUIRE(!snos_empty_transition(proof, &b, &b, h, &historical, &parent));
    REQUIRE(!snos_empty_transition(proof, &a, &a, h, &historical, &parent));
    REQUIRE(!snos_empty_transition(proof, &a, &b, h, &parent, &parent));
    REQUIRE(!snos_empty_transition(proof, &a, &b, h, &historical, &historical));
    REQUIRE(!snos_empty_transition(proof, &a, &b, h - 1, &historical, &parent));
    REQUIRE(!snos_empty_transition(proof, &a, &b, 9, &historical, &parent));
    struct json_object *rows = at(proof, "/contracts_storage_proofs/0");
    struct json_object *first = json_object_array_get_idx(rows, 0);
    REQUIRE(json_object_array_add(rows, json_object_get(first)) == 0);
    REQUIRE(!snos_empty_transition(proof, &a, &b, h, &historical, &parent));
    REQUIRE(!snos_account_open(proof,&a,&parent,&addr,&key,1,NULL));
    REQUIRE(json_object_array_del_idx(rows, 0, 2) == 0);
    REQUIRE(!snos_empty_transition(proof, &a, &b, h, &historical, &parent));
    json_object_put(root);
}

static void check_alias(void)
{
    struct json_object *root = json_tokener_parse(alias_fixture);
    struct json_object *alias = at(root, "/alias");
    struct json_object *proof = at(root, "/proof");
    Felt old, next, value, parent = {{3}}, history = {{13}}, none = {{0}}, changed = {{180}};
    REQUIRE(felt_parse(&old, json_object_get_string(at(root, "/old"))));
    REQUIRE(felt_parse(&next, json_object_get_string(at(root, "/next"))));
    REQUIRE(felt_parse(&value, json_object_get_string(at(root, "/value"))));
    REQUIRE(snos_empty_transition(proof, &old, &next, 17, &history, &parent));
    REQUIRE(snos_verify_alias(alias, &old, &parent, &value));
#ifndef SNOS_INDEPENDENT_OPENS
    CvmPedersenTable *table = cvm_pedersen_table_new();
    REQUIRE(table && snos_verify_alias_with_table(alias,&old,&parent,&value,table));
    REQUIRE(!snos_verify_alias_with_table(alias,&next,&parent,&value,table));
    REQUIRE(!snos_verify_alias_with_table(alias,&old,&parent,&changed,table));
    cvm_pedersen_table_free(table);
#endif
    Felt addr = {{2}}, probe[SNOS_MAX_KEYS];
    SnosAccount *a = snos_account_open(alias,&old,&parent,&addr,&none,1,NULL);
    REQUIRE(a && snos_deletion_keys(a,&none,1,probe)==2);
    REQUIRE(probe[0].limb[0]==0 && probe[1].limb[0]==8);
    REQUIRE(!snos_deletion_keys(a,&history,1,probe));
    SnosInput in = {.old_root=old,.parent_hash=parent};
    SnosParent *p = snos_parent_create(&in,&a,1);
    SnosChange update = {.address=addr,.key=none,.before=value,.after=none};
    Felt computed;
    REQUIRE(p && !snos_parent_root(p,&update,1,NULL,&computed));
    update.after = changed;
    REQUIRE(snos_parent_root(p,&update,1,NULL,&computed));
    REQUIRE(memcmp(&old,&computed,sizeof old));
    snos_parent_free(p);
    snos_account_free(a);
    REQUIRE(!snos_verify_alias(proof, &old, &parent, &value));
    REQUIRE(!snos_verify_alias(alias, &next, &parent, &value));
    REQUIRE(!snos_verify_alias(alias, &old, &history, &value));
    REQUIRE(!snos_verify_alias(alias, &old, &parent, &none));
    REQUIRE(!snos_verify_alias(alias, &old, &parent, &changed));
    REQUIRE(!snos_verify_alias(alias, &old, &parent, NULL));
    REQUIRE(json_pointer_set(&alias, "/contracts_storage_proofs/0/0/node/child",
                             json_object_new_string("0xb4")) == 0);
    REQUIRE(!snos_verify_alias(alias, &old, &parent, &changed));
    REQUIRE(!snos_verify_alias(alias, &old, &parent, &value));
    json_object_put(root);
}

static void reject_mutations(void)
{
    static const struct { const char *path, *value; } cases[] = {
        {"/global_roots/block_hash", "\"0x4\""},
        {"/global_roots/classes_tree_root", "\"0x6\""},
        {"/contracts_proof/contract_leaves_data/0/class_hash", "\"0x1\""},
        {"/contracts_proof/contract_leaves_data/0/nonce", "\"0x1\""},
        {"/contracts_proof/contract_leaves_data/0/storage_root", "\"0x3\""},
        {"/contracts_proof/nodes/1/node/left", "\"0x12\""},
        {"/contracts_proof/nodes/0/node_hash", "\"0x2\""},
        {"/contracts_storage_proofs/0/0/node/child", "\"0xc\""},
        {"/contracts_storage_proofs/0/0/node/length", "0"},
        {"/contracts_storage_proofs/0/0/node/length", "252"},
        {"/contracts_storage_proofs/0/0/node/length", "251.0"},
        {"/contracts_storage_proofs/0/0/node/path", "\"0x6\\u0000x\""},
        {"/contracts_storage_proofs/0/0/node/path", "\"0x7\""},
        {"/contracts_storage_proofs", "[[]]"},
        {"/contracts_proof/nodes", "{}"},
        {"/classes_proof", "[{}]"}
    };
#ifndef SNOS_INDEPENDENT_OPENS
    CvmPedersenTable *table = cvm_pedersen_table_new();
    REQUIRE(table);
#endif
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        struct json_object *root = json_tokener_parse(vectors[0]);
        struct json_object *proof = at(root, "/proof");
        struct json_object *v = json_tokener_parse(cases[i].value);
        Felt a, b, historical = {{13}}, parent = {{3}};
        REQUIRE(felt_parse(&a, json_object_get_string(at(root, "/old"))));
        REQUIRE(felt_parse(&b, json_object_get_string(at(root, "/next"))));
        REQUIRE(v && json_pointer_set(&proof, cases[i].path, v) == 0);
        REQUIRE(!snos_empty_transition(proof, &a, &b, 17, &historical, &parent));
#ifndef SNOS_INDEPENDENT_OPENS
        REQUIRE(!snos_empty_transition_with_table(proof,&a,&b,17,&historical,&parent,table));
#endif
        json_object_put(root);
    }
#ifndef SNOS_INDEPENDENT_OPENS
    cvm_pedersen_table_free(table);
#endif
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--bench")) {
        benchmark();
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--fixture")) {
        puts(vectors[0]);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--alias-fixture")) {
        puts(alias_fixture);
        return 0;
    }
    REQUIRE(argc == 1);
#ifndef SNOS_INDEPENDENT_OPENS
    check_classes();
    check_parallel_open();
    check_parallel_advance();
    check_large_opening();
    check_snapshots();
    check_extend();
    puts("Sierra compiled class openings and refusal cases passed");
#endif
    check_alias();
    check_reuse();
    check_boundaries();
    puts("Alias counter and block hash paths authenticated under one parent root");
    for (size_t i = 0; i < sizeof vectors / sizeof vectors[0]; ++i)
        check_vector(vectors[i]);
    reject_mutations();
    puts("Patricia parent proofs, insertions and refusal cases passed");
    return 0;
}
