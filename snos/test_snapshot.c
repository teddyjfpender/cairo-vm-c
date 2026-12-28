/* Public, offline checks. Complete, independently anchored snapshots are
 * exercised by check-snapshot with a separate mainnet fixture archive. */
#include "snapshot.h"
#include <assert.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>

#define HEADER "{\"format\":\"snos-parent-v1\",\"classes\":1,\"accounts\":1,\"pricing\":\"chained\"}\n"
#define IMAGE "{\"hash\":\"0x1\",\"sierra\":1,\"casm\":{" \
    "\"prime\":\"0x800000000000011000000000000000000000000000000000000000000000001\"," \
    "\"bytecode\":[\"0x208b7fff7fff7ffe\"],\"hints\":[]," \
    "\"entry_points_by_type\":{\"EXTERNAL\":[{\"selector\":\"0x1\",\"offset\":0," \
    "\"builtins\":[]}],\"CONSTRUCTOR\":[],\"L1_HANDLER\":[]}}}\n"
#define ACCOUNT "{\"address\":\"0x1\",\"keys\":[\"0x1\"],\"proof\":{}}\n"

static void reject(CvmEngine *engine, const char *bytes, size_t n, size_t where) {
    SnosInput input = {.height=17,.parent_hash={{1}},.old_root={{2}}};
    unsigned char digest[32];
    SnosSnapshot *out = (SnosSnapshot *)&input;
    size_t line = SIZE_MAX;
    assert(EVP_Digest(bytes,n,digest,NULL,EVP_sha256(),NULL));
    digest[0] ^= 1;
    assert(snos_snapshot_open(engine,&input,bytes,n,digest,1,&out,&line));
    assert(!out && !line);
    digest[0] ^= 1;
    assert(snos_snapshot_open(engine,&input,bytes,n,digest,4,&out,&line));
    assert(!out && line == where);
}

int main(void) {
    CvmEngine *engine;
    assert(!cvm_engine_create(CVM_ABI_VERSION,0,&engine));
    assert(!snos_snapshot_registry(NULL));
    snos_snapshot_free(NULL);
#define BAD(x,line) reject(engine,x,sizeof(x)-1,line)
    BAD("",0);
    BAD("{}\n",1);
    BAD("{\"classes\":2,\"classes\":1,\"format\":\"snos-parent-v1\","
        "\"accounts\":1,\"pricing\":\"chained\"}\n",1);
    BAD(HEADER,2);
    BAD(HEADER IMAGE,3);
    BAD(HEADER IMAGE "{}\n{}",4);
    BAD(HEADER IMAGE "{}\n" ACCOUNT "{}\n",5);
    BAD(HEADER "{}\n{}\n{}\n",2);
    BAD(HEADER "{\"hash\":\"0x1\",\"sierra\":1.0,\"casm\":{}}\n{}\n{}\n",2);
    BAD(HEADER IMAGE "{}\n" ACCOUNT,4);
    BAD(HEADER IMAGE "{}\n{\"absent\":false}\n",4);
    BAD(HEADER IMAGE "{}\n{\"address\":\"0x1\",\"keys\":[\"0x1\"],\"proof\":{},"
        "\"absent\":true}\n",4);
#undef BAD
    cvm_engine_destroy(engine);
    puts("Snapshot framing, pin, ownership and opening rejection tests passed");
    return 0;
}
