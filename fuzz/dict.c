/* Dictionaries and the squash of their accesses, against a plain list.
 * Promises: a read gives the last value written to that key, and a squash
 * visits every access once, ordered by key and then by age. */
#include "input.h"
#include "builtin.h"
#include "dict.h"
#include "hints.h"

enum { STACK = 4096, ARENA = 3, FIRST = 4, DICTS = 3, LIST = 300, KEYS = 24 };
typedef struct { size_t dict; Felt key; CvmValue value; } Entry;

static Cvm *vm;
static size_t top;

static CvmValue number(Felt f)
{
    CvmValue x;
    x.kind = CVM_FELT;
    x.as.f = f;
    return x;
}

static CvmAddr at(size_t seg, size_t off)
{
    CvmAddr a;
    a.seg = (long)seg;
    a.off = off;
    return a;
}

/* Operands come from new stack cells. AP stays at 0. */
static CvmExpr operand(CvmValue x)
{
    CvmExpr e;
    memset(&e,0,sizeof e);
    PROMISE(!cvm_write(vm,at(1,top),x),"a new cell accepts a value");
    e.kind = CVM_DEREF;
    e.a.offset = (int)top++;
    return e;
}

static CvmExpr pointer(size_t seg, size_t off)
{
    CvmValue x;
    x.kind = CVM_PTR;
    x.as.p = at(seg,off);
    return operand(x);
}

static CvmError run(CvmHost *host, CvmHintKind kind, CvmExpr *args, int in, int out)
{
    CvmHint h;
    CvmError e;
    int i;
    memset(&h,0,sizeof h);
    h.kind = kind;
    for (i = 0; i < in; ++i) h.args[i] = args[i];
    for (i = 0; i < out; ++i) h.out[i].offset = (int)top+i;
    e = cvm_hint(vm,&h,host);
    if (!e) top += (size_t)out;
    return e;
}

static int equal(const CvmValue *a, const CvmValue *b)
{
    return a->kind == b->kind && (a->kind == CVM_PTR ?
        a->as.p.seg == b->as.p.seg && a->as.p.off == b->as.p.off :
        !memcmp(&a->as.f,&b->as.f,sizeof(Felt)));
}

static int before(const Felt *a, const Felt *b)
{
    int i;
    for (i = 3; i >= 0; --i) if (a->limb[i] != b->limb[i]) return a->limb[i] < b->limb[i];
    return 0;
}

static unsigned long last(void)
{
    CvmValue x;
    x = cvm_read(vm,at(1,top-1));
    PROMISE(x.kind == CVM_FELT && !(x.as.f.limb[1] | x.as.f.limb[2] | x.as.f.limb[3]),
            "a hint gives a small number");
    return x.as.f.limb[0];
}

static void squash(CvmHost *host, size_t seg, size_t first, size_t n)
{
    static size_t order[LIST];
    static Felt key[LIST];
    CvmExpr args[3];
    CvmValue x;
    size_t i, j, rc;
    int same, big;
    for (i = 0; i < n; ++i) {
        key[i] = cvm_read(vm,at(seg,3*(first+i))).as.f;
        for (j = i; j && before(key+i,key+order[j-1]); --j) order[j] = order[j-1];
        order[j] = i;
    }
    args[0] = pointer(seg,3*first);
    args[1] = operand(number(small(3*n)));
    args[2] = operand(number(small(n)));
    PROMISE(!run(host,CVM_DICT_SQUASH,args,3,2),"a list of accesses can be squashed");
    x = cvm_read(vm,at(1,top-2));
    big = key[order[n-1]].limb[2] || key[order[n-1]].limb[3];
    PROMISE(x.kind == CVM_FELT && x.as.f.limb[0] == (unsigned long)big,"the flag for big keys");
    x = cvm_read(vm,at(1,top-1));
    PROMISE(!memcmp(&x.as.f,key+order[0],sizeof *key),"the first key is the smallest");
    for (i = 0; i < n; ++i) {
        same = i+1 < n && !memcmp(key+order[i],key+order[i+1],sizeof *key);
        if (!i || memcmp(key+order[i],key+order[i-1],sizeof *key)) {
            rc = cvm_size(vm,FIRST+DICTS);
            args[0] = pointer(FIRST+DICTS,rc);
            PROMISE(!run(host,CVM_DICT_ACCESS,args,1,0),"each key has a first access");
            x = cvm_read(vm,at(FIRST+DICTS,rc));
            PROMISE(x.kind == CVM_FELT && x.as.f.limb[0] == order[i],"the oldest access is first");
        }
        PROMISE(!run(host,CVM_DICT_SKIP,NULL,0,1) && last() == (unsigned long)!same,
                "the loop ends with the last access of a key");
        if (same) {
            PROMISE(run(host,CVM_DICT_NEXT,NULL,0,1),"no key is left with accesses to come");
            PROMISE(!run(host,CVM_DICT_DELTA,NULL,0,1) && last() == order[i+1]-order[i]-1,
                    "the distance to the next access");
        } else if (i+1 < n) {
            PROMISE(run(host,CVM_DICT_DELTA,NULL,0,1),"no access is found after the last one");
            PROMISE(!run(host,CVM_DICT_NEXT,NULL,0,1),"another key follows");
            x = cvm_read(vm,at(1,top-1));
            PROMISE(!memcmp(&x.as.f,key+order[i+1],sizeof *key),"keys come in order");
        } else PROMISE(run(host,CVM_DICT_NEXT,NULL,0,1),"nothing follows the last key");
    }
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size)
{
    static const size_t caps[FIRST+DICTS+1] = {1,STACK,8,16,3*LIST,3*LIST,3*LIST,2*LIST};
    static const Felt code[1] = {{{0,0,0,0}}};
    static CvmProgram *program;
    static Entry list[KEYS];
    CvmHost host;
    CvmExpr args[3];
    CvmValue x, y, before_it;
    CvmError e;
    Felt key;
    Input in;
    size_t dicts, seen, i, n, len[DICTS];
    unsigned long seed;
    unsigned op;
    in.data = data;
    in.left = size;
    if (!vm) {
        program = cvm_program(code,1);
        vm = program ? cvm_new(program,caps,FIRST+DICTS+1,0) : NULL;
        PROMISE(vm && !cvm_bind(vm,ARENA,CVM_ARENA) && !cvm_dict_reserve(vm,KEYS,LIST),
                "a VM with dictionaries is created");
    }
    cvm_reset(vm);
    memset(&host,0,sizeof host);
    host.next_segment = FIRST;
    top = dicts = seen = 0;
    if (byte(&in) & 1) {
        /* One long list, which takes the counting sort when keys are bytes. */
        n = 1+(bytes(&in,2) % (LIST-1));
        op = 1+below(&in,255);
        seed = bytes(&in,2);
        for (i = 0; i < n; ++i) {
            key = narrow(small(mix(&seed)),op);
            if (byte(&in) & 128) key = value(&in);
            PROMISE(!cvm_write(vm,at(FIRST,3*i+2),number(key)) &&
                    !cvm_write(vm,at(FIRST,3*i),number(key)),"a list is written");
        }
        i = below(&in,8);
        if (i >= n) i = 0;
        squash(&host,FIRST,i,n-i);
        return 0;
    }
    while (in.left && top < STACK-8*LIST) {
        op = byte(&in);
        if (!dicts || (op < 24 && dicts < DICTS)) {
            args[0] = pointer(ARENA,3*(dicts+1));
            PROMISE(!run(&host,CVM_DICT_ALLOC,args,1,0) && host.next_segment == FIRST+dicts+1,
                    "a dictionary is created");
            len[dicts++] = 0;
            for (i = 0; i < 3; ++i) if (cvm_size(vm,ARENA) == 3*dicts+i)
                PROMISE(!cvm_write(vm,at(ARENA,3*dicts+i),i ? number(small(i == 1 ? dicts : 0)) :
                        cvm_read(vm,at(ARENA,0))),"the arena grows");
            continue;
        }
        n = op%dicts;
        if (op > 250) {
            if (len[n]) squash(&host,FIRST+n,0,len[n]);
            break;
        }
        if (len[n] == LIST-1) break;
        key = op & 32 ? value(&in) : small(op >> 6);
        for (i = 0; i < seen; ++i)
            if (list[i].dict == n && !memcmp(&list[i].key,&key,sizeof key)) break;
        x = i < seen ? list[i].value : number(small(0));
        args[0] = pointer(FIRST+n,3*len[n]);
        args[1] = operand(number(key));
        PROMISE(!cvm_write(vm,at(FIRST+n,3*len[n]),number(key)),"a key is written");
        if ((op & 12) == 12) { /* a read as before Cairo 1.0.0-rc0 */
            PROMISE(!run(&host,CVM_DICT_READ,args,2,1),"any key can be read");
            y = cvm_read(vm,at(1,top-1));
            PROMISE(equal(&x,&y),"an old read gives the last value");
            PROMISE(!cvm_write(vm,at(FIRST+n,3*len[n]+1),x) &&
                    !cvm_write(vm,at(FIRST+n,3*len[n]+2),x),"the access is written");
            ++len[n];
            continue;
        }
        if (!(op & 8)) {
            PROMISE(!run(&host,CVM_DICT_INIT,args,2,0),"an access starts");
            y = cvm_read(vm,at(FIRST+n,3*len[n]+1));
            PROMISE(equal(&x,&y),"a read gives the last value");
        }
        y = x;
        x = number(value(&in));
        if (op & 16) {
            x.kind = CVM_PTR;
            x.as.p = at(below(&in,8),byte(&in));
        }
        PROMISE(!cvm_write(vm,at(FIRST+n,3*len[n]+2),x),"a value is written");
        if (op & 8) { /* a write of that time */
            args[2] = operand(x);
            e = run(&host,CVM_DICT_WRITE,args,3,0);
            if (!e) {
                before_it = cvm_read(vm,at(FIRST+n,3*len[n]+1));
                PROMISE(equal(&y,&before_it),"an old write gives the value before it");
            }
            ++len[n];
        } else {
            args[0] = pointer(FIRST+n,3*++len[n]);
            args[1] = operand(x);
            e = run(&host,CVM_DICT_UPDATE,args,2,0);
        }
        PROMISE(e == (i == KEYS ? CVM_LIMIT : CVM_OK),"an update fits the reservation");
        if (e) break;
        list[i].dict = n;
        list[i].key = key;
        list[i].value = x;
        if (i == seen) ++seen;
        args[0] = pointer(FIRST+n,below(&in,64));
        PROMISE(!run(&host,CVM_DICT_INDEX,args,1,1) && last() == n,"the number of a dictionary");
    }
    return 0;
}
