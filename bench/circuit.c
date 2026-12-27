/* Reset, fill, evaluate and validate equal-length add_mod and mul_mod chains. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <time.h>
#include "cvm.h"
#include "builtin.h"
#include "modulo.h"
#include "circuit.h"

#ifdef NDEBUG
#error This driver requires assertions
#endif

typedef unsigned long Word;

static Word now(void)
{
    struct timespec t;
    assert(!clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t));
    return (Word)t.tv_sec*1000000000UL+(Word)t.tv_nsec;
}

static Word rng(void)
{
    static Word x = 98765;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return x;
}

static CvmAddr pos(long seg, Word off)
{
    CvmAddr a;
    a.seg = seg;
    a.off = off;
    return a;
}

static void write_num(Cvm *v, long seg, Word off, Word lo, Word hi)
{
    CvmValue n = {CVM_FELT, {{{0,0,0,0}}}};
    n.as.f.limb[0] = lo;
    n.as.f.limb[1] = hi;
    assert(!cvm_write(v,pos(seg,off),n));
}

static void write_ptr(Cvm *v, long seg, Word off, long target)
{
    CvmValue n = {CVM_PTR, {{{0,0,0,0}}}};
    n.as.p = pos(target,0);
    assert(!cvm_write(v,pos(seg,off),n));
}

static void sample(int width, Word n)
{
    Word start, i, j, k, hi, check = 0, trials = 32768/n;
    size_t caps[7];
    Felt z = {{0}};
    CvmProgram *program;
    Cvm *v;
    CvmAddr stop;
    CvmValue out;

    caps[0] = 1;
    caps[1] = 0;
    caps[2] = caps[3] = n*7;
    caps[4] = 8*n+8;
    caps[5] = caps[6] = 3*n;
    program = cvm_program(&z,1);
    assert(program);
    v = cvm_new(program,caps,7,0);
    assert(v);
    assert(!cvm_bind(v,2,CVM_ADD_MOD));
    assert(!cvm_bind(v,3,CVM_MUL_MOD));
    assert(!cvm_circuit_reserve(v,2*n));

    start = now();
    for (i = 0; i < trials; ++i) {
        cvm_reset(v);
        for (j = 0; j < 4; ++j) {
            if (width == 1) {
                write_num(v,3,j,j ? 0 : 17,0);
                write_num(v,4,j,j ? 0 : rng()%17,0);
                write_num(v,4,j+4,j ? 0 : 12,0);
            } else {
                /* Generate high bits first. Each input fits below the modulus. */
                hi = (rng()&0xffffffffUL)|0x80000000UL;
                write_num(v,3,j,rng()|1,hi);
                hi = rng()&0x7fffffffUL;
                write_num(v,4,j,rng(),hi);
                hi = rng()&0x7fffffffUL;
                write_num(v,4,j+4,rng(),hi);
            }
        }
        write_ptr(v,3,4,4);
        write_ptr(v,3,5,6);
        write_ptr(v,2,5,5);
        /* Both chains start at a. Each gate adds or multiplies by b. */
        for (j = 0; j < n; ++j) {
            for (k = 0; k < 2; ++k) {
                write_num(v,5+k,j*3,j ? 8*j+4*k : 0,0);
                write_num(v,5+k,j*3+1,4,0);
                write_num(v,5+k,j*3+2,8+8*j+4*k,0);
            }
        }
        assert(!cvm_eval_circuit(v,pos(2,0),n,pos(3,0),n));
        assert(!cvm_validate(v,2,&stop) && stop.off == 7*n);
        assert(!cvm_validate(v,3,&stop) && stop.off == 7*n);
        out = cvm_read(v,pos(4,8*n+4));
        assert(out.kind == CVM_FELT);
        check += out.as.f.limb[0];
    }
    printf("circuit-%d-%lu %.3f %lu\n",width,n,(now()-start)/(double)trials,check);
    cvm_free(v);
    cvm_program_free(program);
}

int main(void)
{
    sample(1,1);
    sample(1,32);
    sample(6,1);
    sample(6,32);
    return 0;
}
