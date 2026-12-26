/* Deterministic nested timing with real hint execution. A child must
 * charge its own CPU even when the parent's callback excludes the child. */
#define CVM_CLOCK_TEST
static int stamp(unsigned long *out);
#include "../bench/contracts/window_clock.c"
#include <assert.h>

static CvmWord times[] = {100,110,120,135,145,160,182,185};
static size_t pos, fail;
static CvmError result;
static Cvm *parent, *child;
static CvmHints *hints;
static CvmHost inner, outer;
static CvmWord child_ns;

static int stamp(CvmWord *out)
{
    assert(pos < sizeof times / sizeof *times);
    *out = times[pos++];
    return pos != fail;
}

static CvmError nested(void *ctx, Cvm *v, CvmAddr p)
{
    size_t done;
    assert(!p.seg && !p.off);
    if (v == child) {
        assert(ctx == &inner);
        ++inner.next_segment;
        return result;
    }
    assert(v == parent && ctx == &outer);
    ++outer.next_segment;
    return window_time(child,hints,&inner,1,NULL,&done,&child_ns);
}

int main(void)
{
    Felt code = {{0x48127fff7fff8000UL,0,0,0}};
    CvmProgram *program;
    CvmHint row = {0};
    size_t caps[] = {1,2};
    CvmRegs start = {{0,0},1,1};
    CvmAddr at = {1,0};
    CvmValue x = {CVM_PTR,{{{0,0,0,0}}}};
    CvmError e;
    CvmWord ns;
    size_t done;
    program = cvm_program(&code,1);
    row.kind = CVM_SYSCALL;
    row.args[0].kind = CVM_DEREF;
    row.args[0].a.offset = -1;
    hints = cvm_hints(program,&row,1);
    parent = cvm_new(program,caps,2,0);
    child = cvm_new(program,caps,2,0);
    assert(program && hints && parent && child);
    inner.syscall = outer.syscall = nested;
    inner.context = &inner;
    outer.context = &outer;
    for (fail = 0; fail <= 9; ++fail) {
        pos = 0;
        inner.next_segment = outer.next_segment = 2;
        result = fail == 9 ? CVM_HINT : CVM_OK;
        cvm_reset(parent);
        cvm_reset(child);
        cvm_start(parent,start);
        cvm_start(child,start);
        x.as.p.seg = 0;
        x.as.p.off = 0;
        assert(!cvm_write(parent,at,x) && !cvm_write(child,at,x));
        e = window_time(parent,hints,&outer,1,NULL,&done,&ns);
        assert(outer.context == &outer && inner.context == &inner);
        assert(outer.syscall == nested && inner.syscall == nested);
        if (fail && fail < 9) {
            assert(e == CVM_LIMIT);
            continue;
        }
        assert(e == result && done == (size_t)(result == CVM_OK));
        assert(outer.next_segment == 3 && inner.next_segment == 3);
        assert(pos == 8 && child_ns == 30 && ns == 13);
    }
    cvm_free(child);
    cvm_free(parent);
    cvm_hints_free(hints);
    cvm_program_free(program);
    return 0;
}
