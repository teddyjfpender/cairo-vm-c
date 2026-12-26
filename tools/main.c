/* Standalone ANSI C driver. Read compiler JSON from stdin. The normal
 * report is JSON. Binary modes send only raw bytes to stdout. */
#include <stdlib.h>
#include <string.h>
#include "compiler.h"
#include "encode.h"
#include "proof.h"

enum { REPORT, TRACE, MEMORY, PIE };
#define SEGMENTS (CVM_DECLARATIONS+5)

static CvmError put_bytes(void *ctx, const unsigned char *p, size_t n)
{
    return fwrite(p,1,n,(FILE *)ctx) == n ? CVM_OK : CVM_LIMIT;
}

static void summary(const Cvm *v, const CvmRunner *plan, size_t steps,
                    size_t base, const CvmProof *proof)
{
    CvmRegs r;
    CvmAddr a;
    CvmValue x;
    char buf[FELT_HEX_SIZE];
    r = cvm_regs(v);
    printf("{\"steps\":%lu,\"return_base\":%lu,\"registers\":[%ld,%lu,%lu,%lu],",
           (unsigned long)steps,(unsigned long)base,r.pc.seg,r.pc.off,r.ap,r.fp);
    if (plan->proof)
        printf("\"padding\":%lu,\"holes\":%lu,\"rc_min\":%u,\"rc_max\":%u,",
               (unsigned long)proof->padding,(unsigned long)proof->holes,
               proof->rc_min,proof->rc_max);
    printf("\"output\":[");
    if (plan->active && plan->kinds[0] == CVM_OUTPUT) {
        a.seg = 2;
        for (a.off = 0; a.off < cvm_size(v,2); ++a.off) {
            x = cvm_read(v,a);
            if (a.off) putchar(',');
            if (x.kind == CVM_EMPTY) printf("null");
            else if (x.kind == CVM_PTR)
                printf("{\"ptr\":[%ld,%lu]}",x.as.p.seg,x.as.p.off);
            else {
                felt_hex(buf,&x.as.f);
                printf("{\"felt\":\"%s\"}",buf);
            }
        }
    }
    puts("]}");
}

static CvmError execute(const Image *image, size_t limit, int fast, int mode)
{
    CvmRunner plan;
    CvmProof proof;
    CvmRange ranges[SEGMENTS];
    CvmRegs *rows;
    CvmProgram *p;
    Cvm *v;
    CvmError e;
    unsigned char *seen;
    size_t caps[SEGMENTS], i, bytes, done, base;
    const CvmConfig *cfg;
    cfg = &image->cfg;
    e = cvm_prepare_runner(&plan,cfg);
    if (e) return e;
    if (plan.segments > SEGMENTS) return CVM_LIMIT;
    caps[0] = image->words;
    caps[1] = 2*limit+16;
    for (i = 2; i < plan.segments; ++i) caps[i] = limit < 16 ? 16 : limit+1;
    if (caps[0]+caps[1]+(plan.segments-2)*(limit+16) > 16777216UL) return CVM_LIMIT;
    p = cvm_program(image->code,image->words);
    if (!p) return CVM_LIMIT;
    v = cvm_new(p,caps,plan.segments,0);
    rows = NULL;
    seen = NULL;
    e = CVM_LIMIT;
    if (!v) goto out;
    if (cfg->proof || mode == TRACE) {
        rows = malloc(limit*sizeof *rows);
        if (!rows) goto out;
    }
    if (cfg->proof) {
        bytes = caps[1]+(plan.segments > 2 ? caps[2] : 0);
        seen = malloc(bytes);
        if (!seen) goto out;
        e = cvm_proof_run(v,cfg,limit,rows,seen,bytes,&proof,fast);
        if (e) goto out;
        done = proof.steps;
        base = proof.return_base;
    } else {
        e = cvm_initialize(v,&plan);
        if (!e) e = cvm_run(v,limit,&plan.target,rows,&done,fast);
        if (!e) e = cvm_finish(v,&plan,&base);
        if (e) goto out;
    }
    if (mode == REPORT) summary(v,&plan,done,base,&proof);
    else if (mode == PIE) e = cvm_encode_pie(v,put_bytes,stdout);
    else {
        e = cvm_ranges(v,cfg->proof ? proof.sizes : NULL,ranges,plan.segments);
        if (!e && mode == TRACE)
            e = cvm_encode_trace(ranges,plan.segments,rows,done,put_bytes,stdout);
        else if (!e)
            e = cvm_encode_memory(v,ranges,plan.segments,put_bytes,stdout);
    }
    if (fflush(stdout) || ferror(stdout)) e = CVM_LIMIT;
out:
    free(seen);
    free(rows);
    cvm_free(v);
    cvm_program_free(p);
    return e;
}

int main(int argc, char **argv)
{
    Image image;
    CvmError e;
    const char *layout;
    size_t limit;
    int i, proof, fast, mode;
    limit = 100000;
    layout = NULL;
    mode = REPORT;
    proof = 0;
    fast = 1;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i],"--proof")) proof = 1;
        else if (!strcmp(argv[i],"--reference")) fast = 0;
        else if (!strcmp(argv[i],"--layout") && i+1 < argc) layout = argv[++i];
        else if (!strcmp(argv[i],"--steps") && i+1 < argc) {
            ++i;
            if (strspn(argv[i],"0123456789") != strlen(argv[i])) goto usage;
            limit = strtoul(argv[i],NULL,10);
            if (!limit || limit > 2000000UL) goto usage;
        } else if (mode == REPORT && !strcmp(argv[i],"--trace")) mode = TRACE;
        else if (mode == REPORT && !strcmp(argv[i],"--memory")) mode = MEMORY;
        else if (mode == REPORT && !strcmp(argv[i],"--pie-memory")) mode = PIE;
        else goto usage;
    }
    if (mode == PIE && proof) goto usage;
    if (!read_image(stdin,&image,proof)) {
        fputs("expected bounded hint-free CairoZero compiler JSON\n",stderr);
        return 2;
    }
    image.cfg.layout = layout ? layout : proof ? "plain" : "all_cairo";
    e = execute(&image,limit,fast,mode);
    free(image.code);
    if (!e) return 0;
    fprintf(stderr,"%s\n",cvm_error(e));
    return 1;
usage:
    fputs("usage: cairo-vm-c [--proof] [--layout L] [--steps N] [--reference]\n"
          "                  [--trace | --memory | --pie-memory] < program.json\n",stderr);
    return 2;
}
