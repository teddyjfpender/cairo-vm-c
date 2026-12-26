/* Compile against either side of the PR. Identical feedback ASSERT_EQ
 * words, one copy per step. Export includes the image and stack with a
 * checksum sink. All timers measure process CPU time. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "hints.h"
#include "runner.h"

#define LENGTH 4096
#define PASSES 4000
#define CHECK(e) do { if (!(e)) { fprintf(stderr,"failure at line %d\n",__LINE__); exit(1); } } while (0)

static CvmError sum(void *ctx, CvmWord k, const Felt *x)
{
    CvmWord *s;
    s = ctx;
    *s += k ^ x->limb[0];
    return CVM_OK;
}

int main(void)
{
    static Felt code[LENGTH];
    const size_t caps[] = {LENGTH,LENGTH+1};
    CvmRegs r = {{0,0},1,1};
    CvmAddr a = {1,0};
    CvmValue x = {CVM_FELT,{{{37,0,0,0}}}};
    CvmRange ranges[2];
    CvmHost host = {2,NULL,NULL};
    Cvm *v;
    CvmProgram *p;
    CvmHints *h;
    CvmWord total, expected;
    size_t i, j, done;
    clock_t start;
    int hinted;

    for (i = 0; i < LENGTH; ++i) code[i].limb[0] = 0x48127fff7fff8000UL;
    p = cvm_program(code,LENGTH);
    v = cvm_new(p,caps,2,0);
    h = cvm_hints(p,NULL,0);
    CHECK(p && h && v);
    for (hinted = 0; hinted < 2; ++hinted) {
        start = clock();
        for (j = 0; j < PASSES; ++j) {
            cvm_reset(v);
            cvm_start(v,r);
            CHECK(!cvm_write(v,a,x));
            if (hinted)
                CHECK(!cvm_run_hinted(v,h,&host,LENGTH,NULL,NULL,&done,1));
            else CHECK(!cvm_run(v,LENGTH,NULL,NULL,&done,1));
            CHECK(done == LENGTH && cvm_regs(v).ap == LENGTH+1);
        }
        printf("%s %.4f ns/step\n",hinted ? "class" : "copy",
               1e9*(clock()-start)/CLOCKS_PER_SEC/PASSES/LENGTH);
    }
    CHECK(!cvm_ranges(v,NULL,ranges,2));
    expected = 0;
    for (i = 0; i < LENGTH; ++i) expected += (i+1) ^ code[i].limb[0];
    for (i = 0; i <= LENGTH; ++i) expected += (LENGTH+i+1) ^ 37UL;
    start = clock();
    for (j = 0; j < PASSES; ++j) {
        total = 0;
        CHECK(!cvm_relocate_memory(v,ranges,2,sum,&total) && total == expected);
    }
    printf("export %.4f ns/cell\n",1e9*(clock()-start)/CLOCKS_PER_SEC/PASSES/(2*LENGTH+1));
    cvm_hints_free(h);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
