#include <assert.h>
#include <string.h>
#include "block.h"

/* A valid empty transaction, an invalid call and an unreachable suffix.
 * The live suite also checks storage commits, real writes and nested calls. */
static void observe(void *data, size_t index, const RouteReceipt *receipt)
{
    size_t *counter;
    counter = data;
    assert(!receipt->steps && index == *counter);
    ++*counter;
}

int main(void)
{
    RouteContract contract;
    RouteVM *r;
    RouteReceipt last;
    RouteCall call;
    BlockTx tx[3];
    BlockCounts counts[3];
    size_t done, seen;

    memset(&contract,0,sizeof contract);
    memset(&call,0,sizeof call);
    memset(tx,0,sizeof tx);
    call.address.limb[0] = 7;
    r = route_new(&contract,1,NULL,0,NULL,NULL);
    assert(r);
    seen = 0;
    counts[1].steps = 123;
    tx[1].calls = &call;
    tx[1].count = 1;
    assert(route_block(r,tx,3,counts,&last,&done,observe,&seen) == CVM_MISSING);
    assert(done == 1 && seen == 1 && !counts[0].steps && counts[1].steps == 123);
    assert(!last.written && !last.emitted && !last.returned);
    assert(route_block(r,tx,1,counts,&last,&done,NULL,NULL) == CVM_OK && done == 1);
    assert(route_block(r,tx,2,NULL,&last,&done,NULL,NULL) == CVM_OPERAND && !done);
    assert(route_block(r,NULL,1,counts,&last,&done,NULL,NULL) == CVM_OPERAND && !done);
    assert(route_block(r,NULL,0,NULL,&last,&done,NULL,NULL) == CVM_OK && !done);
    route_free(r);
    return 0;
}
