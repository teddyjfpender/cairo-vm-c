#include "snos.h"
#include "empty.h"
#include "patricia.h"

const char *snos_block(const SnosInput *s, const SnosWorkspace *w,
                       const SnosState *state, const SnosProvider *provider,
                       SnosRun **out, SnosReport *report)
{
    SnosReport local = {0};
    if (!report) report = &local;
    *report = (SnosReport){0};
    if (!out) return "missing output";
    *out = NULL;
    if (!s || !s->batch || !w || !w->decode || !w->capture || w->decode == w->capture)
        return "missing block or workspace";
    if (!provider || !provider->prepare || !provider->finish)
        return "missing OS program and hint provider";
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

    SnosPlan p = {0};
    SnosHints h = {0};
    err = provider->prepare(provider->context,s,&decoded,&captured,&p,&h);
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

int snos_parent_read(void *parent, BfSpace space, const Felt *address,
                     const Felt *key, Felt *value)
{
    const SnosAccount *a = snos_parent_get(parent,address);
    const SnosLeaf *leaf = snos_leaf(a);
    if (!leaf || !value) return 0;
    if (space == BF_STORAGE) return snos_storage(a,key,value);
    if (key || (space != BF_NONCE && space != BF_CLASS_HASH)) return 0;
    *value = space == BF_NONCE ? leaf->nonce : leaf->class_hash;
    return 1;
}
