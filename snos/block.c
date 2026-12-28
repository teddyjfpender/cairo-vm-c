#include "transition.h"
#include <stdlib.h>
#include <string.h>
#include "empty.h"
#include "patricia.h"

const char *snos_prepare(const SnosInput *s, const SnosWorkspace *w,
                         const SnosState *state, SnosPrepared *out, SnosReport *report)
{
    SnosReport local = {0};
    if (!report) report = &local;
    *report = (SnosReport){0};
    if (!out) return "missing output";
    *out = (SnosPrepared){0};
    if (!s || !s->batch || !w || !w->decode || !w->capture || w->decode == w->capture)
        return "missing block or workspace";
    SnosDecoded decoded;
    SnosCapture captured;
    const char *err = snos_host_decode(s,w->decode,w->decode_size,&decoded,&report->tx_index);
    if (err) return err;
    report->decoded_bytes = decoded.bytes;
    if (s->count) {
        if (!state || !state->session || !state->read || !state->resolve ||
            !state->transition || !state->workers)
            return "need parent openings, class resolver and commitment verifier";
        SnosHostRequest *q = &decoded.request;
        q->read = state->read;
        q->resolve = state->resolve;
        q->context = state->context;
        q->workers = state->workers;
        q->keep_raw_reads = state->keep_raw_reads;
        q->keep_witness = state->keep_witness;
        report->host = snos_host_run(state->session,q,w->capture,w->capture_size,
                                     &captured,&report->error);
        if (report->host) {
            report->tx_index = report->error.index;
            return "Blockifier rejected candidate";
        }
        err = snos_host_check_receipts(s,&captured,&report->tx_index);
        if (!err) err = snos_host_check_diff(s,&captured);
        if (!err) err = state->transition(state->context,s,&captured);
    } else {
        err = snos_checked_empty(s,w->capture,w->capture_size,&captured);
    }
    if (err) return err;
    report->capture_bytes = captured.bytes;

    *out = (SnosPrepared){decoded,captured};
    return NULL;
}

const char *snos_block(const SnosInput *s, const SnosWorkspace *w,
                       const SnosState *state, const SnosProvider *provider,
                       SnosRun **out, SnosReport *report)
{
    SnosReport local = {0};
    if (!report) report = &local;
    *report = (SnosReport){0};
    if (!out) return "missing output";
    *out = NULL;
    if (!provider || !provider->prepare || !provider->finish)
        return "missing OS program and hint provider";
    SnosPrepared job;
    const char *err = snos_prepare(s,w,state,&job,report);
    if (err) return err;
    return snos_run_prepared(s,&job,provider,out,report);
}

const char *snos_run_prepared(const SnosInput *s, const SnosPrepared *job,
                              const SnosProvider *provider, SnosRun **out, SnosReport *report)
{
    SnosPlan p = {0};
    SnosHints h = {0};
    const char *err = provider->prepare(provider->context,s,&job->decoded,&job->capture,&p,&h);
    if (err) return err;
    if (!h.seed && !h.step) return "missing OS hints";
    p.expected[0] = s->old_root;
    p.expected[1] = s->new_root;
    p.expected[2] = (Felt){{s->height-1}};
    p.expected[3] = (Felt){{s->height}};
    p.expected[4] = s->parent_hash;
    p.expected[5] = s->block_hash;
    SnosRun *run = NULL;
    report->vm = snos_execute(&p,&h,&run,&report->os);
    if (report->vm) return cvm_error(report->vm);
    err = provider->finish(provider->context,run);
    if (err) snos_free(run);
    else *out = run;
    return err;
}

static int account_read(const SnosAccount *a, BfSpace space, const Felt *key, Felt *value)
{
    const SnosLeaf *leaf = snos_leaf(a);
    if (!leaf || !value) return 0;
    if (space == BF_STORAGE) return snos_storage(a,key,value);
    if (key || (space != BF_NONCE && space != BF_CLASS_HASH)) return 0;
    *value = space == BF_NONCE ? leaf->nonce : leaf->class_hash;
    return 1;
}

int snos_parent_read(void *parent, BfSpace space, const Felt *address,
                     const Felt *key, Felt *value)
{
    return account_read(snos_parent_get(parent,address),space,key,value);
}

/* Index borrowed OS rows by (space, address, key). Hashes only select
 * the initial probe. Every match compares all four limbs of both felts. */
static size_t read_slot(const SnosRead *rows, const uint32_t *slots, size_t mask,
                        BfSpace space, const Felt *address, const Felt *key)
{
    uint64_t h = (uint64_t)space+1;
    for (int i = 0; i < 4; ++i) {
        h = (h ^ address->limb[i]) * UINT64_C(0x9e3779b185ebca87);
        if (space == BF_STORAGE) h = (h ^ key->limb[i]) * UINT64_C(0xc2b2ae3d27d4eb4f);
        h ^= h >> 31;
    }
    size_t slot = h & mask;
    while (slots[slot]) {
        const SnosRead *row = rows + (slots[slot]-1);
        if (row->space == space && !memcmp(&row->address,address,sizeof *address) &&
            !memcmp(&row->key,key,sizeof *key)) break;
        slot = (slot+1) & mask;
    }
    return slot;
}

const char *snos_parent_check_reads(const SnosParent *p, const SnosInput *s,
                                   const SnosCapture *c, SnosClassCheck check_class,
                                   void *context, size_t *failed_row)
{
    if (failed_row) *failed_row = SIZE_MAX;
    if (!snos_parent_matches(p,s)) return "missing or unbound read parent";
    if (!c || !c->os_reads || !c->nos || c->nos > 32000000)
        return "missing or oversized OS read set";
    size_t capacity = 1;
    while (capacity < 2*c->nos) capacity *= 2;
    uint32_t local[64] = {0};
    uint32_t *slots = capacity <= 64 ? local : calloc(capacity,sizeof *slots);
    if (!slots) return "cannot allocate OS read index";
    const SnosRead *rows = c->os_reads;
    const SnosAccount *account = NULL;
    const Felt zero = {{0}};
    const char *err = NULL;
    size_t i;
    for (i = 0; i < c->nos; ++i) {
        const SnosRead *r = rows+i;
        if ((unsigned)r->space > BF_COMPILED_HASH ||
            (r->space != BF_STORAGE && memcmp(&r->key,&zero,sizeof zero))) {
            err = "invalid OS read shape";
            goto done;
        }
        size_t slot = read_slot(rows,slots,capacity-1,r->space,&r->address,&r->key);
        if (slots[slot]) {
            err = "duplicate OS read";
            goto done;
        }
        slots[slot] = (uint32_t)(i+1);
        if (r->space == BF_COMPILED_HASH) {
            if (!check_class || !felt_valid(&r->address) || !felt_valid(&r->value) ||
                check_class(context,s,&r->address,&r->value) != 1) {
                err = "unverified compiled class hash";
                goto done;
            }
            continue;
        }
        Felt value;
        if (!account || memcmp(&snos_leaf(account)->address,&r->address,sizeof(Felt)))
            account = snos_parent_get(p,&r->address);
        const Felt *key = r->space == BF_STORAGE ? &r->key : NULL;
        if (!account_read(account,r->space,key,&value)) {
            err = "missing authenticated OS read";
            goto done;
        }
        if (memcmp(&value,&r->value,sizeof value)) {
            err = "incorrect OS parent value";
            goto done;
        }
    }
    /* bf_state_os_reads adds both metadata leaves even to contracts only
     * touched in reverted calls. Visitor order is not sorted by account. */
    const Felt *last = NULL;
    for (i = 0; i < c->nos; ++i) {
        const SnosRead *r = rows+i;
        if (r->space == BF_COMPILED_HASH || (last && !memcmp(&r->address,last,sizeof *last)))
            continue;
        if (!slots[read_slot(rows,slots,capacity-1,BF_NONCE,&r->address,&zero)] ||
            !slots[read_slot(rows,slots,capacity-1,BF_CLASS_HASH,&r->address,&zero)]) {
            err = "incomplete OS account metadata";
            goto done;
        }
        last = &r->address;
    }
done:
    if (err && failed_row) *failed_row = i;
    if (slots != local) free(slots);
    return err;
}

SnosChange *snos_changes(const SnosCapture *c, int deployments)
{
    if (!c || !c->writes || !c->nwrites || c->nwrites > 262144) return NULL;
    SnosChange *rows = malloc(c->nwrites*sizeof *rows);
    if (!rows) return NULL;
    for (size_t i = 0; i < c->nwrites; ++i) {
        const SnosWrite *r = c->writes+i;
        int kind;
        if (r->space == BF_NONCE) kind = 1;
        else if (r->space == BF_STORAGE) kind = 0;
        else if (deployments && r->space == BF_CLASS_HASH) kind = SNOS_DEPLOY;
        else { free(rows); return NULL; }
        rows[i] = (SnosChange){r->address,r->key,r->before,r->after,kind};
    }
    return rows;
}

const char *snos_parent_check_parallel(const SnosParent *p, const SnosInput *s,
                                       const SnosCapture *c, const CvmPedersenTable *table,
                                       size_t workers)
{
    if (!snos_parent_matches(p,s)) return "missing or unbound parent transition";
    SnosChange *rows = snos_changes(c,0);
    if (!rows) return "invalid or unsupported storage changes";
    const char *err;
    Felt root;
    if (!snos_parent_root_parallel(p,rows,c->nwrites,table,workers,&root))
        err = "cannot derive child root";
    else if (memcmp(&root,&s->new_root,sizeof root)) err = "incorrect child commitment";
    else err = NULL;
    free(rows);
    return err;
}

const char *snos_parent_check_with_table(const SnosParent *p, const SnosInput *s,
                                         const SnosCapture *c, const CvmPedersenTable *table)
{
    return snos_parent_check_parallel(p,s,c,table,1);
}

const char *snos_parent_check(void *context, const SnosInput *s, const SnosCapture *c)
{
    return snos_parent_check_with_table(context,s,c,NULL);
}
