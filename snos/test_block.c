/* Link the public API exactly as a node would and exercise refusal paths. */
#include "snos.h"
#include "access.h"
#include "empty.h"
#include <time.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    SnosRead rows[10];
    size_t count;
} Reads;

static int collect(void *ctx, BfSpace space, const Felt *a, const Felt *key,
                   const Felt *before, const Felt *after)
{
    Reads *r = ctx;
    assert(r->count < 10 && !memcmp(before,after,sizeof *before));
    assert(space != BF_DECLARED);
    r->rows[r->count++] = (SnosRead){space,*a,key ? *key : (Felt){{0}},*before};
    return 1;
}

/* The test registry has one class key, numerically identical to the
 * alias contract address. No contract leaf should invoke this callback. */
static int registry(void *ctx, const SnosInput *input, const Felt *hash, const Felt *compiled)
{
    const Felt key = {{2}}, expected = {{99}};
    assert(ctx == input && !memcmp(hash,&key,sizeof key));
    return !memcmp(compiled,&expected,sizeof expected);
}

static void reverted_reads(const SnosInput *s, SnosParent *p)
{
    const Felt alias = {{2}}, history = {{1}}, zero = {{0}}, old = {{6}}, slot = {{7}};
    const Felt compiled = {{99}}, temp = {{222}};
    Felt value;
    BfState *state = bf_state_create(snos_parent_read,p);
    assert(state);
    assert(bf_state_seed(state,BF_DECLARED,&alias,NULL,&history));
    assert(bf_state_seed(state,BF_COMPILED_HASH,&alias,NULL,&compiled));
    assert(bf_state_get(state,BF_DECLARED,&alias,NULL,&value));
    assert(bf_state_begin(state));
    assert(bf_state_set(state,BF_STORAGE,&alias,&zero,&temp));
    assert(bf_state_get(state,BF_STORAGE,&history,&old,&value) && value.limb[0]==11);
    assert(bf_state_rollback(state));
    assert(bf_state_set(state,BF_STORAGE,&history,&slot,&s->historical_hash));
    assert(bf_state_get(state,BF_STORAGE,&history,&slot,&value) && value.limb[0]==13);
    Reads reads = {0};
    assert(bf_state_os_reads(state,collect,&reads));
    bf_state_destroy(state);
    /* The two reverted touches survived. The later committed write and
     * read of 13 still report the parent value of zero. */
    assert(reads.count == 8);
    size_t class_row = SIZE_MAX, read_only = SIZE_MAX, written = SIZE_MAX;
    for (size_t i = 0; i < reads.count; ++i) {
        const SnosRead *r = reads.rows+i;
        if (r->space == BF_COMPILED_HASH) class_row = i;
        if (r->space == BF_STORAGE && r->address.limb[0] == 2) read_only = i;
        if (r->space == BF_STORAGE && r->key.limb[0] == 7) written = i;
    }
    assert(class_row < reads.count && read_only < reads.count && written < reads.count);
    assert(reads.rows[written].value.limb[0] == 0);
    assert(!memcmp(&reads.rows[read_only].value,&s->alias_counter,sizeof(Felt)));
    SnosCapture c = {.os_reads=reads.rows,.nos=reads.count};
    SnosAccessPlan *plan;
    SnosWrite remove = {.space=BF_STORAGE,.address=alias,.key=zero,.before=s->alias_counter};
    c.writes = &remove;
    c.nwrites = 1;
    assert(!snos_access_plan(&c,&plan));
    assert(plan->count == 2 && plan->nclasses == 1 && plan->nkeys == 3);
    assert(plan->classes[0].limb[0] == 2 && plan->accounts[0].count == 2);
    assert(plan->accounts[0].keys[0].limb[0] == 6 && plan->accounts[0].keys[1].limb[0] == 7);
    assert(plan->accounts[1].ndeleted == 1 && plan->accounts[1].deletions[0].limb[0] == 0);
    snos_access_free(plan);
    remove.key = slot;
    assert(snos_access_plan(&c,&plan) && !plan);
    c.nwrites = 0;
    reads.rows[c.nos++] = reads.rows[written];
    assert(snos_access_plan(&c,&plan) && !plan);
    --c.nos;
    SnosInput copy = *s;
    size_t bad;
    assert(snos_parent_check_reads(p,&copy,&c,NULL,NULL,&bad) && bad == class_row);
    assert(!snos_parent_check_reads(p,&copy,&c,registry,&copy,&bad) && bad == SIZE_MAX);
    reads.rows[read_only].value = temp;
    assert(snos_parent_check_reads(p,&copy,&c,registry,&copy,&bad) && bad == read_only);
    reads.rows[read_only].value = s->alias_counter;
    reads.rows[written].value = s->historical_hash;
    assert(snos_parent_check_reads(p,&copy,&c,registry,&copy,&bad) && bad == written);
    reads.rows[written].value = zero;
    reads.rows[class_row].value.limb[1] = 1;
    assert(snos_parent_check_reads(p,&copy,&c,registry,&copy,&bad) && bad == class_row);
    reads.rows[class_row].space = BF_DECLARED;
    assert(snos_parent_check_reads(p,&copy,&c,registry,&copy,&bad) && bad == class_row);
}

static void audit(const SnosInput *s, const SnosCapture *c)
{
    const Felt history = {{1}}, alias = {{2}}, keys[] = {{{6}},{{7}}}, zero = {{0}};
    SnosAccount *accounts[] = {
        snos_account_open(s->before,&s->old_root,&s->parent_hash,&history,keys,2,NULL),
        snos_account_open(s->alias_proof,&s->old_root,&s->parent_hash,&alias,&zero,1,NULL)
    };
    SnosParent *writes = snos_parent_create(s,accounts,1);
    SnosParent *p = snos_parent_create(s,accounts,2);
    size_t bad = 0;
    assert(writes && p);
    assert(!snos_parent_check(writes,s,c));
    assert(snos_parent_check_reads(writes,s,c,NULL,NULL,&bad));
    assert(bad < c->nos && c->os_reads[bad].address.limb[0]==2);
    assert(!snos_parent_check_reads(p,s,c,NULL,NULL,&bad) && bad == SIZE_MAX);
    assert(!snos_parent_check_reads(p,s,c,NULL,NULL,NULL));
    assert(snos_parent_check_reads(NULL,s,c,NULL,NULL,&bad) && bad == SIZE_MAX);
    SnosInput other = *s;
    ++other.parent_hash.limb[0];
    assert(snos_parent_check_reads(p,&other,c,NULL,NULL,&bad) && bad == SIZE_MAX);
    other = *s;
    ++other.old_root.limb[0];
    assert(snos_parent_check_reads(p,&other,c,NULL,NULL,&bad) && bad == SIZE_MAX);

    SnosRead rows[33];
    memcpy(rows,c->os_reads,6*sizeof *rows);
    SnosCapture changed = {.os_reads=rows,.nos=6};
    size_t nonce = SIZE_MAX, slot = SIZE_MAX;
    for (size_t i = 0; i < 6; ++i) {
        if (rows[i].space == BF_NONCE) nonce = i;
        if (rows[i].space == BF_STORAGE) slot = i;
        ++rows[i].value.limb[3];
        assert(snos_parent_check_reads(p,s,&changed,registry,NULL,&bad) && bad == i);
        rows[i] = c->os_reads[i];
    }
    assert(slot < 6 && nonce < 6);
    ++rows[slot].key.limb[1]; /* Unknown key, even if the value is zero. */
    assert(snos_parent_check_reads(p,s,&changed,NULL,NULL,&bad) && bad == slot);
    rows[slot] = c->os_reads[slot];
    ++rows[nonce].key.limb[1];
    assert(snos_parent_check_reads(p,s,&changed,NULL,NULL,&bad) && bad == nonce);
    rows[nonce] = c->os_reads[nonce];
    for (size_t i = 6; i < 33; ++i) rows[i] = rows[0];
    changed.nos = 33; /* Large-index allocation and duplicate rejection. */
    assert(snos_parent_check_reads(p,s,&changed,NULL,NULL,&bad) && bad == 6);
    rows[nonce] = rows[5];
    changed.nos = 5;
    assert(snos_parent_check_reads(p,s,&changed,NULL,NULL,&bad) && bad < 5);
    assert(!memcmp(&rows[bad].address,&c->os_reads[nonce].address,sizeof(Felt)));
    for (size_t i = 0; i < 6; ++i) rows[i] = c->os_reads[5-i];
    changed.nos = 6;
    assert(!snos_parent_check_reads(p,s,&changed,NULL,NULL,&bad));
    changed.nos = 0;
    assert(snos_parent_check_reads(p,s,&changed,NULL,NULL,&bad) && bad == SIZE_MAX);
    changed.nos = SIZE_MAX;
    assert(snos_parent_check_reads(p,s,&changed,NULL,NULL,&bad) && bad == SIZE_MAX);
    reverted_reads(s,p);
    snos_parent_free(writes);
    snos_parent_free(p);
    snos_account_free(accounts[0]);
    snos_account_free(accounts[1]);
}

static const char *prepare(void *ctx, const SnosInput *s, const SnosDecoded *d,
                           const SnosCapture *c, SnosPlan *p, SnosHints *h)
{
    (void)p; (void)h;
    assert(!s->count && d->request.count == 0);
    assert(c->nos == 6 && c->nwrites == 1);
    assert(!memcmp(&c->writes[0].after,&s->historical_hash,sizeof(Felt)));
    audit(s,c);
    ++*(int *)ctx;
    return "stop before OS";
}

static const char *finish(void *ctx, const SnosRun *r)
{
    (void)ctx; (void)r;
    return "unexpected finish";
}

int main(int argc, char **argv)
{
    SnosInput s = {0};
    SnosReport stats;
    SnosRun *run = NULL;
    int called = 0;
    SnosProvider provider = {&called,prepare,finish};
    SnosWorkspace w = {malloc(4096),malloc(4096),4096,4096};
    assert(w.capture && w.decode);
    assert(snos_block(&s,&w,NULL,&provider,&run,&stats) && !run);
    assert(snos_input_parse(&s,17,NULL,"[]",2));
    assert(snos_block(&s,&w,NULL,NULL,&run,NULL) && !run);
    assert(!called);
    if (argc == 2) {
        FILE *f = fopen(argv[1],"rb");
        char *buf = malloc(1U<<20);
        assert(f && buf);
        size_t n = fread(buf,1,1U<<20,f);
        assert(n > 0 && feof(f) && !ferror(f));
        fclose(f);
        const Felt pin = {{4}};
        assert(!snos_input_parse(&s,17,&pin,buf,n));
        free(buf);
        const char *err = snos_block(&s,&w,NULL,&provider,&run,&stats);
        assert(err && !strcmp(err,"stop before OS") && !run && called == 1);
        assert(stats.decoded_bytes && stats.capture_bytes);
        CvmPedersenTable *table = cvm_pedersen_table_new();
        SnosCapture checked;
        assert(table && !snos_checked_empty_with_table(&s,w.capture,w.capture_size,&checked,table));
        assert(!checked.count && checked.nos == 6 && checked.nwrites == 1);
        assert(!memcmp(&checked.writes->after,&s.historical_hash,sizeof(Felt)));
        assert(checked.bytes == stats.capture_bytes);
        if (getenv("SNOS_BENCH_EMPTY")) {
            enum { ROUNDS = 100 };
            double cpu[2] = {0};
            for (int i = 0; i < ROUNDS; ++i) {
                for (int j = 0; j < 2; ++j) {
                    int fast = (i+j)%2;
                    clock_t start = clock();
                    const char *failure = snos_checked_empty_with_table(&s,w.capture,w.capture_size,
                                                                        &checked,fast ? table : NULL);
                    cpu[fast] += clock() - start;
                    assert(!failure && checked.bytes == stats.capture_bytes);
                }
            }
            double scale = 1e6/(ROUNDS*(double)CLOCKS_PER_SEC);
            printf("rounds=%d capture_us=%.3f capture_table_us=%.3f\n",
                   ROUNDS,cpu[0]*scale,cpu[1]*scale);
        }
        Felt address = {{1}}, keys[] = {{{6}},{{7}}}, value;
        SnosAccount *a = snos_account_open(s.before,&s.old_root,&s.parent_hash,
                                            &address,keys,2,NULL);
        assert(a);
        SnosAccount *both[] = {a,a};
        assert(!snos_parent_create(&s,both,2));
        SnosParent *parent = snos_parent_create(&s,both,1);
        assert(parent);
        for (int i = 0; i < 3; ++i) {
            assert(snos_parent_read(parent,BF_STORAGE,&address,keys,&value) && value.limb[0]==11);
            assert(snos_parent_read(parent,BF_STORAGE,&address,keys+1,&value) && !value.limb[0]);
            assert(snos_parent_read(parent,BF_NONCE,&address,NULL,&value) && !value.limb[0]);
            assert(!snos_parent_read(parent,BF_STORAGE,&address,&address,&value));
            assert(!snos_parent_read(parent,BF_COMPILED_HASH,&address,NULL,&value));
        }
        SnosWrite write = {.address=address,.space=BF_STORAGE,.key=keys[1],.after=s.historical_hash};
        SnosCapture capture = {.writes=&write,.nwrites=1};
        assert(!snos_parent_check(parent,&s,&capture));
        write.after.limb[0] ^= 1;
        assert(snos_parent_check(parent,&s,&capture));
        write.space = BF_DECLARED;
        assert(snos_parent_check(parent,&s,&capture));
        snos_parent_free(parent);
        s.old_root.limb[0] ^= 1;
        assert(!snos_parent_create(&s,both,1));
        s.old_root.limb[0] ^= 1;
        snos_account_free(a);
        s.alias_counter.limb[0] ^= 1;
        assert(snos_checked_empty_with_table(&s,w.capture,w.capture_size,&checked,table));
        assert(!checked.bytes && !checked.nos && !checked.nwrites && !checked.writes);
        cvm_pedersen_table_free(table);
        err = snos_block(&s,&w,NULL,&provider,&run,&stats);
        assert(err && !run && called == 1 && !stats.capture_bytes);
        puts("Verified capture precedes OS callback, malformed opening never reaches it");
    }
    snos_input_close(&s);
    free(w.capture);
    free(w.decode);
    return 0;
}
