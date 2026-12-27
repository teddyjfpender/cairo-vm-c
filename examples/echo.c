/* Compile a contract, call it and read the receipt. The contract returns its
 * arguments. docs/host.md has the next steps: storage and nested calls. */
#include "engine.h"
#include "starknet_0_14_4.h"
#include <stdio.h>
#include <string.h>

int main(void)
{
    static const Felt code[] = {
        {{0x480a7ffa7fff8000UL,0,0,0}}, /* gas */
        {{0x480a7ffb7fff8000UL,0,0,0}}, /* syscall pointer */
        {{0x480680017fff8000UL,0,0,0}}, {{0,0,0,0}}, /* success */
        {{0x480a7ffc7fff8000UL,0,0,0}}, /* start of the arguments */
        {{0x480a7ffd7fff8000UL,0,0,0}}, /* and their end */
        {{0x208b7fff7fff7ffeUL,0,0,0}}  /* return */
    };
    CvmEngine *engine = NULL;           /* one per program */
    CvmClass *image = NULL;             /* one per contract class */
    CvmWorker *worker = NULL;           /* one per thread */
    CvmEntry entry;
    CvmRequest call;
    CvmReceipt receipt;
    Felt arg = {{42,0,0,0}};
    int failed;
    memset(&entry,0,sizeof entry);
    entry.kind = CVM_EXTERNAL;
    entry.selector.limb[0] = 1;
    memset(&call,0,sizeof call);
    call.rules = &starknet_0_14_4;
    call.code.metering = CVM_BY_GAS;    /* Sierra 1.7 or later */
    call.mode = CVM_EXECUTE;
    call.kind = CVM_EXTERNAL;
    call.contract.limb[0] = 1;
    call.selector = entry.selector;
    call.args = &arg;
    call.count = 1;
    call.gas = 11000;
    failed = cvm_engine_create(CVM_ABI_VERSION,0,&engine) ||
        cvm_class_compile(engine,code,7,NULL,0,&entry,1,&image,NULL) ||
        cvm_worker_create(engine,NULL,&worker);
    if (failed) puts("setup failed");
    else {
        call.code.image = image;
        failed = cvm_worker_call(worker,&call,&receipt) != CVM_RETURNED;
        if (failed) puts(cvm_reason_text(receipt.failure.reason));
        else printf("echo %lu, %lu steps, %lu gas used\n",receipt.result[0].limb[0],
                    receipt.total.steps,receipt.gas_used);
    }
    cvm_worker_destroy(worker);
    cvm_class_destroy(image);
    cvm_engine_destroy(engine);
    return failed;
}
