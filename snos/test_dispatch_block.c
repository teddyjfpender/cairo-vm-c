/* Exercise the real parser, proofs, Blockifier and provider lifecycle with
 * the synthetic height-17 smoke fixture. This tiny Cairo program asserts
 * the host values and writes a fixed test output. It is not the OS. */
#include "dispatch.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"test_dispatch_block:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define N(a) (sizeof(a)/sizeof *(a))
#define F(x) {SNOS_FP,x,0}
#define I(x) {SNOS_INTEGER,x,0}
#define OUT(i) {{0x400280007ff37fffUL + ((unsigned long)(i)<<32)}}
#define SEND(i,x) {{0x480680017fff8000UL}}, {{x}}, OUT(i)
#define RETURN(i) {{0x480a7ff37fff8000UL + ((unsigned long)(i)<<32)}}

static Felt code[] = {
    {{0x040780017fff7fffUL}}, {{1}}, /* ap += 1 */
    {{0x040780017fff7fffUL}}, {{7}}, /* ap += 7 */
    {{0x400580017fff8004UL}}, {{179}}, /* [fp + 4] = alias counter */
    {{0x400580017fff8005UL}}, {{13}},  /* [fp + 5] = hash(7) */
    {{0x400580017fff8007UL}}, {{0}},   /* [fp + 7] = n_txs */
    SEND(0,0), SEND(1,0), SEND(2,16),
    {{0x4802800080068000UL}}, OUT(3), /* height from *block_info */
    SEND(4,3), SEND(5,4), SEND(6,0), SEND(7,0), SEND(8,0), SEND(9,1),
    SEND(10,0), SEND(11,0), SEND(12,0),
    {{0x482680017ff38000UL}}, {{13}},
    RETURN(1), RETURN(2), RETURN(3), RETURN(4), RETURN(5),
    RETURN(6), RETURN(7), RETURN(8), RETURN(9), RETURN(10),
    {{0x208b7fff7fff7ffeUL}}
};

static const SnosSite sites[] = {
    {0,SNOS_INITIALIZE_STATE_CHANGES,{{0}}}, {0,SNOS_DICT_NEW,{{0}}},
    {2,SNOS_INITIALIZE_CLASS_HASHES,{{0}}}, {2,SNOS_DICT_NEW,{{0}}},
    {2,SNOS_STATE_ENTRY,{F(0),I(1),F(2)}}, {2,SNOS_STATE_ENTRY,{F(0),I(2),F(3)}},
    {2,SNOS_OLD_HASH,{I(7),F(5)}}, {2,SNOS_WRITE_OLD_BLOCK,{I(7),F(5)}},
    {2,SNOS_ALIAS_COUNTER,{F(4)}}, {2,SNOS_UPDATE_ALIAS_COUNTER,{F(4)}},
    {2,SNOS_BLOCK_INFO,{F(6)}}, {2,SNOS_N_TXS,{F(7)}},
    {48,SNOS_CHECK_BLOCK_HASH,{{SNOS_FP_INDIRECT,-13,5}}}
};

static void entry(SnosRun *r, unsigned long off, long seg)
{
    CvmValue p = snos_read(r,(CvmAddr){1,off});
    CHECK(p.kind == CVM_PTR && p.as.p.seg == seg && !p.as.p.off);
    CvmValue log = snos_read(r,(CvmAddr){seg,1});
    CHECK(log.kind == CVM_PTR && log.as.p.seg == seg-1 && !log.as.p.off);
    for (int j = 0; j <= 2; j += 2) {
        CvmValue x = snos_read(r,(CvmAddr){seg,j});
        CHECK(x.kind == CVM_FELT);
        for (int k = 0; k < 4; ++k) CHECK(!x.as.f.limb[k]);
    }
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    FILE *file = fopen(argv[1],"rb");
    char *bytes = malloc(1U<<20);
    CHECK(file && bytes);
    size_t n = fread(bytes,1,1U<<20,file);
    CHECK(n && feof(file) && !ferror(file));
    fclose(file);
    SnosInput in;
    const Felt pin = {{4}};
    CHECK(!snos_input_parse(&in,17,&pin,bytes,n));
    free(bytes);

    /* Fixed roots from test_patricia --alias-fixture. */
    CHECK(felt_parse(&code[11],"0x6ad55bd717c8072dced984b6219ccf41a3e75163d91dd97415621cb71229785"));
    CHECK(felt_parse(&code[14],"0x2a11e020d74ced08271e7c53ef49164e4be4e08f993d39c7d7bb64c43f38c6e"));
    size_t cap[23] = {N(code),64,13,[15]=4,[17]=3,[19]=3,[22]=3};
    SnosMap map = {.plan={.code=code,.words=N(code),.capacity=cap,.segments=N(cap),.max_steps=100},
                   .sites=sites,.count=N(sites),.scope_limit=1,.key_limit=3,.read_limit=6,
                   .hint_limit=N(sites)};
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosProvider provider = snos_dispatch_provider(d);
    SnosWorkspace w = {malloc(4096),malloc(4096),4096,4096};
    CHECK(w.decode && w.capture);
    SnosReport report;
    SnosRun *run;
    ++in.alias_counter.limb[0];
    CHECK(snos_block(&in,&w,NULL,&provider,&run,&report) && !run);
    CHECK(!report.capture_bytes && !snos_dispatch_progress(d).executed);
    --in.alias_counter.limb[0];
    const char *why = snos_block(&in,&w,NULL,&provider,&run,&report);
    if (why) fprintf(stderr,"%s at pc %lu\n",why,report.os.registers.pc.off);
    CHECK(!why && run && report.os.output_words == 13 && report.capture_bytes);
    CHECK(snos_dispatch_progress(d).executed == N(sites));
    entry(run,15,17);
    entry(run,16,19);
    snos_free(run);
    snos_dispatch_free(d);
    snos_input_close(&in);
    free(w.capture);
    free(w.decode);
    puts("Verified empty-block capture reached the typed provider and returned from test Cairo");
}
