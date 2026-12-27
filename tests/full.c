/* A machine that stops at a limit says what was full, whoever noticed it. */
#include <assert.h>
#include <string.h>
#include "circuit.h"
#include "dict.h"
#include "internal.h"

enum { SMALL = 2, INFO, ARENA, ROOM, SEGMENTS };

static CvmValue number(CvmWord n)
{
    CvmValue x = {CVM_FELT, {{{0,0,0,0}}}};
    x.as.f.limb[0] = n;
    return x;
}

static CvmAddr at(long seg, CvmWord off)
{
    CvmAddr a;
    a.seg = seg;
    a.off = off;
    return a;
}

static CvmValue pointer(long seg)
{
    CvmValue x = {CVM_PTR, {{{0,0,0,0}}}};
    x.as.p = at(seg,0);
    return x;
}

static int says(const Cvm *v, CvmError e, long what)
{
    long full = *v->full;
    *v->full = -100;
    return e == CVM_LIMIT && full == what;
}

int main(void)
{
    static const size_t caps[SEGMENTS] = {2,8,2,9,9,9};
    Felt code = {{0x208b7fff7fff7ffeUL,0,0,0}};
    CvmProgram *p;
    CvmHost host;
    CvmHints *h;
    CvmHint alloc, dict;
    CvmAddr stop;
    CvmValue x;
    Cvm *v;
    p = cvm_program(&code,1);
    assert(p);
    v = cvm_new(p,caps,SEGMENTS,0);
    assert(v && !cvm_dict_reserve(v,1,1) && !cvm_circuit_reserve(v,3));
    memset(&host,0,sizeof host);
    *v->full = -100;

    /* A write, a deduced cell and a builtin that ends in half an instance. */
    assert(says(v,cvm_write(v,at(1,8),number(1)),1));
    assert(says(v,cvm_write(v,at(SMALL,2),number(1)),SMALL));
    assert(!cvm_bind(v,SMALL,CVM_PEDERSEN));
    assert(!cvm_write(v,at(SMALL,0),number(1)) && !cvm_write(v,at(SMALL,1),number(2)));
    assert(says(v,cvm_deduce(v,at(SMALL,2),&x),SMALL));
    assert(says(v,cvm_validate(v,SMALL,&stop),SMALL));

    /* Gates. */
    assert(says(v,cvm_eval_circuit(v,at(ROOM,0),4,at(ROOM,0),0),CVM_FULL_GATES));
    assert(says(v,cvm_eval_circuit(v,at(ROOM,0),2,at(ROOM,0),2),CVM_FULL_GATES));

    /* Segments, for an array and for a dictionary. */
    memset(&alloc,0,sizeof alloc);
    alloc.kind = CVM_ALLOC;
    host.next_segment = SEGMENTS;
    h = cvm_hints(p,&alloc,1);
    assert(h && says(v,cvm_hint_run(v,&alloc,&host),CVM_FULL_SEGMENTS));
    cvm_hints_free(h);
    assert(!cvm_bind(v,ARENA,CVM_ARENA));
    memset(&dict,0,sizeof dict);
    dict.kind = CVM_DICT_ALLOC;
    dict.args[0].kind = CVM_DEREF;
    assert(!cvm_write(v,at(1,0),pointer(ARENA)));
    host.next_segment = SEGMENTS;
    x = pointer(ARENA);
    x.as.p.off = 3;
    assert(!cvm_write(v,at(1,1),x));
    dict.args[0].a.offset = 1;
    assert(says(v,cvm_hint_run(v,&dict,&host),CVM_FULL_SEGMENTS));
    host.next_segment = ROOM;
    assert(!cvm_hint_run(v,&dict,&host) && host.next_segment == ROOM+1 && *v->full == -100);
    cvm_free(v);
    cvm_program_free(p);
    return 0;
}
