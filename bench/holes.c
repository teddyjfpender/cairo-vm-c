/* What counting memory holes costs. One contract call of 15,007 steps, RUNS
 * times, with or without CVM_COUNT_HOLES. bench/steps.py runs it.
 *
 *     holes 0|1 RUNS
 */
#include "engine.h"
#include "starknet_0_14_4.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    /* The arithmetic loop of bench/steps.c as a contract without a result. */
    static const char *const text[] = {
        "0x480680017fff8000", "0xea6",
        "0x48507fff7fff8000", "0x48127fff7fff8000", "0x482480017ffd8000",
        "0x800000000000011000000000000000000000000000000000000000000000000",
        "0x20680017fff7fff",
        "0x800000000000010fffffffffffffffffffffffffffffffffffffffffffffffd",
        "0x480a7ffa7fff8000", "0x480a7ffb7fff8000", "0x480680017fff8000", "0x0",
        "0x480a7ffc7fff8000", "0x480a7ffc7fff8000", "0x208b7fff7fff7ffe"};
    Felt code[15];
    CvmEngine *engine;
    CvmClass *image;
    CvmWorker *worker;
    CvmEntry entry;
    CvmRequest call;
    CvmReceipt r;
    size_t i, runs;
    if (argc != 3) return 2;
    runs = strtoul(argv[2],NULL,10);
    for (i = 0; i < 15; ++i) if (!felt_parse(code+i,text[i])) return 2;
    memset(&entry,0,sizeof entry);
    entry.kind = CVM_EXTERNAL;
    entry.selector.limb[0] = 1;
    if (cvm_engine_create(CVM_ABI_VERSION,0,&engine) ||
        cvm_class_compile(engine,code,15,NULL,0,&entry,1,&image) ||
        cvm_worker_create(engine,NULL,&worker)) return 1;
    memset(&call,0,sizeof call);
    call.rules = &starknet_0_14_4;
    call.mode = CVM_EXECUTE;
    call.code.metering = CVM_BY_GAS;
    call.contract.limb[0] = 1;
    call.code.image = image;
    call.kind = CVM_EXTERNAL;
    call.selector = entry.selector;
    call.gas = 100000;
    call.flags = argv[1][0] == '1' ? CVM_COUNT_HOLES : 0;
    memset(&r,0,sizeof r);
    for (i = 0; i < runs; ++i)
        if (cvm_worker_call(worker,&call,&r) != CVM_RETURNED) {
            fputs(cvm_reason_text(r.failure.reason),stderr);
            return 1;
        }
    printf("%lu\n",r.total.steps);
    cvm_worker_destroy(worker);
    cvm_class_destroy(image);
    cvm_engine_destroy(engine);
    return 0;
}
