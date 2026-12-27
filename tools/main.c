/* Standalone ANSI C driver. Read compiler JSON from stdin. The normal
 * report is JSON. Binary modes send only raw bytes to stdout. */
#include <stdlib.h>
#include <string.h>
#include "compiler.h"
#include "encode.h"
#include "proof.h"

enum { REPORT, TRACE, MEMORY, PIE, PUBLIC };
/* A run without a proof, padded for one, or as it ran. */
enum { PLAIN, PADDED, UNPADDED };
#define SEGMENTS (CVM_DECLARATIONS+5)

static CvmError put_bytes(void *ctx, const unsigned char *p, size_t n)
{
    return fwrite(p,1,n,(FILE *)ctx) == n ? CVM_OK : CVM_LIMIT;
}

/* A pointer may have no final address. Find it before the first byte goes out. */
static CvmError nothing(void *ctx, CvmWord key, const Felt *f)
{
    (void)ctx;
    (void)key;
    (void)f;
    return CVM_OK;
}

static void summary(const Cvm *v, const CvmRunner *plan, size_t steps,
                    size_t base, const CvmProof *proof, const CvmUnpadded *run)
{
    size_t i;
    CvmRegs r;
    CvmAddr a;
    CvmValue x;
    char buf[FELT_HEX_SIZE];
    r = cvm_regs(v);
    printf("{\"steps\":%lu,\"return_base\":%lu,\"registers\":[%ld,%lu,%lu,%lu],",
           (unsigned long)steps,(unsigned long)base,r.pc.seg,r.pc.off,r.ap,r.fp);
    if (run) {
        printf("\"sizes\":[");
        for (i = 0; i < run->segments; ++i)
            printf(i ? ",%lu" : "%lu",(unsigned long)run->sizes[i]);
        printf("],\"used\":[");
        for (i = 0; i < run->segments; ++i)
            printf(i ? ",%lu" : "%lu",(unsigned long)cvm_size(v,(long)i));
        printf("],");
    } else if (plan->proof)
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

static void bounds(const char *name, CvmWord from, CvmWord to)
{
    printf("\"%s\":{\"begin_addr\":%lu,\"stop_ptr\":%lu}",name,from,to);
}

/* The public input of cairo-vm, without rc_min and rc_max. They count only for
 * padding. The addresses are those of --trace and --memory. */
static CvmError public_cells(const Cvm *v, const CvmRunner *plan, const char *layout,
                             const CvmUnpadded *run, const CvmRange *ranges,
                             const CvmRegs *rows)
{
    static const char *const names[] = {
        "", "output", "range_check", "range_check96", "bitwise", "pedersen",
        "poseidon", "ec_op", "keccak", "", "ecdsa", "add_mod", "mul_mod"
    };
    const CvmRegs *last = rows+run->steps-1;
    CvmAddr *cells;
    CvmValue x;
    CvmWord key;
    CvmError e;
    size_t i, count;
    char hex[FELT_HEX_SIZE];
    e = cvm_proof_public(run,NULL,0,&count);
    if (e) return e;
    cells = malloc(count*sizeof *cells);
    if (!cells) return CVM_LIMIT;
    e = cvm_proof_public(run,cells,count,&count);
    if (!e) {
        printf("{\"layout\":\"%s\",\"n_steps\":%lu,\"dynamic_params\":null,\"memory_segments\":{",
               layout,(unsigned long)run->steps);
        bounds("program",ranges[0].base+rows->pc.off,ranges[0].base+last->pc.off);
        putchar(',');
        bounds("execution",ranges[1].base+rows->ap,ranges[1].base+last->ap);
        for (i = 0; i < plan->active; ++i) {
            putchar(',');
            bounds(names[plan->kinds[i]],ranges[2+i].base,
                   ranges[2+i].base+cvm_size(v,(long)i+2));
        }
        printf("},\"public_memory\":[");
    }
    for (i = 0; !e && i < count; ++i) {
        e = cvm_relocate_cell(ranges,run->segments,cells[i],&key);
        if (e) break;
        printf("%s{\"address\":%lu,\"page\":0,\"value\":",i ? "," : "",key);
        x = cvm_read(v,cells[i]);
        if (x.kind == CVM_PTR) {
            e = cvm_relocate_pointer(ranges,run->segments,x.as.p,&key);
            if (!e) printf("\"0x%lx\"}",key);
        } else if (x.kind == CVM_FELT) {
            felt_hex(hex,&x.as.f);
            printf("\"%s\"}",hex);
        } else printf("null}");
    }
    if (!e) puts("]}");
    free(cells);
    return e;
}

static CvmError execute(const Image *image, size_t limit, int fast, int mode, int kind)
{
    CvmRunner plan;
    CvmProof proof;
    CvmUnpadded run;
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
    v = cvm_new(p,caps,plan.segments,
                kind == UNPADDED ? CVM_BLAKE | CVM_BLAKE_FINAL | CVM_QM31 : 0);
    rows = NULL;
    seen = NULL;
    e = CVM_LIMIT;
    if (!v) goto out;
    if (cfg->proof || mode == TRACE) {
        rows = malloc(limit*sizeof *rows);
        if (!rows) goto out;
    }
    if (kind == UNPADDED) {
        e = cvm_proof_unpadded(v,cfg,limit,rows,&run,fast);
        if (e) goto out;
        done = run.steps;
        base = run.return_base;
    } else if (kind == PADDED) {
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
    if (mode == REPORT) summary(v,&plan,done,base,&proof,kind == UNPADDED ? &run : NULL);
    else if (mode == PIE) e = cvm_encode_pie(v,put_bytes,stdout);
    else {
        e = cvm_ranges(v,kind == UNPADDED ? run.sizes : kind == PADDED ? proof.sizes : NULL,
                       ranges,plan.segments);
        if (!e && mode != TRACE) e = cvm_relocate_memory(v,ranges,plan.segments,nothing,NULL);
        if (!e && mode == PUBLIC)
            e = public_cells(v,&plan,cfg->layout,&run,ranges,rows);
        else if (!e && mode == TRACE)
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
    int i, proof, fast, mode, padding;
    limit = 100000;
    layout = NULL;
    mode = REPORT;
    proof = 0;
    padding = 1;
    fast = 1;
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i],"--proof")) proof = 1;
        else if (!strcmp(argv[i],"--no-padding")) padding = 0;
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
        else if (mode == REPORT && !strcmp(argv[i],"--public")) mode = PUBLIC;
        else goto usage;
    }
    if ((mode == PIE && proof) || (!padding && !proof) || (mode == PUBLIC && padding)) goto usage;
    if (!read_image(stdin,&image,proof)) {
        fputs("expected bounded hint-free CairoZero compiler JSON\n",stderr);
        return 2;
    }
    image.cfg.layout = layout ? layout : !padding ? "all_cairo_stwo" :
        proof ? "plain" : "all_cairo";
    e = execute(&image,limit,fast,mode,!proof ? PLAIN : padding ? PADDED : UNPADDED);
    free(image.code);
    if (!e) return 0;
    fprintf(stderr,"%s\n",cvm_error(e));
    return 1;
usage:
    fputs("usage: cairo-vm-c [--proof [--no-padding]] [--layout L] [--steps N] [--reference]\n"
          "                  [--trace | --memory | --pie-memory | --public] < program.json\n",stderr);
    return 2;
}
