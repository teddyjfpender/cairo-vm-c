/* Execute three different syscall packets. Read our own tentative write,
 * emit the value, then return it. No archive or runtime compiler required. */
#include <assert.h>
#include <string.h>
#include "frame.h"

static const CvmWord code[] = {
    0x480680017fff8000UL, 0,       /* StorageWrite */
    0x400280007ffb7fffUL,          /* system[0] = [ap-1] */
    0x400380017ffb7ffaUL,          /* system[1] = [fp-6] (gas) */
    0x480680017fff8000UL, 0,       /* domain */
    0x400280027ffb7fffUL,
    0x480280007ffc8000UL,          /* calldata[0] = key */
    0x400280037ffb7fffUL,
    0x480280017ffc8000UL,          /* calldata[1] = value */
    0x400280047ffb7fffUL,
    0x480680017fff8000UL, 0,       /* PC 11, StorageRead */
    0x400280077ffb7fffUL,
    0x480280057ffb8000UL,          /* prior response gas */
    0x400280087ffb7fffUL,
    0x480680017fff8000UL, 0,
    0x400280097ffb7fffUL,
    0x480280007ffc8000UL,
    0x4002800a7ffb7fffUL,
    0x480680017fff8000UL, 0,       /* PC 21, EmitEvent */
    0x4002800e7ffb7fffUL,
    0x4802800b7ffb8000UL,
    0x4002800f7ffb7fffUL,
    0x400380107ffb7ffcUL,          /* keys = calldata */
    0x400380117ffb7ffdUL,
    0x482680017ffb8000UL, 13,      /* data = system[13..14] */
    0x400280127ffb7fffUL,
    0x482680017ffb8000UL, 14,
    0x400280137ffb7fffUL,
    0x480280147ffb8000UL,          /* PC 34, final gas */
    0x482680017ffb8000UL, 22,      /* final system pointer */
    0x480680017fff8000UL, 0,       /* success flag */
    0x482680017ffb8000UL, 13,      /* result span */
    0x482680017ffb8000UL, 14,
    0x208b7fff7fff7ffeUL
};

#define LENGTH (sizeof code / sizeof *code)

static CvmSeed seed(long seg, size_t off, long target, CvmWord n)
{
    CvmSeed s;
    memset(&s,0,sizeof s);
    s.at.seg = seg;
    s.at.off = off;
    if (target < 0) {
        s.value.kind = CVM_FELT;
        s.value.as.f.limb[0] = n;
    } else {
        s.value.kind = CVM_PTR;
        s.value.as.p.seg = target;
        s.value.as.p.off = n;
    }
    return s;
}

static void check(Cvm *v, CvmFrame *f, const CvmHints *h, int fast,
                  size_t budget, int accept)
{
    CvmRegs trace[64];
    CvmError rc;
    CvmValue value;
    size_t n;
    rc = cvm_frame(v,f,h,budget,fast ? NULL : trace,&n,fast);
    if (!accept) {
        assert(rc && !f->calls && !f->write_count && !f->event_count);
        assert(!f->gas_left && !f->result.begin.seg && !f->result.end.seg);
        return;
    }
    assert(!rc && n == 33 && f->gas_left == 90 && f->calls == 3);
    assert(f->write_count == 1 && f->writes[0].key.limb[0] == 9);
    assert(f->state[0].value.limb[0] == 5 && f->writes[0].value.limb[0] == 77);
    assert(f->event_count == 1 && f->events[0].keys.begin.seg == 4);
    assert(f->events[0].keys.begin.off == 0 && f->events[0].keys.end.off == 2);
    assert(f->events[0].data.begin.seg == 3 && f->events[0].data.begin.off == 13);
    assert(f->result.begin.seg == 3 && f->result.begin.off == 13 && f->result.end.off == 14);
    value = cvm_read(v,f->result.begin);
    assert(value.kind == CVM_FELT && value.as.f.limb[0] == 77);
}

enum Fault { VALID, FORGED_GAS, HOLE, TRUNCATED };

static void exercise(Cvm *v, const CvmHints *h, int fast, enum Fault fault)
{
    CvmFrame f, other;
    CvmSeed s[14];
    CvmSlot state, write;
    CvmEvent event;
    memset(&f,0,sizeof f);
    memset(&state,0,sizeof state);
    state.key.limb[0] = 9;
    state.value.limb[0] = 5;
    f.state = &state;
    f.writes = &write;
    f.events = &event;
    f.state_count = f.write_capacity = f.event_capacity = 1;
    f.write_cost = 5;
    f.read_cost = 3;
    f.emit_cost = 2;
    f.initial.ap = f.initial.fp = 6;
    f.system.seg = 3;
    f.stop.seg = 6;
    f.next_segment = 7;
    s[0] = seed(1,0,-1,100);
    s[1] = seed(1,1,3,0);
    s[2] = seed(1,2,4,0);
    s[3] = seed(1,3,4,2);
    s[4] = seed(1,4,5,0);
    s[5] = seed(1,5,6,0);
    s[6] = seed(4,0,-1,9);
    s[7] = seed(4,1,-1,77);
    s[8] = seed(0,LENGTH,2,0);
    f.seeds = s;
    f.seed_count = 9;
    if (fault == HOLE || fault == TRUNCATED) {
        size_t done;
        s[7].value.as.f.limb[0] = 9;
        assert(cvm_frame(v,&f,h,33,NULL,&done,fast) == CVM_MISSING);
        assert(!f.calls && !f.write_count && !f.event_count);
        return;
    }
    if (fault == FORGED_GAS) {
        s[7].value.as.f.limb[0] = 101;
        check(v,&f,h,fast,33,0);
        return;
    }
    check(v,&f,h,fast,33,1);
    check(v,&f,h,fast,32,0);  /* all writes and events, no RET */
    /* An unopened key cannot enter the journal even when written first. */
    other = f;
    other.state_count = 0;
    check(v,&other,h,fast,33,0);
    other = f;
    other.event_capacity = 0;
    check(v,&other,h,fast,33,0);
    other = f;
    other.emit_cost = 93;
    check(v,&other,h,fast,33,0);
    /* The same terminal words must not validate an empty execution. */
    other = f;
    other.initial.pc = other.stop;
    other.initial.ap = 11;
    other.seed_count = 14;
    s[9] = seed(1,6,-1,100);
    s[10] = seed(1,7,3,0);
    s[11] = seed(1,8,-1,0);
    s[12] = seed(1,9,4,0);
    s[13] = seed(1,10,4,0);
    check(v,&other,h,fast,0,0);
    s[4].value.as.p.off = 52;
    check(v,&f,h,fast,33,0);
    s[4].value.as.p.off = 0;
    s[8].value.as.p.seg = 4;
    check(v,&f,h,fast,33,0);
    s[8].value.as.p.seg = 2;
    f.seed_count = 10;
    s[9] = seed(1,31,-1,7);
    check(v,&f,h,fast,33,0);
    s[9] = seed(3,23,-1,7);
    check(v,&f,h,fast,33,0);
    s[9] = seed(4,2,-1,7);
    check(v,&f,h,fast,33,0);
    s[9] = seed(6,0,-1,7);
    check(v,&f,h,fast,33,0);
    f.seed_count = 9;
    check(v,&f,h,fast,33,1);
}

/* The immutable image and adjacent mutable segments must stay isolated
 * across sparse assignments and repeated resets. */
static void reservations(const CvmProgram *p)
{
    size_t caps[] = {LENGTH,0,0,0};
    Cvm *v;
    CvmSeed a, b, c;
    CvmValue x;
    v = cvm_new(p,caps,4,0);
    assert(v);
    a = seed(0,LENGTH,-1,10);
    assert(cvm_write(v,a.at,a.value) == CVM_LIMIT);
    cvm_reset(v);
    cvm_free(v);
    caps[0] += 1;
    caps[1] = 256;
    caps[3] = (size_t)-1 / sizeof(CvmValue);
    assert(!cvm_new(p,caps,4,0));
    caps[3] = 2;
    v = cvm_new(p,caps,4,0);
    assert(v);
    b = seed(1,255,-1,11);
    c = seed(3,0,-1,12);
    assert(!cvm_write(v,a.at,a.value));
    assert(!cvm_write(v,b.at,b.value));
    assert(!cvm_write(v,c.at,c.value));
    x = cvm_read(v,a.at);
    assert(x.as.f.limb[0] == 10);
    x = cvm_read(v,b.at);
    assert(x.as.f.limb[0] == 11);
    x = cvm_read(v,c.at);
    assert(x.as.f.limb[0] == 12);
    cvm_reset(v);
    ++c.at.off;
    assert(!cvm_write(v,c.at,c.value));
    --c.at.off;
    x = cvm_read(v,c.at);
    assert(x.kind == CVM_EMPTY && !x.as.f.limb[0]);
    assert(cvm_read(v,a.at).kind == CVM_EMPTY);
    assert(cvm_read(v,b.at).kind == CVM_EMPTY);
    cvm_free(v);
}

static void run(enum Fault fault)
{
    Felt words[LENGTH];
    size_t caps[] = {LENGTH+1,32,0,24,3,0,1};
    size_t pcs[] = {11,21,34}, offsets[] = {0,7,14};
    CvmHint ops[3];
    CvmProgram *p;
    CvmHints *h;
    Cvm *v;
    size_t i;
    memset(words,0,sizeof words);
    for (i = 0; i < LENGTH; ++i) words[i].limb[0] = code[i];
    assert(felt_parse(words+1,"0x53746f726167655772697465"));
    assert(felt_parse(words+12,"0x53746f7261676552656164"));
    assert(felt_parse(words+22,"0x456d69744576656e74"));
    /* A well-formed RET must still reject returning arbitrary extra gas. */
    if (fault == FORGED_GAS) words[34].limb[0] = 0x480280017ffc8000UL;
    /* Omit system[4] either within the packet or beyond its used end. */
    if (fault == HOLE) words[10].limb[0] = 0x400280057ffb7fffUL;
    if (fault == TRUNCATED) words[10] = words[8];
    p = cvm_program(words,LENGTH);
    assert(p);
    reservations(p);
    memset(ops,0,sizeof ops);
    for (i = 0; i < 3; ++i) {
        ops[i].pc = pcs[i];
        ops[i].kind = CVM_SYSCALL;
        ops[i].args[0].kind = CVM_ADD_IMM;
        ops[i].args[0].a.fp = 1;
        ops[i].args[0].a.offset = -5;
        ops[i].args[0].imm.limb[0] = offsets[i];
    }
    h = cvm_hints(p,ops,3);
    v = cvm_new(p,caps,7,0);
    assert(v && h);
    cvm_require_v4(v,1);
    exercise(v,h,0,fault);
    exercise(v,h,1,fault);
    cvm_free(v);
    cvm_hints_free(h);
    cvm_program_free(p);
}

int main(void)
{
    run(VALID);
    run(FORGED_GAS);
    run(HOLE);
    run(TRUNCATED);
    return 0;
}
