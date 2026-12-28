/* Exercise the real parser, proofs, Blockifier and provider lifecycle with
 * the synthetic height-17 smoke fixture. This tiny Cairo program asserts
 * the host values and writes a fixed test output. It is not the OS. */
#include "dispatch.h"
#include "transition.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"test_dispatch_block:%d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define N(a) (sizeof(a)/sizeof *(a))
#define F(x) {SNOS_FP,x,0}
#define I(x) {SNOS_INTEGER,x,0}
#define P(x,y) {SNOS_FP_INDIRECT,x,y}
#define SITE(op,...) {9,SNOS_##op,{__VA_ARGS__}}
#define ZERO(op) {9,SNOS_##op,{{0}}}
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

static void felt_at(SnosRun *r, long seg, unsigned long off, Felt value)
{
    CvmValue x = snos_read(r,(CvmAddr){seg,off});
    CHECK(x.kind == CVM_FELT && !memcmp(&x.as.f,&value,sizeof value));
}

static void reject_site(SnosPending *p, SnosMap map, SnosSite *hints, SnosOp old,
                        SnosSite replacement, CvmError expected)
{
    size_t i = 0;
    while (i < map.count && hints[i].kind != old) ++i;
    CHECK(i < map.count);
    SnosSite original = hints[i];
    replacement.pc = original.pc;
    hints[i] = replacement;
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    hints[i] = original;
    CHECK(!snos_dispatch_bind_pending(d,p));
    SnosProvider provider = snos_dispatch_provider(d);
    SnosReport report = {0};
    SnosRun *r = NULL;
    CHECK(snos_run_prepared(&p->input,&p->job,&provider,&r,&report) && !r);
    CHECK(report.vm == expected && snos_dispatch_progress(d).site == i);
    snos_dispatch_free(d);
}

/* Read-optimized storage updates skip the new traversal for read-only
 * rows. The alias counter path is an edge, binary branch, then edge. */
static void read_only(SnosPending *p)
{
    SnosSite hints[] = {
        {0,SNOS_ADD_SEGMENT,{{0}}}, {0,SNOS_N_TXS,{P(0,0)}},
        {0,SNOS_ALIAS_COUNTER,{P(0,1)}}, {0,SNOS_ALIAS_COUNTER,{P(0,2)}},
        {0,SNOS_BLOCK_INFO,{F(6)}}, {0,SNOS_OLD_HASH,{I(7),F(5)}},
        {0,SNOS_ALIAS_COUNTER,{F(4)}}, {0,SNOS_N_TXS,{F(7)}},
        {0,SNOS_STORAGE_ROOTS,{I(2),F(1),F(2)}}, {0,SNOS_READ_OPTIMIZED,{F(3)}},
        {0,SNOS_BUILD_DESCENT_MAP,{F(0),I(1),I(251),F(1),F(2)}},
        {0,SNOS_ENTER_NODE,{{0}}}, {0,SNOS_DESCEND,{I(251),I(0),F(8)}},
        {0,SNOS_SPLIT_DESCEND,{F(9),F(10)}}, {0,SNOS_ENTER_DESCEND,{F(9),F(10)}},
        {0,SNOS_DECODE_NODE,{F(11)}}, {0,SNOS_CASE_NOT_LEFT,{F(12)}},
        {0,SNOS_ENTER_LEFT,{{0}}}, {0,SNOS_DESCEND,{I(3),I(0),F(13)}},
        {0,SNOS_SPLIT_DESCEND,{F(14),F(15)}}, {0,SNOS_ENTER_DESCEND,{F(14),F(15)}},
        {0,SNOS_BINARY_OR_LEAF,{I(0),I(179),F(16)}},
        {0,SNOS_EXIT_SCOPE,{{0}}}, {0,SNOS_EXIT_SCOPE,{{0}}},
        {0,SNOS_EXIT_SCOPE,{{0}}}, {0,SNOS_EXIT_SCOPE,{{0}}},
        {48,SNOS_CHECK_BLOCK_HASH,{P(-13,5)}}
    };
    Felt program[N(code)];
    memcpy(program,code,sizeof code);
    program[3] = (Felt){{16}};
    size_t cap[] = {N(program),128,13,[15]=4,3,3};
    SnosMap map = {.plan={.code=program,.words=N(program),.capacity=cap,.segments=N(cap),
                          .max_steps=100},.sites=hints,.count=N(hints),.scope_limit=5,
                   .read_limit=6,.squash_limit=1,.hint_limit=N(hints)};
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    CHECK(!snos_dispatch_bind_pending(d,p));
    SnosProvider provider = snos_dispatch_provider(d);
    SnosReport report = {0};
    SnosRun *r = NULL;
    CHECK(!snos_run_prepared(&p->input,&p->job,&provider,&r,&report) && r);
    felt_at(r,1,22,(Felt){{247}}); felt_at(r,1,23,(Felt){{0}});
    felt_at(r,1,25,(Felt){{0}}); felt_at(r,1,27,(Felt){{3}});
    felt_at(r,1,28,(Felt){{0}}); felt_at(r,1,29,(Felt){{1}});
    snos_free(r);
    snos_dispatch_free(d);
    reject_site(p,map,hints,SNOS_ENTER_LEFT,(SnosSite)ZERO(ENTER_RIGHT),CVM_HINT);
    reject_site(p,map,hints,SNOS_ENTER_LEFT,(SnosSite)ZERO(EXIT_SCOPE),CVM_HINT);
    reject_site(p,map,hints,SNOS_ENTER_LEFT,(SnosSite)ZERO(ASSERT_RIGHT),CVM_ASSERT);
    reject_site(p,map,hints,SNOS_BINARY_OR_LEAF,
                (SnosSite)SITE(BINARY_OR_LEAF,I(0),I(178),F(16)),CVM_IDENTITY);
}

/* The ordinary traversal accepts mixed reads and writes in one sorted
 * range. The last bit splits that range into two nonempty children. */
static void two_keys(SnosPending *p)
{
#define STORE(i,x) {{0x480680017fff8000UL}}, {{x}}, {{0x4002800080007fffUL + ((unsigned long)(i)<<32)}}
    Felt prefix[] = {
        {{0x040780017fff7fffUL}}, {{16}},
        STORE(0,6), STORE(1,11), STORE(2,11), STORE(3,7), STORE(4,0), STORE(5,13)
    };
#undef STORE
    Felt program[N(prefix)+N(code)-10];
    memcpy(program,prefix,sizeof prefix);
    memcpy(program+N(prefix),code+10,(N(code)-10)*sizeof *code);
#define WALK(start) \
    {N(prefix),SNOS_ENTER_NODE,{{0}}}, {N(prefix),SNOS_DESCEND,{I(251),I(0),F(start)}}, \
    {N(prefix),SNOS_SPLIT_DESCEND,{F(start+1),F(start+2)}}, \
    {N(prefix),SNOS_ENTER_DESCEND,{F(start+1),F(start+2)}}, \
    {N(prefix),SNOS_DECODE_NODE,{F(start+3)}}, \
    {N(prefix),SNOS_ENTER_LEFT,{{0}}}, {N(prefix),SNOS_EXIT_SCOPE,{{0}}}, \
    {N(prefix),SNOS_ENTER_RIGHT,{{0}}}, {N(prefix),SNOS_EXIT_SCOPE,{{0}}}, \
    {N(prefix),SNOS_EXIT_SCOPE,{{0}}}, {N(prefix),SNOS_EXIT_SCOPE,{{0}}}
    SnosSite hints[] = {
        {0,SNOS_ADD_SEGMENT,{{0}}}, {0,SNOS_BLOCK_INFO,{F(6)}},
        {0,SNOS_STORAGE_ROOTS,{I(1),F(1),F(2)}},
        {N(prefix),SNOS_BUILD_DESCENT_MAP,{F(0),I(2),I(251),F(1),F(2)}},
        WALK(8), WALK(12),
        {N(prefix)+48-10,SNOS_CHECK_BLOCK_HASH,{P(-13,5)}}
    };
#undef WALK
    size_t cap[] = {N(program),128,13,[15]=4,6,3};
    SnosMap map = {.plan={.code=program,.words=N(program),.capacity=cap,.segments=N(cap),
                          .max_steps=100},.sites=hints,.count=N(hints),.scope_limit=4,
                   .squash_limit=2,.hint_limit=N(hints)};
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosProvider provider = snos_dispatch_provider(d);
    SnosReport report = {0};
    SnosRun *r = NULL;
    for (unsigned key = 5; key <= 6; ++key) {
        program[12] = (Felt){{key}};
        CHECK(!snos_dispatch_bind_pending(d,p));
        CHECK(snos_run_prepared(&p->input,&p->job,&provider,&r,&report) && !r);
        CHECK(report.vm == CVM_IDENTITY && snos_dispatch_progress(d).site == 3);
    }
    program[12] = (Felt){{7}};
    ++program[18].limb[0]; /* wrong final leaf */
    CHECK(!snos_dispatch_bind_pending(d,p));
    CHECK(snos_run_prepared(&p->input,&p->job,&provider,&r,&report) && !r);
    CHECK(report.vm == CVM_IDENTITY);
    --program[18].limb[0];
    CHECK(!snos_dispatch_bind_pending(d,p));
    CHECK(!snos_run_prepared(&p->input,&p->job,&provider,&r,&report) && r);
    felt_at(r,1,22,(Felt){{250}}); felt_at(r,1,23,(Felt){{3}});
    felt_at(r,1,24,(Felt){{0}}); felt_at(r,1,28,(Felt){{0}});
    snos_free(r);
    snos_dispatch_free(d);
    reject_site(p,map,hints,SNOS_ENTER_LEFT,(SnosSite)ZERO(ENTER_RIGHT),CVM_HINT);
}

/* Inserting key 7 next to key 6 splits the old 251-bit edge into a
 * 250-bit edge and a binary node. Both roots are authenticated before
 * binding. The CPU fills the Pedersen operands not assigned by hints. */
static void commitments(const SnosInput *in, const SnosWorkspace *w)
{
    const Felt one = {{1}}, two = {{2}}, zero = {{0}}, seven = {{7}};
    SnosAccount *accounts[] = {
        snos_account_open(in->before,&in->old_root,&in->parent_hash,&one,&seven,1,NULL),
        snos_account_open(in->alias_proof,&in->old_root,&in->parent_hash,&two,&zero,1,NULL)
    };
    CHECK(accounts[0] && accounts[1]);
    SnosParent *before = snos_parent_create(in,accounts,2);
    SnosChange change = {.address=one,.key=seven,.after=in->historical_hash};
    SnosParent *after = snos_parent_advance(before,in,&change,1,NULL,1);
    CHECK(before && after);
    SnosPending p = {.input=*in,.before=before,.after=after};
    SnosReport report;
    CHECK(!snos_prepare(&p.input,w,NULL,&p.job,&report));
    SnosSite hints[] = {
        {0,SNOS_ADD_SEGMENT,{{0}}}, {0,SNOS_N_TXS,{P(0,1)}},
        {0,SNOS_OLD_HASH,{I(7),P(0,2)}},
        SITE(STATE_ROOTS,F(1),F(2)), SITE(CLASS_ROOTS,F(3),F(4)),
        SITE(BLOCK_INFO,F(6)), SITE(STORAGE_ROOTS,I(1),F(5),F(7)), SITE(READ_OPTIMIZED,F(8)),
        SITE(BUILD_DESCENT_MAP,F(0),I(1),I(251),F(5),F(7)),
        ZERO(ENTER_NODE), SITE(BINARY_OR_LEAF,I(251),F(5),F(9)),
        SITE(LOAD_EDGE,F(5),F(-12),F(10)), SITE(DESCEND,I(251),I(0),F(11)),
        SITE(SPLIT_DESCEND,F(12),F(13)), SITE(ENTER_DESCEND,F(12),F(13)),
        SITE(DESCEND,I(1),F(13),F(14)), SITE(SET_BIT,P(10,1),I(0),F(15)),
        SITE(DECODE_NODE,F(16)), SITE(CASE_RIGHT_XOR,F(15),F(17)),
        SITE(ENTER_BIT_1,F(15)), ZERO(EXIT_SCOPE), ZERO(EXIT_SCOPE), ZERO(EXIT_SCOPE),
        ZERO(ENTER_NODE), SITE(BINARY_OR_LEAF,I(251),F(7),F(18)),
        SITE(LOAD_EDGE,F(7),F(36),F(19)), SITE(DESCEND,I(251),I(0),F(20)),
        SITE(SPLIT_DESCEND,F(21),F(22)), SITE(ENTER_DESCEND,F(21),F(22)),
        SITE(PREPARE_BINARY,P(19,2),F(37),F(23)), SITE(CASE_NOT_LEFT,F(24)),
        ZERO(ASSERT_RIGHT), ZERO(ENTER_RIGHT), SITE(BINARY_OR_LEAF,I(0),I(13),F(25)),
        ZERO(EXIT_SCOPE), ZERO(EXIT_SCOPE), ZERO(EXIT_SCOPE),
        {0,SNOS_CHECK_BLOCK_HASH,{P(-13,5)}}
    };
#define FIELD(src,field) {{0x4802800080008000UL + ((unsigned long)(field)<<32) + ((src)<<16)}}
#define HASH(dst) {{0x400280007ff47fffUL + ((unsigned long)(dst)<<32)}}
    Felt prefix[] = {
        {{0x040780017fff7fffUL}}, {{35}}, /* reserve locals */
        {{0x480680017fff8000UL}}, {{7}}, {{0x4002800080007fffUL}}, /* updates[0].key */
        {{0x482680017ff48000UL}}, {{3}}, {{0x482680017ff48000UL}}, {{6}},
        FIELD(10,2), HASH(0), FIELD(10,1), HASH(1), /* original edge */
        FIELD(19,2), HASH(3), FIELD(19,1), HASH(4), /* replacement edge */
        FIELD(19,2), HASH(8) /* replacement edge bottom = binary hash */
    };
#undef FIELD
#undef HASH
    Felt program[N(prefix)+N(code)-10+1];
    memcpy(program,prefix,sizeof prefix);
    /* Reuse the test block output, then return the new Pedersen stop. */
    size_t ret = N(code)-11;
    memcpy(program+N(prefix),code+10,(ret-10)*sizeof *code);
    size_t stop = N(prefix)+ret-10;
    program[stop] = (Felt){{0x482680017ff48000UL}};
    program[stop+1] = (Felt){{9}};
    memcpy(program+stop+2,code+ret+1,(N(code)-ret-1)*sizeof *code);
    hints[N(hints)-1].pc = N(prefix)+48-10;
    size_t cap[] = {N(program),128,13,9,[15]=4,3,3,3,3};
    SnosMap map = {.plan={.code=program,.words=N(program),.capacity=cap,.segments=N(cap),
                          .max_steps=100},.sites=hints,.count=N(hints),.scope_limit=4,
                   .squash_limit=1,.hint_limit=N(hints)};
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosProvider provider = snos_dispatch_provider(d);
    SnosRun *r = NULL;
    CHECK(snos_run_prepared(&p.input,&p.job,&provider,&r,&report) && !r);
    CHECK(!snos_dispatch_bind_pending(d,&p));
    SnosPrepared copy = p.job;
    CHECK(snos_run_prepared(&p.input,&copy,&provider,&r,&report) && !r);
    CHECK(snos_run_prepared(&p.input,&p.job,&provider,&r,&report) && !r);
    CHECK(!snos_dispatch_bind_pending(d,&p));
    ++p.input.block_hash.limb[1];
    CHECK(snos_run_prepared(&p.input,&p.job,&provider,&r,&report) && !r);
    CHECK(snos_dispatch_bind_pending(d,&p) == CVM_IDENTITY);
    --p.input.block_hash.limb[1];
    ++p.input.new_root.limb[1];
    CHECK(snos_dispatch_bind_pending(d,&p) == CVM_IDENTITY);
    --p.input.new_root.limb[1];
    ++p.input.parent_hash.limb[1];
    CHECK(snos_dispatch_bind_pending(d,&p) == CVM_IDENTITY);
    --p.input.parent_hash.limb[1];
    CHECK(!snos_dispatch_bind_pending(d,&p));
    ++program[3].limb[0];
    CHECK(snos_run_prepared(&p.input,&p.job,&provider,&r,&report) && !r);
    --program[3].limb[0];
    CHECK(!snos_dispatch_bind_pending(d,&p));
    const char *why = snos_run_prepared(&p.input,&p.job,&provider,&r,&report);
    if (why) fprintf(stderr,"%s at site %zu, pc %lu\n",why,snos_dispatch_progress(d).site,
                     report.os.registers.pc.off);
    CHECK(!why && r);
    Felt old, next, classes;
    CHECK(snos_parent_roots(before,&old,&classes) && snos_parent_roots(after,&next,&classes));
    felt_at(r,1,14,old); felt_at(r,1,15,next);
    felt_at(r,1,16,classes); felt_at(r,1,17,classes);
    felt_at(r,1,18,snos_leaf(accounts[0])->storage_root);
    felt_at(r,1,20,snos_leaf(snos_parent_get(after,&one))->storage_root);
    felt_at(r,1,21,one); felt_at(r,1,22,zero);
    felt_at(r,18,0,(Felt){{251}}); felt_at(r,18,1,(Felt){{6}}); felt_at(r,18,2,(Felt){{11}});
    felt_at(r,19,0,(Felt){{250}}); felt_at(r,19,1,(Felt){{3}});
    felt_at(r,3,6,(Felt){{11}}); felt_at(r,3,7,(Felt){{13}});
    felt_at(r,1,25,(Felt){{250}}); felt_at(r,1,26,(Felt){{3}});
    felt_at(r,1,27,zero); felt_at(r,1,28,zero); felt_at(r,1,30,one);
    felt_at(r,1,36,one); felt_at(r,1,37,one); felt_at(r,1,38,one);
    snos_free(r);
    r = NULL;
    CHECK(snos_run_prepared(&p.input,&p.job,&provider,&r,&report) && !r);
    snos_dispatch_free(d);
    reject_site(&p,map,hints,SNOS_STORAGE_ROOTS,
                (SnosSite)SITE(STORAGE_ROOTS,I(3),F(5),F(7)),CVM_MISSING);
    reject_site(&p,map,hints,SNOS_BUILD_DESCENT_MAP,
                (SnosSite)SITE(BUILD_DESCENT_MAP,F(0),I(1),I(250),F(5),F(7)),CVM_OPERAND);
    reject_site(&p,map,hints,SNOS_BUILD_DESCENT_MAP,
                (SnosSite)SITE(BUILD_DESCENT_MAP,F(0),I(1),I(251),F(7),F(5)),CVM_IDENTITY);
    reject_site(&p,map,hints,SNOS_DESCEND,
                (SnosSite)SITE(DESCEND,I(251),I(1),F(11)),CVM_IDENTITY);
    reject_site(&p,map,hints,SNOS_ENTER_DESCEND,
                (SnosSite)SITE(ENTER_DESCEND,F(12),I(4)),CVM_IDENTITY);
    reject_site(&p,map,hints,SNOS_LOAD_EDGE,
                (SnosSite)SITE(LOAD_EDGE,F(7),F(-12),F(10)),CVM_IDENTITY);
    reject_site(&p,map,hints,SNOS_LOAD_EDGE,
                (SnosSite)SITE(LOAD_EDGE,F(5),F(-5),F(10)),CVM_ADDRESS);
    reject_site(&p,map,hints,SNOS_PREPARE_BINARY,
                (SnosSite)SITE(PREPARE_BINARY,F(5),F(37),F(23)),CVM_IDENTITY);
    reject_site(&p,map,hints,SNOS_ENTER_BIT_1,(SnosSite)SITE(ENTER_BIT_0,F(15)),CVM_HINT);
    read_only(&p);
    two_keys(&p);
    snos_parent_free(after);
    snos_parent_free(before);
    snos_account_free(accounts[1]);
    snos_account_free(accounts[0]);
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
    commitments(&in,&w);
    snos_input_close(&in);
    free(w.capture);
    free(w.decode);
    puts("Verified empty-block capture reached the typed provider and returned from test Cairo");
}
