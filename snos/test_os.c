/* The test-only producer uses hint assignments derived from a recorded
 * witness. No PIE metadata or expected number of steps enters snos_execute. */
#include "os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASSERT(x) do { if (!(x)) { fprintf(stderr,"test_os:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
static unsigned long read64(const unsigned char *b) {
    unsigned long v = 0;
    for (int i = 7; i >= 0; --i) v = (v<<8) | b[i];
    return v;
}
static CvmAddr addr(unsigned long k) {
    return (CvmAddr){(long)((k>>47)&65535),k&((1UL<<47)-1)};
}
typedef struct { FILE *file; size_t steps; } Source;
static CvmError feed(void *ctx, SnosRun *r, CvmRegs regs) {
    Source *s = ctx;
    if (regs.ap != 13 || regs.fp != 13) return CVM_ASSERT;
    unsigned char buf[40];
    rewind(s->file);
    for (;;) {
        size_t n = fread(buf,1,sizeof buf,s->file);
        if (!n && feof(s->file)) return CVM_OK;
        if (n != sizeof buf) return CVM_OPERAND;
        CvmAddr a = addr(read64(buf));
        CvmValue x = {0};
        if (buf[39] & 128) {
            x.kind = CVM_PTR;
            x.as.p = addr(read64(buf+8));
        } else {
            x.kind = CVM_FELT;
            for (int i = 0; i < 4; ++i) x.as.f.limb[i] = read64(buf+8+8*i);
        }
        if ((a.seg == 1 && a.off < 13) || (a.seg == 15 && a.off < 4)) {
            CvmValue known = snos_read(r,a);
            ASSERT(known.kind == x.kind);
            if (x.kind == CVM_PTR) {
                ASSERT(known.as.p.seg == x.as.p.seg && known.as.p.off == x.as.p.off);
            } else ASSERT(!memcmp(&known.as.f,&x.as.f,sizeof(Felt)));
            continue;
        }
        CvmError e = snos_assign(r,a,x);
        if (e) return e;
    }
}

static CvmError step(void *ctx, SnosRun *r, CvmRegs regs) {
    Source *s = ctx;
    if (!s->steps) {
        CvmValue v = snos_read(r,regs.pc);
        ASSERT(snos_assign(r,(CvmAddr){2,0},v) == CVM_ADDRESS);
        ASSERT(snos_assign(r,(CvmAddr){1,0},v) == CVM_ADDRESS);
        ASSERT(snos_assign(r,regs.pc,v) == CVM_ADDRESS);
    }
    ++s->steps;
    return CVM_OK;
}
static CvmError fail_sink(void *ctx, const char *name, const unsigned char *p, size_t n) {
    (void)ctx; (void)name; (void)p; (void)n;
    return CVM_CONFLICT;
}

int main(int argc, char **argv) {
    ASSERT(argc == 4);
    FILE *f = fopen(argv[1],"rb");
    SnosPlan p = {0};
    ASSERT(f && fscanf(f,"%zu %zu %zu",&p.words,&p.main_pc,&p.segments) == 3);
    ASSERT(p.words <= 1048576 && p.segments <= 65536);
    Felt *code = calloc(p.words,sizeof *code);
    size_t *caps = calloc(p.segments,sizeof *caps);
    ASSERT(code && caps);
    for (size_t i = 0; i < p.segments; ++i) ASSERT(fscanf(f,"%zu",&caps[i]) == 1);
    for (size_t i = 0; i < p.words+6; ++i) {
        char val[80];
        ASSERT(fscanf(f,"%79s",val) == 1);
        ASSERT(felt_parse(i < p.words ? &code[i] : &p.expected[i-p.words],val));
    }
    fclose(f);
    p.code = code;
    p.capacity = caps;
    Source src = {fopen(argv[2],"rb"),0};
    ASSERT(src.file);
    SnosHints h = {&src,feed,step};
    SnosRun *r = NULL;
    SnosStats stats;
    CvmProgram *compiled = cvm_program(code,p.words);
    CvmPedersenTable *table = cvm_pedersen_table_new();
    ASSERT(compiled && table);
    p.compiled = compiled;
    p.table = table;
    p.code = NULL;
    p.max_steps = 1;
    ASSERT(snos_execute(&p,&h,&r,&stats) == CVM_LIMIT && !r && stats.steps == 1);
    p.max_steps = 100000000;
    src.steps = 0;
    CvmError e = snos_execute(&p,&h,&r,&stats);
    fprintf(stderr,"os execution: %s, steps=%zu holes=%zu output=%zu pc=%ld:%lu\n",
            cvm_error(e),stats.steps,stats.holes,stats.output_words,
            stats.registers.pc.seg,stats.registers.pc.off);
    ASSERT(!e && r && stats.steps == src.steps);
    ASSERT(snos_members(r,fail_sink,NULL) == CVM_CONFLICT);
    ASSERT(snos_save(r,argv[3]) == CVM_OK);
    ASSERT(snos_save(r,argv[3]) != CVM_OK);
    snos_free(r);
    cvm_program_free(compiled);
    cvm_pedersen_table_free(table);
    p.compiled = NULL;
    p.table = NULL;
    p.code = code;
    h.step = NULL;
    p.expected[0].limb[0] ^= 1;
    ASSERT(snos_execute(&p,&h,&r,NULL) == CVM_IDENTITY && !r);
    fclose(src.file);
    free(caps);
    free(code);
    return 0;
}
