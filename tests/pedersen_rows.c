/* Count divisions in the production kernel, without adding counters
 * or exporting instrumentation in the library. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "internal.h"

static unsigned divisions, refuse;
static int counted_div(Felt *out, const Felt *x, const Felt *y)
{
    static const Felt nil = {{0,0,0,0}};
    ++divisions;
    if (refuse) {
        refuse = 0;
        return felt_div(out,x,&nil);
    }
    return felt_div(out,x,y);
}
#define felt_div counted_div
#include "../src/curve.c"
#undef felt_div

static void inputs(Felt pairs[66])
{
    size_t i;
    memset(pairs,0,66*sizeof *pairs);
    for (i = 0; i < 33; ++i) {
        pairs[2*i].limb[0] = i/5 + 9;
        pairs[2*i+1].limb[0] = 27*i + 3;
        pairs[2*i+1].limb[3] = (i%8) << 56;
    }
}

static void check_public(const Felt *pairs, const Felt *want, CvmPedersenTable *table)
{
    Felt output[33];
    size_t n;
    for (n = 1; n <= 33; ++n) {
        divisions = 0;
        assert(cvm_pedersen_many(output,pairs,n,table));
        assert(!memcmp(output,want,n*sizeof *want));
#ifdef CVM_USE_INT128
        assert(divisions == (n+15)/16);
#else
        assert(divisions == n);
#endif
    }
#ifdef CVM_USE_INT128
    /* A refused group inversion must fall back before any write. */
    refuse = 1;
    assert(cvm_pedersen_many(output,pairs,33,table));
    assert(!refuse && !memcmp(output,want,sizeof output));
#endif
}

enum Mode { GOOD, BAD, HOLE, SHORT, REPEATED, WARM, REFUSE };

static void check_segment(CvmProgram *p, CvmPedersenTable *table, size_t n,
                          enum Mode mode, size_t bad, int fill,
                          const Felt *pairs, const Felt *want)
{
    size_t caps[3] = {1,0,99};
    CvmAddr a = {2,0}, stop;
    CvmValue cell, result;
    Cvm *v;
    CvmError error;
    size_t i, j, row, done;

    caps[2] = 3*n - (mode == SHORT);
    v = cvm_new(p,caps,3,0);
    assert(v && !cvm_bind(v,2,CVM_PEDERSEN));
    cvm_use_table(v,table);
    cell.kind = CVM_FELT;
    for (i = 0; i < n; ++i) {
        row = mode == REPEATED ? i/2 : i;
        for (j = 0; j < 2; ++j) {
            if (mode == HOLE && i == bad && j == 1) continue;
            a.off = 3*i+j;
            cell.as.f = pairs[2*row+j];
            assert(!cvm_write(v,a,cell));
        }
        a.off = 3*i+2;
        if (mode == WARM) assert(!cvm_deduce(v,a,&result));
        if (mode == BAD && i == bad) {
            cell.as.f = want[i];
            cell.as.f.limb[0] ^= 1;
            assert(!cvm_write(v,a,cell));
        }
    }
    divisions = 0;
#ifdef CVM_USE_INT128
    refuse = mode == REFUSE;
#endif
    error = fill ? cvm_complete(v,2,&stop) : cvm_validate(v,2,&stop);
    refuse = 0;
    if (mode == HOLE) assert(error == CVM_MISSING);
    else if (mode == BAD) assert(error == CVM_BUILTIN);
    else if (mode == SHORT) assert(error == CVM_LIMIT);
    else assert(!error && stop.off == 3*n && stop.seg == 2);
#ifdef CVM_USE_INT128
    if (mode == GOOD) assert(divisions == (n+15)/16);
    if (mode == REFUSE) assert(divisions == n+1);
#endif
    done = mode == HOLE || mode == BAD ? bad : n - (mode == SHORT);
    for (i = 0; i < n && 3*i+2 < caps[2]; ++i) {
        row = mode == REPEATED ? i/2 : i;
        a.off = 3*i+2;
        result = cvm_read(v,a);
        if (mode == BAD && i == bad) continue;
        if (fill && i < done) {
            assert(result.kind == CVM_FELT);
            assert(!memcmp(&result.as.f,want+row,sizeof *want));
        } else assert(!result.kind);
        if (i < done && i < CVM_PAIRS) {
            assert(v->pairs->valid & (1UL << i));
            assert(!memcmp(v->pairs->slots[i].input,pairs+2*row,2*sizeof *want));
            assert(!memcmp(&v->pairs->slots[i].output,want+row,sizeof *want));
        }
    }
    cvm_free(v);
}

int main(void)
{
    static const Felt code = {{0x480080027fff8000UL,0,0,0}};
    CvmProgram *p = cvm_program(&code,1);
    CvmPedersenTable *table = cvm_pedersen_table_new();
    Felt pairs[66], want[33];
    size_t i;
    int fill;

    assert(p && table);
    inputs(pairs);
    for (i = 0; i < 33; ++i) assert(cvm_pedersen(want+i,pairs+2*i));
    check_public(pairs,want,table);
    for (fill = 0; fill < 2; ++fill) {
        for (i = 1; i <= 33; ++i)
            check_segment(p,table,i,GOOD,0,fill,pairs,want);
        for (i = 0; i < 17; ++i) {
            check_segment(p,table,17,BAD,i,fill,pairs,want);
            check_segment(p,table,17,HOLE,i,fill,pairs,want);
        }
        for (i = SHORT; i <= REFUSE; ++i)
            check_segment(p,table,17,(enum Mode)i,0,fill,pairs,want);
    }
    cvm_pedersen_table_free(table);
    cvm_program_free(p);
    puts("Pedersen groups: inversion counts, cache, tails and ordered failures passed");
    return 0;
}
