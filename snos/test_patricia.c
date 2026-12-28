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
#include <json-c/json.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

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
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        struct json_object *root = json_tokener_parse(vectors[0]);
        struct json_object *proof = at(root, "/proof");
        struct json_object *v = json_tokener_parse(cases[i].value);
        Felt a, b, historical = {{13}}, parent = {{3}};
        REQUIRE(felt_parse(&a, json_object_get_string(at(root, "/old"))));
        REQUIRE(felt_parse(&b, json_object_get_string(at(root, "/next"))));
        REQUIRE(v && json_pointer_set(&proof, cases[i].path, v) == 0);
        REQUIRE(!snos_empty_transition(proof, &a, &b, 17, &historical, &parent));
        json_object_put(root);
    }
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--fixture")) {
        puts(vectors[0]);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--alias-fixture")) {
        puts(alias_fixture);
        return 0;
    }
    REQUIRE(argc == 1);
    check_alias();
    puts("Alias counter and block hash paths authenticated under one parent root");
    for (size_t i = 0; i < sizeof vectors / sizeof vectors[0]; ++i)
        check_vector(vectors[i]);
    reject_mutations();
    puts("Patricia parent proofs, insertions and refusal cases passed");
    return 0;
}
