#include "verify.h"
#include <assert.h>
#include <stdio.h>

static void compare(Cvm *vm, int split) {
    CvmAddr oracle, actual;
    CvmError ref = cvm_validate(vm,3,&oracle);
    for (size_t n = 1; n <= SNOS_CHECK_LIMIT; ++n) {
        SnosChecks checks;
        check_begin(&checks,vm,n);
        assert(checks.count == (split && n > 1 ? n : 0));
        if (!checks.count) continue;
        CvmError status = check_finish(&checks,&actual);
        assert(status == ref);
        if (!ref) assert(SAME(oracle,actual));
    }
}

int main(void) {
    enum { LENGTH = 3*11 };
    CvmValue cells[LENGTH] = {0};
    Segment seg[4] = {[3]={.cap=LENGTH,.used=LENGTH,.data=cells,.builtin=CVM_PEDERSEN}};
    PairMemo memo = {0};
    CvmPedersenTable *table = cvm_pedersen_table_new();
    assert(table);
    Cvm vm = {.segments=seg,.count=4,.pairs=&memo,.table=table};
    for (size_t i = 0; i < LENGTH; i+=3) {
        cells[i].kind = cells[i+1].kind = CVM_FELT;
        cells[i].as.f.limb[0] = i;
        cells[i+1].as.f.limb[0] = i+1;
        assert(!cvm_deduce(&vm,(CvmAddr){3,i+2},cells+i+2));
    }
    compare(&vm,1);
    for (size_t i = 0; i < LENGTH; ++i) {
        cells[i].as.f.limb[0] ^= 1;
        compare(&vm,1);
        cells[i].as.f.limb[0] ^= 1;
        cells[i].kind = CVM_EMPTY;
        compare(&vm,1);
        cells[i].kind = CVM_FELT;
    }
    /* Multiple faults must give the serial error even across ranges. */
    cells[4].kind = CVM_EMPTY;
    cells[LENGTH-1].as.f.limb[0] ^= 1;
    compare(&vm,1);
    cells[4].kind = CVM_FELT;
    --seg[3].used;
    compare(&vm,1);
    --seg[3].used;
    compare(&vm,0);
    --seg[3].cap;
    compare(&vm,0);
    cvm_pedersen_table_free(table);
    puts("parallel fixed-layout checks match ordered VM validation");
}
