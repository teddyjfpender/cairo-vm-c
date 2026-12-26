/* Compile once. The worker accepts a gross gas budget, executes the
 * selected entry point and lends the returned span until its next call. */
#include "engine.h"
#include <stdio.h>
#include <string.h>

int main(void)
{
    static const Felt code[] = {
        {{0x480a7ffa7fff8000UL,0,0,0}}, /* gas */
        {{0x480a7ffb7fff8000UL,0,0,0}}, /* system */
        {{0x480680017fff8000UL,0,0,0}}, {{0,0,0,0}}, /* success */
        {{0x480a7ffc7fff8000UL,0,0,0}}, /* calldata start */
        {{0x480a7ffd7fff8000UL,0,0,0}}, /* calldata end */
        {{0x208b7fff7fff7ffeUL,0,0,0}}
    };
    CvmEngine *engine = NULL;
    CvmClass *image = NULL;
    CvmWorker *worker = NULL;
    CvmLimits limits = {8,32,32,1,6,0,0,0,0,0,0,0};
    CvmEntry entry;
    CvmRequest request;
    CvmReceipt receipt;
    Felt arg = {{42,0,0,0}}, answer;
    int failed;
    memset(&entry,0,sizeof entry);
    entry.kind = CVM_EXTERNAL;
    memset(&request,0,sizeof request);
    request.gas = 11000;
    request.steps = 6;
    request.args = &arg;
    request.count = 1;
    failed = cvm_engine_create(CVM_ABI_VERSION,0,&engine) ||
        cvm_class_compile(engine,code,7,NULL,0,&entry,1,&image) ||
        cvm_worker_create(image,entry.kind,&entry.selector,CVM_PROFILE_LEAF,&limits,&worker) ||
        cvm_execute_call(worker,&request,&receipt) || receipt.panicked ||
        cvm_result_word(worker,0,&answer) || answer.limb[0] != 42;
    if (!failed) printf("echo %lu, %lu steps, %lu gas left\n",
                        answer.limb[0],(CvmWord)receipt.steps,receipt.gas_left);
    cvm_worker_destroy(worker);
    cvm_class_destroy(image);
    cvm_engine_destroy(engine);
    return failed;
}
