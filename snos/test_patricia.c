/* Fixed vectors from affine Stark-curve arithmetic and an independent
 * Patricia tree construction. Child nodes deliberately precede parents.
 * Parent hash 3, historical hash 13, unchanged class root 5, contract
 * sibling 85. All three involve an existing storage value 11.
 *  - Insert key 7 next to 6, sharing the first 250 bits.
 *  - Insert 12 beside 10 beneath the right branch, left subtree hash 42.
 *  - Insert 2^32+1 beside 2^250+17, diverging at the root.
 */
#include "patricia.h"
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
    REQUIRE(json_object_array_del_idx(rows, 0, 2) == 0);
    REQUIRE(!snos_empty_transition(proof, &a, &b, h, &historical, &parent));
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
    REQUIRE(argc == 1);
    for (size_t i = 0; i < sizeof vectors / sizeof vectors[0]; ++i)
        check_vector(vectors[i]);
    reject_mutations();
    puts("Patricia parent proofs, insertions and refusal cases passed");
    return 0;
}
