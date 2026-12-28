/* Run the actual batch dispatcher and cache on every build. Only the
 * permutation is substituted on hosts without IFMA. The independent
 * expected cache processes exactly the scalar prefix, in row order. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "poseidon.h"
#include "poseidon_batch.h"

static unsigned batches;

static void counted_batch(Felt row[24])
{
#ifdef CVM_POSEIDON_BATCH
    cvm_poseidon_batch(row);
#else
    int i;
    for (i = 0; i < 24; i += 3) assert(cvm_poseidon(row+i,row+i));
#endif
    ++batches;
}

#ifndef CVM_POSEIDON_BATCH
#define CVM_POSEIDON_BATCH 8
#define SCALAR_LANES
#endif
/* Pull in the definitions so that the test can compare live entries
 * and cursors without exposing new production symbols. */
#include "../src/cache.c"
#define cvm_poseidon_batch counted_batch
#include "../src/builtin.c"
#undef cvm_poseidon_batch

static CvmAddr address(size_t off)
{
    CvmAddr a;
    a.seg = 2;
    a.off = off;
    return a;
}

static void same_cache(const CvmCache *a, const CvmCache *b)
{
    size_t i;
    assert(a->generation == b->generation && a->perm_mask == b->perm_mask);
    assert(!memcmp(a->perm_next,b->perm_next,sizeof a->perm_next));
    for (i = 0; i <= a->perm_mask; ++i) {
        assert(a->perm_tags[i] == b->perm_tags[i]);
        if (a->perm_tags[i] != a->generation) continue;
        assert(!memcmp(&a->permutations[i],&b->permutations[i],sizeof(Permutation)));
    }
}

enum Condition { COLD, REPEATED, WARM, LOCAL, SHORT, HOLE, POINTER, WRONG };

static void check_rows(CvmProgram *p, size_t slots, size_t rows, enum Condition mode,
                       size_t bad, size_t word, int fill)
{
    size_t caps[3] = {1,0,54};
    CvmCache *cache, *reference;
    Cvm *v;
    CvmAddr stop;
    CvmValue x, wrong;
    Felt input[9][3], output[9][3], expected[3];
    CvmError result, error;
    size_t i, j, reached, filled, used, misses;

    caps[2] = mode == SHORT ? 6*rows-3 : 6*rows;
    v = cvm_new(p,caps,3,0);
    cache = cvm_cache_new(slots);
    reference = cvm_cache_new(slots);
    assert(v && cache && reference && !cvm_bind(v,2,CVM_POSEIDON));
    cvm_use_cache(v,cache);
    /* Force cursor wrap, even in the no-eviction case. All rows share
     * a set since only a middle limb differs. */
    memset(cache->perm_next,254,sizeof cache->perm_next);
    memset(reference->perm_next,254,sizeof reference->perm_next);
    memset(input,0,sizeof input);
    memset(&wrong,0,sizeof wrong);
    for (i = 0; i < rows; ++i) {
        for (j = 0; j < 3; ++j) {
            input[i][j].limb[0] = j;
            input[i][j].limb[1] = mode == REPEATED ? i/2 : i;
            x.kind = CVM_FELT;
            x.as.f = input[i][j];
            if (i == bad && j == 1) {
                if (mode == HOLE) continue;
                if (mode == POINTER) {
                    x.kind = CVM_PTR;
                    x.as.p = address(0);
                }
            }
            assert(!cvm_write(v,address(6*i+j),x));
        }
        assert(cvm_poseidon(output[i],input[i]));
    }
    if (mode == WARM || mode == LOCAL) {
        assert(cvm_cached_poseidon(reference,expected,input[0]));
        if (mode == LOCAL) {
            assert(!cvm_deduce(v,address(3),&x));
            cvm_cache_clear(cache);
            cvm_cache_clear(reference);
        } else {
            assert(cvm_cached_poseidon(cache,expected,input[0]));
        }
    }
    used = rows*6-3;
    reached = filled = rows;
    error = CVM_OK;
    if (mode == WRONG) {
        /* Fail in the middle of a group after successful preflight.
         * No speculative later insertion, fill or eviction may survive. */
        wrong.kind = CVM_FELT;
        wrong.as.f = output[bad][word];
        wrong.as.f.limb[0] ^= 1;
        assert(!cvm_write(v,address(6*bad+3+word),wrong));
        if (bad == rows-1) used += word+1;
        reached = bad+1;
        filled = bad;
        error = CVM_BUILTIN;
    } else if (mode == POINTER || mode == HOLE) {
        reached = filled = bad;
        error = mode == HOLE ? CVM_MISSING : CVM_BUILTIN;
    } else if (mode == SHORT) {
        error = CVM_LIMIT;
        filled = rows-1;
    }

    batches = 0;
    result = fill ? cvm_complete(v,2,&stop) : cvm_validate(v,2,&stop);
    assert(result == error);
    misses = rows - (mode == WARM || mode == LOCAL);
#ifdef CVM_IFMA_RUNTIME
    if (cvm_poseidon_width() != 8) misses = 0;
#endif
    assert(batches == (unsigned)(misses >= 3 && mode != SHORT &&
                                 mode != POINTER && mode != HOLE));
    if (!error) assert(stop.seg == 2 && stop.off == rows*6);
    /* Completion extends a whole row before checking its outputs.
     * Even a failing last output leaves that extension in place. */
    if (fill && (!error || (mode == WRONG && bad+1 == rows))) used = rows*6;
    assert(cvm_size(v,2) == used);
    /* A local hit bypasses the worker cache even after a worker clear. */
    for (i = mode == LOCAL ? 1 : 0; i < reached; ++i) {
        assert(cvm_cached_poseidon(reference,expected,input[i]));
        assert(!memcmp(expected,output[i],sizeof expected));
    }
    same_cache(cache,reference);
    for (i = rows; i < CVM_RESULTS; ++i)
        assert(v->results->kind[i] == CVM_NONE);
    for (i = 0; i < rows; ++i) {
        assert(v->results->kind[i] == (i < reached ? CVM_POSEIDON : CVM_NONE));
        if (i < reached) {
            assert(!memcmp(v->results->slots[i].input,input[i],sizeof input[i]));
            assert(!memcmp(v->results->slots[i].output,output[i],sizeof output[i]));
        }
        for (j = 0; j < 3 && 6*i+3+j < caps[2]; ++j) {
            x = cvm_read(v,address(6*i+3+j));
            if (mode == WRONG && i == bad && j == word)
                assert(cvm_equal(&x,&wrong));
            else if (fill && (i < filled || (mode == WRONG && i == bad && j < word)))
                assert(x.kind == CVM_FELT && !memcmp(&x.as.f,&output[i][j],sizeof(Felt)));
            else
                assert(!x.kind);
        }
    }
    cvm_use_cache(v,NULL);
    cvm_cache_free(cache);
    cvm_cache_free(reference);
    cvm_free(v);
}

/* Give ASan an exact allocation boundary immediately after every tail. */
static void check_many(void)
{
    static const Felt p = {{1,0,0,0x0800000000000011UL}};
    Felt *a, expected[51];
    size_t i, n, bytes;

    assert(cvm_poseidon_many(NULL,0) && !cvm_poseidon_many(NULL,1));
    assert(!cvm_poseidon_many(expected,(size_t)-1 / sizeof(Felt) / 3 + 1));
    for (n = 1; n <= 17; ++n) {
        bytes = 3 * n * sizeof(Felt);
        a = (Felt *)calloc(3 * n, sizeof(Felt));
        assert(a);
        for (i = 0; i < 3*n; ++i) a[i].limb[0] = i;
        a[3*n-1] = p;
        memcpy(expected,a,bytes);
        assert(!cvm_poseidon_many(a,n) && !memcmp(expected,a,bytes));
        --a[3*n-1].limb[0];
        for (i = 0; i < 3*n; i += 3)
            assert(cvm_poseidon(expected+i,a+i));
        assert(cvm_poseidon_many(a,n) && !memcmp(expected,a,bytes));
        free(a);
    }
}

int main(void)
{
    static const Felt code = {{0x480080027fff8000UL,0,0,0}};
    static const size_t sizes[] = {1,8,128};
    CvmProgram *p = cvm_program(&code,1);
    size_t n, rows, bad, word;
    int fill;

    assert(p);
    check_many();
    for (n = 0; n < sizeof sizes / sizeof sizes[0]; ++n)
        for (fill = 0; fill < 2; ++fill) {
            /* Two misses stay scalar, three through seven use only
             * the real prefix of a batch. Include cache hits before
             * each tail and use exact capacities to catch overreads. */
            for (rows = 2; rows <= 8; ++rows) {
                check_rows(p,sizes[n],rows,COLD,0,0,fill);
                check_rows(p,sizes[n],rows,REPEATED,0,0,fill);
                check_rows(p,sizes[n],rows+1,WARM,0,0,fill);
                check_rows(p,sizes[n],rows+1,LOCAL,0,0,fill);
                check_rows(p,sizes[n],rows,SHORT,0,0,fill);
                for (bad = 0; bad < rows; ++bad) {
                    check_rows(p,sizes[n],rows,HOLE,bad,0,fill);
                    check_rows(p,sizes[n],rows,POINTER,bad,0,fill);
                    for (word = 0; word < 3; ++word)
                        check_rows(p,sizes[n],rows,WRONG,bad,word,fill);
                }
            }
        }
    cvm_program_free(p);
#ifdef SCALAR_LANES
    puts("Poseidon dispatcher: scalar lanes, ordered failures and cache snapshots passed");
#else
    printf("Poseidon dispatcher: width %lu, ordered failures and cache snapshots passed\n",
           (unsigned long)cvm_poseidon_width());
#endif
    return 0;
}
