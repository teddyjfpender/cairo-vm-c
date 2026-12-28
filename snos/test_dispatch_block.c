/* Exercise the real parser, proofs, Blockifier and provider lifecycle with
 * the synthetic height-17 smoke fixture. This tiny Cairo program asserts
 * the host values and writes a fixed test output. It is not the OS. */
#include "dispatch.h"
#include "transition.h"
#include <json-c/json.h>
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

/* Synthetic class tree with keys 6 and 7. The left leaf is the 0xacdc
 * sequencer vector from test_patricia. The remaining constants were
 * computed independently with the Hades SHA256 round constants and contract
 * roots of the height-17 fixture. */
#define LEFT_LEAF "0x49ed9a06987e7e55770d6c4d7d16b819ad984bf4aed552042847380cc31210d"
#define RIGHT_LEAF "0x2f57789e16766426fe7f33b3ec589957350be6f186a75fe2b3ee0503a421323"
#define BOTTOM "0x771d6bb917b5f89a9b9d409b7d31abc6ecb27c6cf774869de377466f8c3dfd8"
#define ROOT "0x721dd2163c72fca0f09a05c78e9220eda4e5e7b16ae73a240a5976555309b86"
static void class_commitments(const SnosInput *in)
{
    static const char proof[] =
        "{\"classes_proof\":[{\"node_hash\":\"" ROOT "\",\"node\":{\"child\":\"" BOTTOM
        "\",\"length\":250,\"path\":\"0x3\"}},{\"node_hash\":\"" BOTTOM
        "\",\"node\":{\"left\":\"" LEFT_LEAF "\",\"right\":\"" RIGHT_LEAF "\"}}],"
        "\"contracts_proof\":{\"nodes\":[],\"contract_leaves_data\":[]},"
        "\"contracts_storage_proofs\":[],\"global_roots\":{\"block_hash\":\"0x3\","
        "\"contracts_tree_root\":\"0x32dae7226b1f57f315576ad0b9f6c50f58c17c9e9ba01c0e1ba59db2bd81447\","
        "\"classes_tree_root\":\"" ROOT "\"}}";
    const Felt keys[] = {{{6}},{{7}}}, compiled[] = {{{0xacdc}},{{1}}}, one = {{1}};
    Felt root, bottom, left, right;
    CHECK(felt_parse(&root,ROOT) && felt_parse(&bottom,BOTTOM));
    CHECK(felt_parse(&left,LEFT_LEAF) && felt_parse(&right,RIGHT_LEAF));
    SnosPending p = {.input={.height=17,.parent_hash={{3}},.block_hash={{4}},.historical_hash={{13}}}};
    SnosInput *s = &p.input;
    CHECK(felt_parse(&s->old_root,"0x49556af4c36eb4f90f0ae2357f0707669df9b673062c0711029c5edd69f147"));
    CHECK(felt_parse(&s->new_root,"0x1be2df6d9f98599050998e8a6162e41cf096d575a59774cccbded5ec03f3482"));
    struct json_object *classes = json_tokener_parse(proof);
    struct json_object *contracts = json_tokener_parse(json_object_to_json_string(in->before)), *global;
    CHECK(classes && contracts && json_object_object_get_ex(contracts,"global_roots",&global));
    CHECK(!json_object_object_add(global,"classes_tree_root",json_object_new_string(ROOT)));
    SnosClassIndex *index = snos_class_open_index(classes,&s->old_root,&s->parent_hash,keys,compiled,2);
    SnosAccount *account = snos_account_open(contracts,&s->old_root,&s->parent_hash,&one,keys+1,1,NULL);
    CHECK(index && account);
    json_object_put(classes);
    json_object_put(contracts);
    SnosParent *before = snos_parent_create(s,&account,1);
    SnosChange change = {.address=one,.key={{7}},.after={{13}}};
    SnosParent *after = snos_parent_advance(before,s,&change,1,NULL,1);
    CHECK(before && after);
    p.before = before;
    p.after = after;
    p.classes = index;
    BfBlock block = {.number=17};
    p.job.decoded.request = (SnosHostRequest){.version="0.14.4",.block=&block,.old_hash=&s->historical_hash};

    /* Each traversal uses two six-cell sponge instances. Cairo supplies
     * c_in = 2 and checks the binary result against the edge bottom. */
#define ROW(i,x) {{0x480680017fff8000UL}}, x, {{0x4002800080007fffUL + ((unsigned long)(i)<<32)}}
#define SPONGE(i) {{0x400280007ffa7fffUL + ((unsigned long)(i)<<32)}}
#define EDGE_FIELD(src,f) {{0x4802800080008000UL + ((unsigned long)(f)<<32) + ((src)<<16)}}
#define CHECK_HASH(src,i) \
    EDGE_FIELD(src,2), SPONGE(i), EDGE_FIELD(src,1), SPONGE(i+1), \
    {{0x480680017fff8000UL}}, {{2}}, SPONGE(i+2), SPONGE(i+8), \
    EDGE_FIELD(src,2), SPONGE(i+9)
    Felt prefix[] = {
        {{0x040780017fff7fffUL}}, {{32}},
        ROW(0,keys[0]), ROW(1,left), ROW(2,left),
        ROW(3,keys[1]), ROW(4,right), ROW(5,right),
        {{0x482680017ffa8000UL}}, {{6}}, {{0x482680017ffa8000UL}}, {{12}},
        {{0x482680017ffa8000UL}}, {{18}}, CHECK_HASH(8,0), CHECK_HASH(16,12)
    };
#undef ROW
#undef CHECK_HASH
#undef EDGE_FIELD
#undef SPONGE
#define CLASS_WALK(dst,root_ref,edge_ptr,bin_ptr) \
    {26,SNOS_ENTER_NODE,{{0}}}, {26,SNOS_LOAD_EDGE,{F(root_ref),F(edge_ptr),F(dst)}}, \
    {26,SNOS_DESCEND,{I(251),I(0),F(dst+1)}}, {26,SNOS_SPLIT_DESCEND,{F(dst+2),F(dst+3)}}, \
    {26,SNOS_ENTER_DESCEND,{F(dst+2),F(dst+3)}}, \
    {26,SNOS_PREPARE_BINARY,{P(dst,2),F(bin_ptr),F(dst+4)}}, \
    {26,SNOS_ENTER_LEFT,{{0}}}, {26,SNOS_EXIT_SCOPE,{{0}}}, \
    {26,SNOS_ENTER_RIGHT,{{0}}}, {26,SNOS_EXIT_SCOPE,{{0}}}, \
    {26,SNOS_EXIT_SCOPE,{{0}}}, {26,SNOS_EXIT_SCOPE,{{0}}}
    SnosSite hints[] = {
        {0,SNOS_ADD_SEGMENT,{{0}}}, {0,SNOS_BLOCK_INFO,{F(6)}}, {0,SNOS_CLASS_ROOTS,{F(1),F(2)}},
        {26,SNOS_BUILD_DESCENT_MAP,{F(0),I(2),I(251),F(1),F(2)}},
        CLASS_WALK(8,1,-6,38), CLASS_WALK(16,2,39,40),
        {N(prefix)+48-10,SNOS_CHECK_BLOCK_HASH,{P(-13,5)}}
    };
#undef CLASS_WALK
    Felt program[N(prefix)+N(code)-10+1];
    memcpy(program,prefix,sizeof prefix);
    size_t ret = N(code)-5, stop = N(prefix)+ret-10;
    memcpy(program+N(prefix),code+10,(ret-10)*sizeof *code);
    program[N(prefix)+1] = s->old_root;
    program[N(prefix)+4] = s->new_root;
    program[stop] = (Felt){{0x482680017ffa8000UL}};
    program[stop+1] = (Felt){{24}};
    memcpy(program+stop+2,code+ret+1,(N(code)-ret-1)*sizeof *code);
    size_t cap[] = {N(program),128,13,[9]=24,[15]=4,6,3,3,3};
    SnosMap map = {.plan={.code=program,.words=N(program),.capacity=cap,.segments=N(cap),
                          .max_steps=100},.sites=hints,.count=N(hints),.scope_limit=4,
                   .squash_limit=2,.hint_limit=N(hints)};
    SnosDispatch *d;
    CHECK(!snos_dispatch_new(&map,&d));
    SnosProvider provider = snos_dispatch_provider(d);
    SnosReport report = {0};
    SnosRun *r = NULL;
    CHECK(!snos_dispatch_bind_pending(d,&p));
    const char *why = snos_run_prepared(s,&p.job,&provider,&r,&report);
    if (why) fprintf(stderr,"%s at site %zu, pc %lu\n",why,snos_dispatch_progress(d).site,
                     report.os.registers.pc.off);
    CHECK(!why && r);
    felt_at(r,1,14,root); felt_at(r,1,15,root);
    Felt digest, length = {{250}};
    felt_sub(&digest,&root,&length);
    for (int i = 0; i < 2; ++i) {
        unsigned long base = 12*i;
        felt_at(r,18+i,0,length); felt_at(r,18+i,1,(Felt){{3}}); felt_at(r,18+i,2,bottom);
        felt_at(r,9,base,bottom); felt_at(r,9,base+1,(Felt){{3}});
        felt_at(r,9,base+2,(Felt){{2}}); felt_at(r,9,base+3,digest);
        felt_at(r,9,base+6,left); felt_at(r,9,base+7,right);
        felt_at(r,9,base+8,(Felt){{2}}); felt_at(r,9,base+9,bottom);
    }
    snos_free(r);
    r = NULL;
    ++program[6].limb[0]; /* cannot change class commitments */
    CHECK(!snos_dispatch_bind_pending(d,&p));
    CHECK(snos_run_prepared(s,&p.job,&provider,&r,&report) && !r && report.vm == CVM_IDENTITY);
    ++program[9].limb[0]; /* incorrect but equal old and new values */
    CHECK(!snos_dispatch_bind_pending(d,&p));
    CHECK(snos_run_prepared(s,&p.job,&provider,&r,&report) && !r && report.vm == CVM_IDENTITY);
    --program[6].limb[0]; --program[9].limb[0];
    ++program[31].limb[0]; /* wrong c_in changes the derived binary hash */
    CHECK(!snos_dispatch_bind_pending(d,&p));
    CHECK(snos_run_prepared(s,&p.job,&provider,&r,&report) && !r && report.vm == CVM_ASSERT);
    CHECK(report.os.registers.pc.off == 35);
    --program[31].limb[0];
    ++program[21].limb[0]; /* misaligned binary hash pointer */
    CHECK(!snos_dispatch_bind_pending(d,&p));
    CHECK(snos_run_prepared(s,&p.job,&provider,&r,&report) && !r && report.vm == CVM_ADDRESS);
    --program[21].limb[0];
    /* The very same contract tree under a different class commitment. */
    SnosAccount *other = snos_account_open(in->before,&in->old_root,&in->parent_hash,&one,keys+1,1,NULL);
    SnosParent *other_before = snos_parent_create(in,&other,1);
    SnosParent *other_after = snos_parent_advance(other_before,in,&change,1,NULL,1);
    CHECK(other && other_before && other_after);
    SnosPending mismatch = {.input=*in,.before=other_before,.after=other_after,.classes=index};
    CHECK(snos_dispatch_bind_pending(d,&mismatch) == CVM_IDENTITY);
    snos_parent_free(other_after);
    snos_parent_free(other_before);
    snos_account_free(other);
    snos_dispatch_free(d);
    reject_site(&p,map,hints,SNOS_LOAD_EDGE,(SnosSite)SITE(LOAD_EDGE,F(1),F(-12),F(8)),CVM_ADDRESS);
    reject_site(&p,map,hints,SNOS_PREPARE_BINARY,
                (SnosSite)SITE(PREPARE_BINARY,F(1),F(38),F(12)),CVM_IDENTITY);
    p.classes = NULL;
    reject_site(&p,map,hints,SNOS_LOAD_EDGE,(SnosSite)SITE(LOAD_EDGE,F(1),F(-6),F(8)),CVM_MISSING);
    snos_parent_free(after);
    snos_parent_free(before);
    snos_account_free(account);
    snos_class_index_free(index);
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
    class_commitments(&in);
    snos_input_close(&in);
    free(w.capture);
    free(w.decode);
    puts("Verified empty-block capture reached the typed provider and returned from test Cairo");
}
