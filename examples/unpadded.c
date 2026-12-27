/* From a CairoZero program to what a prover such as STWO starts from: one row
 * for each instruction, the memory, and the list of public cells.
 * Link with build/libcvm.a.
 *
 * The program hashes 1 and 2, never reads the hash, and puts 42 out:
 *
 *   %builtins output pedersen
 *   func main{output_ptr: felt*, pedersen_ptr: felt*}() {
 *       assert pedersen_ptr[0] = 1;
 *       assert pedersen_ptr[1] = 2;
 *       assert output_ptr[0] = 6 * 7;
 *       let output_ptr = output_ptr + 1;
 *       let pedersen_ptr = pedersen_ptr + 3;
 *       return ();
 *   }
 *
 * cairo-compile --proof_mode adds the six words in front. */
#include <stdio.h>
#include "proof.h"

enum { WORDS = 20, ROWS = 64, CELLS = 64 };
#define W(x) {{x,0,0,0}}

static void show(const Cvm *v, CvmAddr a)
{
    CvmValue x;
    char hex[FELT_HEX_SIZE];
    x = cvm_read(v,a);
    printf("  [%ld:%lu] = ",a.seg,a.off);
    if (x.kind == CVM_PTR) printf("%ld:%lu\n",x.as.p.seg,x.as.p.off);
    else if (x.kind == CVM_FELT) {
        felt_hex(hex,&x.as.f);
        printf("%s\n",hex);
    } else puts("empty");
}

int main(void)
{
    static const Felt code[WORDS] = {
        W(0x040780017fff7fffUL), W(2), W(0x1104800180018000UL), W(4),
        W(0x010780017fff7fffUL), W(0),          /* __end__: jmp rel 0 */
        W(0x480680017fff8000UL), W(1), W(0x400280007ffd7fffUL),
        W(0x480680017fff8000UL), W(2), W(0x400280017ffd7fffUL),
        W(0x480680017fff8000UL), W(42), W(0x400280007ffc7fffUL),
        W(0x482680017ffc8000UL), W(1), W(0x482680017ffd8000UL), W(3),
        W(0x208b7fff7fff7ffeUL)
    };
    static const CvmBuiltin names[] = {CVM_OUTPUT,CVM_PEDERSEN};
    CvmConfig cfg = {"all_cairo_stwo",names,2,1,1,0,0,4};
    CvmRunner plan;
    CvmUnpadded run;
    CvmProgram *p;
    Cvm *v;
    CvmError e;
    CvmAddr a;
    /* All of it is ours. The library keeps no pointer to it. */
    static CvmRegs rows[ROWS];
    static CvmAddr cells[CELLS];
    size_t caps[CVM_PROOF_SEGMENTS], i, count;

    /* How many segments the layout has. Then the room in each. */
    if (cvm_prepare_runner(&plan,&cfg) || plan.segments > CVM_PROOF_SEGMENTS) return 1;
    for (i = 0; i < plan.segments; ++i) caps[i] = 64;
    p = cvm_program(code,WORDS);
    if (!p) return 1;
    v = cvm_new(p,caps,plan.segments,0);
    if (!v) { cvm_program_free(p); return 1; }

    e = cvm_proof_unpadded(v,&cfg,ROWS,rows,&run,1);
    if (!e) e = cvm_proof_public(&run,cells,CELLS,&count);
    if (!e) {
        printf("%lu rows (pc, ap, fp):\n",(unsigned long)run.steps);
        for (i = 0; i < run.steps; ++i)
            printf("  %ld:%lu %lu %lu\n",rows[i].pc.seg,rows[i].pc.off,rows[i].ap,rows[i].fp);
        /* The adapter of STWO reserves cells and gives addresses itself. So it
         * wants what is there, not run.sizes. */
        puts("The Pedersen segment, with the hash that nobody read:");
        a.seg = 3;
        for (a.off = 0; a.off < cvm_size(v,3); ++a.off) show(v,a);
        printf("%lu public cells, without the %d of the program:\n",(unsigned long)count,WORDS);
        for (i = WORDS; i < count; ++i) show(v,cells[i]);
    } else fprintf(stderr,"%s\n",cvm_error(e));     /* rows and v are no witness */
    cvm_free(v);
    cvm_program_free(p);
    return e ? 1 : 0;
}
