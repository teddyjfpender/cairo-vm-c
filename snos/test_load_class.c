/* Exercise the compiled image after dropping the JSON. The tiny echo
 * program uses the calling convention in examples/echo.c. */
#include "load_class.h"
#include "casm.h"
#include "../examples/starknet_0_14_4.h"
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"test_load_class:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define PRIME "0x800000000000011000000000000000000000000000000000000000000000001"
#define FP_GAS "{\"register\":\"FP\",\"offset\":-6}"
#define AP "{\"register\":\"AP\",\"offset\":0}"
#define LT(lhs,rhs) "{\"TestLessThan\":{\"lhs\":" lhs ",\"rhs\":" rhs ",\"dst\":" AP "}}"
#define IMM(x) "{\"Immediate\":\"" x "\"}"
#define GAS "{\"Deref\":" FP_GAS "}"
#define OP(op,b) "{\"BinOp\":{\"op\":\"" op "\",\"a\":" FP_GAS ",\"b\":" b "}}"
#define ENTRY "{\"selector\":\"0x1\",\"offset\":0,\"builtins\":[]}"

static const char echo[] =
    "{\"prime\":\"" PRIME "\",\"bytecode\":["
    "\"0x480a7ffa7fff8000\",\"0x480a7ffb7fff8000\",\"0x480680017fff8000\",\"0x0\","
    "\"0x480a7ffc7fff8000\",\"0x480a7ffd7fff8000\",\"0x208b7fff7fff7ffe\"],"
    "\"entry_points_by_type\":{\"EXTERNAL\":[" ENTRY "],\"CONSTRUCTOR\":[],\"L1_HANDLER\":[]},"
    "\"hints\":[[2,["
    /* All seven hints must agree with the success word at [ap]. */
    LT(IMM("-0x1"),IMM("0x2")) ","
    LT("{\"Deref\":" AP "}",IMM("0x800000000000011000000000000000000000000000000000000000000000001")) ","
    LT(OP("Add",IMM("0x1")),GAS) ","
    LT(OP("Mul",IMM("0x0")),IMM("0x0")) ","
    LT(OP("Add",GAS),GAS) ","
    LT(OP("Mul",GAS),GAS) ","
    LT("{\"DoubleDeref\":[{\"register\":\"FP\",\"offset\":-4},0]}",IMM("0x2a"))
    "]]]}";

static void execute(const CvmEngine *engine)
{
    struct json_object *j = json_tokener_parse(echo);
    const char *error = "sentinel";
    CvmClass *image = snos_load_class(engine,j,&error);
    CHECK(image && !error && !cvm_class_legacy(image));
    json_object_put(j);
    CvmWorker *worker;
    CHECK(!cvm_worker_create(engine,NULL,&worker));
    Felt arg = {{42}};
    CvmRequest call = {.rules=&starknet_0_14_4, .mode=CVM_EXECUTE, .kind=CVM_EXTERNAL,
                       .code={.image=image,.metering=CVM_BY_GAS}, .gas=11000,
                       .contract={{1}},.selector={{1}},.args=&arg,.count=1};
    CvmReceipt receipt;
    CHECK(cvm_worker_call(worker,&call,&receipt) == CVM_RETURNED);
    CHECK(receipt.result_count == 1 && !memcmp(receipt.result,&arg,sizeof arg));
    arg.limb[0] = 41;
    /* The final hint now conflicts with the previous assignments. */
    CHECK(cvm_worker_call(worker,&call,&receipt) == CVM_ENDED);
    CHECK(receipt.failure.reason == CVM_WHY_VM && receipt.failure.error == CVM_CONFLICT &&
          receipt.failure.pc == 2);
    cvm_worker_destroy(worker);
    cvm_class_destroy(image);
}

static void pricing(const CvmEngine *engine)
{
    const Felt words[] = {
        {{0x480a7ffa7fff8000UL}},{{0x480a7ffb7fff8000UL}},{{0x480680017fff8000UL}},{{0}},
        {{0x480a7ffc7fff8000UL}},{{0x480a7ffd7fff8000UL}},{{0x208b7fff7fff7ffeUL}}
    };
    const CvmEntry entry = {.kind=CVM_EXTERNAL,.selector={{1}}};
    const size_t segmented[] = {2,5}, single[] = {7};
    struct json_object *j = json_tokener_parse(echo);
    const char *shapes[] = {"7","[7]","[2,5]"};
    for (size_t i = 0; i < 3; ++i) {
        CHECK(!json_object_object_add(j,"bytecode_segment_lengths",json_tokener_parse(shapes[i])));
        for (int p = BF_PUBLIC_OS; p <= BF_CHAINED_OS; ++p) {
            BfVmUsage hash, migration;
            CHECK(bf_casm_resources_for((BfPricing)p,words,7,&entry,1,
                                        i==2 ? segmented : single,i,&hash,&migration));
            BfClass dest = {.sierra=1,.compiled_hash={{99}},.code_bytes=111};
            CvmClass *image = snos_load_costed(engine,j,p,&dest,NULL);
            CHECK(image && dest.image == image && !dest.code_bytes);
            CHECK(dest.sierra == 1 && dest.compiled_hash.limb[0] == 99);
            CHECK(!memcmp(&hash,&dest.hash_resources,sizeof hash));
            CHECK(!memcmp(&migration,&dest.migration_resources,sizeof migration));
            cvm_class_destroy(image);
            Felt digest, decoded[7], reject = {{42}};
            CHECK(snos_casm_hash_v2(j,&digest));
            CHECK(!snos_casm_decode_v2(j,&reject,decoded,6) && reject.limb[0] == 42);
            CHECK(snos_casm_decode_v2(j,&reject,decoded,7));
            CHECK(!memcmp(decoded,words,sizeof decoded) && !memcmp(&digest,&reject,sizeof digest));
            image = snos_load_v2(engine,j,p,&dest,NULL);
            CHECK(image && dest.image == image && dest.sierra == 1);
            CHECK(!memcmp(&digest,&dest.compiled_hash,sizeof digest));
            CHECK(!memcmp(&digest,&dest.compiled_hash_v2,sizeof digest));
            CHECK(!memcmp(&hash,&dest.hash_resources,sizeof hash));
            CHECK(!memcmp(&migration,&dest.migration_resources,sizeof migration));
            cvm_class_destroy(image);
        }
    }
    CHECK(!snos_load_costed(engine,j,2,&(BfClass){0},NULL));
    CHECK(!snos_load_costed(engine,j,0,NULL,NULL));
    CHECK(!snos_load_class(NULL,j,NULL));
    CHECK(!snos_load_class(engine,NULL,NULL));
    json_object_put(j);
}

static void reject(const CvmEngine *engine, const char *path, const char *value)
{
    struct json_object *j = json_tokener_parse(echo);
    struct json_object *replacement = json_tokener_parse(value);
    CHECK(j && replacement && !json_pointer_set(&j,path,replacement));
    BfClass dest = {.sierra=1,.code_bytes=112};
    const char *error = NULL;
    CvmClass *image = snos_load_costed(engine,j,BF_CHAINED_OS,&dest,&error);
    if (image) fprintf(stderr,"unexpected acceptance at %s\n",path);
    CHECK(!image && error && !dest.image && dest.sierra == 1 && dest.code_bytes == 112);
    CHECK(!snos_load_v2(engine,j,BF_CHAINED_OS,&dest,&error) && error &&
          !dest.image && dest.sierra == 1 && dest.code_bytes == 112);
    json_object_put(j);
    CHECK(*error);
}

int main(int argc, char **argv)
{
    CvmEngine *engine;
    CHECK(!cvm_engine_create(CVM_ABI_VERSION,0,&engine));
    execute(engine);
    pricing(engine);
#define BAD(p,x) reject(engine,p,x)
    BAD("/prime","\"0x7\"");
    BAD("/bytecode","[]");
    BAD("/bytecode/0","1");
    BAD("/bytecode/0","\"" PRIME "\"");
    BAD("/bytecode/0","\"0x1\\u00002\"");
    BAD("/bytecode_segment_lengths","[8]");
    BAD("/bytecode_segment_lengths","[2,4]");
    BAD("/bytecode_segment_lengths","[7,-1,1]");
    BAD("/bytecode_segment_lengths","[[7]]");
    BAD("/bytecode_segment_lengths","6");
    BAD("/bytecode_segment_lengths","[]");
    BAD("/pythonic_hints","[]");
    BAD("/entry_points_by_type/EXTERNAL","[" ENTRY "," ENTRY "]");
    BAD("/entry_points_by_type/EXTERNAL/0/offset","7");
    BAD("/entry_points_by_type/EXTERNAL/0/offset","0.0");
    BAD("/entry_points_by_type/EXTERNAL/0/builtins","[\"unknown\"]");
    BAD("/entry_points_by_type/EXTERNAL/0/builtins","[\"range_check\",\"pedersen\"]");
    BAD("/entry_points_by_type/EXTERNAL/0/builtins","[\"range_check\",\"range_check\"]");
    BAD("/hints","{}");
    BAD("/hints","[[1,[\"AssertAllKeysUsed\"]],[0,[\"AssertAllKeysUsed\"]]]");
    BAD("/hints/0","[0]");
    BAD("/hints/0/0","-1");
    BAD("/hints/0/0","7");
    BAD("/hints/0/1","[]");
    BAD("/hints/0/1/0","\"UnknownHint\"");
    BAD("/hints/0/1/0","{\"Cheatcode\":{}}");
    BAD("/hints/0/1/0","{\"Uint256DivMod\":{}}");
    BAD("/hints/0/1/0","{\"SystemCall\":{\"system\":" IMM("0x1") "}}");
    BAD("/hints/0/1/0/TestLessThan/extra","0");
    BAD("/hints/0/1/0/TestLessThan/lhs","{\"Deref\":" AP ",\"Immediate\":\"0x1\"}");
    BAD("/hints/0/1/0/TestLessThan/lhs/Immediate","\"-0xZ\"");
    BAD("/hints/0/1/0/TestLessThan/lhs/Immediate","\"+0x1\"");
    BAD("/hints/0/1/0/TestLessThan/dst/register","\"PC\"");
    BAD("/hints/0/1/0/TestLessThan/dst/offset","32768");
    BAD("/hints/0/1/0/TestLessThan/dst/offset","4294967296");
    BAD("/hints/0/1/2/TestLessThan/lhs/BinOp/op","\"Div\"");
    BAD("/hints/0/1/2/TestLessThan/lhs/BinOp/b","{\"DoubleDeref\":[" AP ",0]}");
    BAD("/hints/0/1/6/TestLessThan/lhs/DoubleDeref/1","-32769");
#undef BAD
    for (int i = 1; i < argc; ++i) {
        struct json_object *j = json_object_from_file(argv[i]);
        const char *why;
        CvmClass *image = snos_load_class(engine,j,&why);
        if (why) fprintf(stderr,"%s: %s\n",argv[i],why);
        CHECK(image && !why);
        cvm_class_destroy(image);
        json_object_put(j);
    }
    cvm_engine_destroy(engine);
    puts("CASM execution, pricing and refusals passed");
}
