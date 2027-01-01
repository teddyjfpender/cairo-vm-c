#include "builtin.h"

/* One fresh instance per execution. All offsets into linear memory are u32. */
#define EXPORT(name) __attribute__((export_name(#name)))
enum { LIMIT = 65536, SEGMENTS = 256 };
static Felt code[LIMIT];
static unsigned char alloc_hint[LIMIT];
static CvmRegs rows[LIMIT];
static CvmProgram *program;
static Cvm *vm;
static CvmValue cell;
static unsigned count, segments;

EXPORT(words) Felt *words(void) { return code; }
EXPORT(hints) unsigned char *hints(void) { return alloc_hint; }
EXPORT(trace) CvmRegs *trace(void) { return rows; }
EXPORT(length) unsigned length(unsigned s) { return cvm_size(vm,s); }
EXPORT(readCell) CvmValue *readCell(unsigned s, unsigned i) {
    cell = cvm_read(vm,(CvmAddr){s,i});
    return &cell;
}
_Static_assert(sizeof(CvmRegs)==32 && offsetof(CvmValue,as)==8, "unexpected ABI");

static int put(unsigned s, unsigned i, unsigned target, unsigned offset) {
    CvmValue v = {CVM_FELT, {{{0}}}};
    if (target) {
        v.kind = CVM_PTR;
        v.as.p = (CvmAddr){target,offset};
    }
    return cvm_write(vm,(CvmAddr){s,i},v);
}
#define TRY(expr) do { int e = (expr); if (e) return -e; } while (0)

EXPORT(run) int run(unsigned n) {
    static const unsigned slots[] = {2,3,4,0,5,0,0,6,7,8,9};
    static const CvmBuiltin kinds[] = {CVM_OUTPUT,CVM_PEDERSEN,CVM_RANGE128,
        CVM_BITWISE,CVM_POSEIDON,CVM_RANGE96,CVM_ADD_MOD,CVM_MUL_MOD};
    size_t caps[SEGMENTS];
    unsigned i;
    CvmRegs r = {{0,0},2,2};
    if (program || n < 6 || n > LIMIT) return -CVM_LIMIT;
    for (i=0;i<n;i++) if (!felt_valid(code+i)) return -CVM_OPERAND;
    for (i=0;i<SEGMENTS;i++) caps[i] = i < 2 ? LIMIT : (i < 11 ? 4096 : 256);
    segments = 11;
    program = cvm_program(code,n);
    if (!program) return -CVM_INSTRUCTION;
    vm = cvm_new(program,caps,SEGMENTS,CVM_BLAKE|CVM_BLAKE_FINAL|CVM_QM31);
    if (!vm) return -CVM_LIMIT;
    for (i=2;i<10;i++) TRY(cvm_bind(vm,i,kinds[i-2]));
    TRY(put(1,0,1,2));
    TRY(put(1,1,0,0));
    for (i=0;i<11;i++) TRY(put(1,i+2,slots[i],0));
    for (i=0;i<4;i++) TRY(put(10,i,0,0));
    cvm_start(vm,r);
    for (;;) {
        r = cvm_regs(vm);
        if (count == LIMIT || r.pc.seg || r.pc.off >= n || r.ap >= LIMIT || r.fp >= LIMIT)
            return -CVM_LIMIT;
        rows[count++] = r;
        if (r.pc.off == 4) break;
        if (alloc_hint[r.pc.off] > 1) return -CVM_HINT;
        if (alloc_hint[r.pc.off]) {
            if (segments == SEGMENTS) return -CVM_LIMIT;
            TRY(put(1,r.ap,segments++,0));
        }
        TRY(cvm_step(vm));
    }
    if (r.fp != 2 || r.ap < 13) return -CVM_ADDRESS;
    for (i=0;i<11;i++) {
        unsigned s = slots[i];
        CvmValue v = cvm_read(vm,(CvmAddr){1,r.ap-11+i});
        CvmAddr end;
        if (!s) {
            if (v.kind != CVM_FELT || v.as.f.limb[0] || v.as.f.limb[1] ||
                v.as.f.limb[2] || v.as.f.limb[3]) return -CVM_BUILTIN;
            continue;
        }
        TRY(s == 5 ? cvm_complete(vm,s,&end) : cvm_validate(vm,s,&end));
        if (v.kind != CVM_PTR || v.as.p.seg != s || v.as.p.off != end.off)
            return -CVM_BUILTIN;
    }
    return count;
}
EXPORT(segmentCount) unsigned segmentCount(void) { return segments; }
