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

/* Reuse a dictionary key after writes, rotation, same-slot aliases
 * and a complete reset. A cached node always belongs to one tracker. */
static void dictionary_keys(const CvmProgram *p)
{
    static const size_t caps[] = {1,32,12,12,12,12};
    Cvm *v = cvm_new(p,caps,6,0);
    CvmHost host;
    CvmValue x, got;
    Felt key = {{7,0,0,0}}, other = {{7,0,1,0}}, k;
    size_t i, pass;
    assert(v && !cvm_dict_reserve(v,8,1));
    memset(&host,0,sizeof host);
    for (pass = 0; pass < 2; ++pass) {
        if (pass) cvm_reset(v);
        host.next_segment = 4;
        assert(!cvm_write(v,at(2,0),pointer(3)));
        assert(!cvm_write(v,at(2,1),number(0)));
        assert(!cvm_dict_new(v,&host,at(2,3)));
        assert(!cvm_write(v,at(2,3),pointer(3)));
        assert(!cvm_write(v,at(2,4),number(1)));
        assert(!cvm_dict_new(v,&host,at(2,6)));
        /* The key of the last pass is unknown again, also in a tree that
         * is no longer empty. */
        x = number(3);
        k = key;
        k.limb[0] = 11;
        assert(!cvm_dict_write(v,at(4,8),&k,&x));
        assert(!cvm_dict_read(v,at(4,0),&key,at(1,5)));
        got = cvm_read(v,at(1,5));
        assert(got.kind == CVM_FELT && !got.as.f.limb[0]);
        x = number(4+pass);
        assert(!cvm_dict_write(v,at(4,0),&key,&x));
        assert(!cvm_dict_read(v,at(4,0),&key,at(1,0)));
        got = cvm_read(v,at(1,0));
        assert(got.kind == CVM_FELT && got.as.f.limb[0] == 4+pass);
        x = number(8);
        for (i = 0; i < 3; ++i) {
            k = key;
            k.limb[0] = 8+i;
            assert(!cvm_dict_write(v,at(4,2+i),&k,&x));
        }
        assert(!cvm_dict_write(v,at(4,6),&key,&x));
        assert(!cvm_dict_read(v,at(4,0),&key,at(1,1)));
        got = cvm_read(v,at(1,1));
        assert(got.kind == CVM_FELT && got.as.f.limb[0] == 8);
        x = number(13);
        assert(!cvm_dict_write(v,at(5,0),&key,&x));
        assert(!cvm_dict_read(v,at(5,0),&key,at(1,2)));
        got = cvm_read(v,at(1,2));
        assert(got.kind == CVM_FELT && got.as.f.limb[0] == 13);
        assert(!cvm_dict_read(v,at(5,0),&other,at(1,3)));
        got = cvm_read(v,at(1,3));
        assert(got.kind == CVM_FELT && !got.as.f.limb[0]);
        assert(!cvm_dict_read(v,at(4,0),&key,at(1,4)));
        got = cvm_read(v,at(1,4));
        assert(got.kind == CVM_FELT && got.as.f.limb[0] == 8);
    }
    cvm_free(v);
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
    dictionary_keys(p);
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
