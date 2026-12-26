/* Link with build/libcvm.a. Load a simple absolute-entry CairoZero main,
 * return one output value, then validate the returned stop pointer. */
#include <stdio.h>
#include "runner.h"

int main(void)
{
    /* [ap] = 42, ap++
     * [ap-1] = [[fp-3]]
     * [ap] = [fp-3] + 1, ap++
     * ret */
    static const Felt code[] = {
        {{0x480680017fff8000UL,0,0,0}}, {{42,0,0,0}},
        {{0x400280007ffd7fffUL,0,0,0}},
        {{0x482680017ffd8000UL,0,0,0}}, {{1,0,0,0}},
        {{0x208b7fff7fff7ffeUL,0,0,0}}
    };
    static const CvmBuiltin names[] = {CVM_OUTPUT};
    const CvmConfig cfg = {"small",names,1,0,0,0,0,0};
    const size_t caps[] = {6,8,1,0,0};
    CvmRunner q;
    CvmProgram *p;
    Cvm *v;
    CvmError err;
    size_t done, base;
    CvmAddr output = {2,0};
    CvmValue x;
    char hex[FELT_HEX_SIZE];
    if (cvm_prepare_runner(&q,&cfg)) return 1;
    p = cvm_program(code,sizeof code/sizeof *code);
    if (!p) return 1;
    v = cvm_new(p,caps,sizeof caps/sizeof *caps,0);
    if (!v) { cvm_program_free(p); return 1; }
    err = cvm_initialize(v,&q);
    if (!err) err = cvm_run(v,16,&q.target,NULL,&done,1);
    if (!err) err = cvm_finish(v,&q,&base);
    if (!err) {
        x = cvm_read(v,output);
        if (x.kind != CVM_FELT) err = CVM_OPERAND;
        else {
            felt_hex(hex,&x.as.f);
            printf("%lu steps, output %s\n",(unsigned long)done,hex);
        }
    }
    if (err) fprintf(stderr,"%s\n",cvm_error(err));
    cvm_free(v);
    cvm_program_free(p);
    return err ? 1 : 0;
}
