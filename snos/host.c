#include "host.h"
#include <stdint.h>
#include <string.h>

typedef struct {
    const SnosHostRequest *request;
    unsigned char *arena;
    size_t capacity, index, compressed;
    SnosHostStatus status;
    SnosCapture view;
    SnosExecution *txs;
    SnosWrite *writes;
    BfWitness *witnesses;
    size_t witness_count;
} Stage;

static int fail(Stage *s, SnosHostStatus status)
{
    if (s->status == SNOS_HOST_OK) s->status = status;
    return 0;
}

static void *take(Stage *s, size_t count, size_t size, size_t alignment)
{
    if (!count || s->status != SNOS_HOST_OK) return NULL;
    size_t used = s->view.bytes;
    size_t pad = (alignment - used % alignment) % alignment;
    if (pad > s->capacity - used || count > (s->capacity - used - pad) / size) {
        fail(s, SNOS_HOST_SPACE);
        return NULL;
    }
    s->view.bytes = used + pad + count * size;
    return s->arena + used + pad;
}

#define TAKE(s, n, type) take(s, n, sizeof(type), _Alignof(type))

static void *copy(Stage *s, const void *src, size_t n, size_t size, size_t alignment)
{
    if (n && !src) {
        fail(s, SNOS_HOST_INVARIANT);
        return NULL;
    }
    void *p = take(s, n, size, alignment);
    if (p) memcpy(p, src, n * size);
    return p;
}

#define COPY(s, src, n, type) copy(s, src, n, sizeof(type), _Alignof(type))

static int same(const Felt *a, const Felt *b)
{
    return !memcmp(a->limb, b->limb, sizeof a->limb);
}

static int read_parent(void *ctx, BfSpace space, const Felt *a, const Felt *k, Felt *v)
{
    const SnosHostRequest *r = ((Stage *)ctx)->request;
    return r->read(r->context, space, a, k, v);
}

static int resolve(void *ctx, const Felt *hash, BfClass *image)
{
    const SnosHostRequest *r = ((Stage *)ctx)->request;
    return r->resolve(r->context, hash, image);
}

/* Receipt callbacks cannot request a stop. Latch the first failure and
 * reject the entire block even if Blockifier reports successful execution. */
static void receipt(void *ctx, size_t index, const BfReceipt *r)
{
    Stage *s = ctx;
    if (s->status != SNOS_HOST_OK) return;
    s->index = index;
    if (index != s->view.count || index >= s->request->count ||
        (r->status != BF_INCLUDED && r->status != BF_REVERTED)) {
        fail(s, SNOS_HOST_INVARIANT);
        return;
    }
    const SnosExpected *want = s->request->expected + index;
    if (want->status != r->status || !same(&want->hash, &r->hash) ||
        !same(&want->fee, &r->bill.fee)) {
        fail(s, SNOS_HOST_RECEIPT);
        return;
    }

    SnosExecution *tx = s->txs + index;
    tx->failure = NULL;
    tx->receipt = *r;
    BfCall *calls = COPY(s, r->calls, r->ncalls, BfCall);
    BfEvent *events = COPY(s, r->events, r->nevents, BfEvent);
    BfMessage *messages = COPY(s, r->messages, r->nmessages, BfMessage);
    tx->receipt.calls = calls;
    tx->receipt.events = events;
    tx->receipt.messages = messages;
    tx->receipt.visited = COPY(s, r->visited, r->nvisited, BfVisited);
    if (s->status != SNOS_HOST_OK) return;

    for (size_t i = 0; i < r->ncalls; ++i) {
        BfCall *c = calls + i;
        if (c->parent != BF_ROOT && c->parent >= i) {
            fail(s, SNOS_HOST_INVARIANT);
            return;
        }
        c->result = COPY(s, c->result, c->count, Felt);
    }
    for (size_t i = 0; i < r->nevents; ++i) {
        BfEvent *e = events + i;
        if (e->call >= r->ncalls) {
            fail(s, SNOS_HOST_INVARIANT);
            return;
        }
        e->keys = COPY(s, e->keys, e->nkeys, Felt);
        e->data = COPY(s, e->data, e->ndata, Felt);
    }
    for (size_t i = 0; i < r->nmessages; ++i) {
        BfMessage *m = messages + i;
        if (m->call >= r->ncalls) {
            fail(s, SNOS_HOST_INVARIANT);
            return;
        }
        m->payload = COPY(s, m->payload, m->count, Felt);
    }
    ++s->view.count;
}

/* Each report is delivered only after the ordered receipt. The VM scratch
 * can be reused as soon as this callback returns. Own every variable span
 * here, including inputs of failed calls. */
static void witness(void *ctx, size_t index, const BfWitness *src)
{
    Stage *s = ctx;
    if (s->status != SNOS_HOST_OK) return;
    if (!src || index != s->witness_count || index >= s->view.count ||
        src->ncalls != s->txs[index].receipt.ncalls) {
        fail(s,SNOS_HOST_INVARIANT);
        return;
    }
    BfWitness *dst = s->witnesses+index;
    *dst = *src;
    BfCalldata *inputs = COPY(s,src->calldata,src->ncalls,BfCalldata);
    dst->calldata = inputs;
    dst->accesses = COPY(s,src->accesses,src->naccesses,CvmAccess);
    if (s->status != SNOS_HOST_OK) return;
    for (size_t k = 0; k < src->ncalls; ++k) {
        inputs[k].args = COPY(s,inputs[k].args,inputs[k].count,Felt);
        if (s->status != SNOS_HOST_OK) return;
    }
    for (size_t k = 0; k < src->naccesses; ++k) {
        const CvmAccess *a = dst->accesses+k;
        if (a->call >= src->ncalls || a->kind > CVM_ACCESS_BLOCK_HASH ||
            (a->apply && (a->undone || (a->kind != CVM_ACCESS_WRITE &&
              a->kind != CVM_ACCESS_DEPLOY && a->kind != CVM_ACCESS_REPLACE)))) {
            fail(s,SNOS_HOST_INVARIANT);
            return;
        }
    }
    ++s->witness_count;
}

static void diagnostic(void *ctx, size_t index, const BfFailure *f)
{
    Stage *s = ctx;
    if (s->status != SNOS_HOST_OK || !f) return;
    if (index >= s->view.count || s->txs[index].receipt.status != BF_REVERTED ||
        s->txs[index].failure || (!f->text && f->length) || f->length == SIZE_MAX) {
        fail(s, SNOS_HOST_INVARIANT);
        return;
    }
    BfFailure *owned = TAKE(s, 1, BfFailure);
    if (!owned) return;
    *owned = *f;
    if (f->detail.field)
        owned->detail.field = COPY(s, f->detail.field, strlen(f->detail.field) + 1, char);
    if (f->text) {
        char *text = TAKE(s, f->length + 1, char);
        if (!text) return;
        memcpy(text, f->text, f->length);
        text[f->length] = '\0';
        owned->text = text;
    }
    s->txs[index].failure = owned;
}

static int leaf(Stage *s, int raw, BfSpace space, const Felt *a, const Felt *k,
                const Felt *before, const Felt *after)
{
    if (s->status != SNOS_HOST_OK) return 0;
    s->index = s->request->count;
    if (s->view.count != s->index || s->view.nwrites || (raw && s->view.nos) ||
        (space == BF_STORAGE) != (k != NULL) || !same(before, after))
        return fail(s, SNOS_HOST_INVARIANT);
    SnosRead *row = TAKE(s, 1, SnosRead);
    if (!row) return 0;
    *row = (SnosRead){space, *a, k ? *k : (Felt){{0}}, *before};
    if (raw) {
        if (!s->view.nraw++) s->view.raw_reads = row;
    } else {
        if (!s->view.nos++) s->view.os_reads = row;
    }
    return 1;
}

static int raw_read(void *ctx, BfSpace space, const Felt *a, const Felt *k,
                    const Felt *before, const Felt *after)
{
    return leaf(ctx, 1, space, a, k, before, after);
}

static int os_read(void *ctx, BfSpace space, const Felt *a, const Felt *k,
                   const Felt *before, const Felt *after)
{
    return leaf(ctx, 0, space, a, k, before, after);
}

static int diff(void *ctx, BfSpace space, const Felt *a, const Felt *k,
                const Felt *before, const Felt *after)
{
    Stage *s = ctx;
    if (s->status != SNOS_HOST_OK) return 0;
    s->index = s->request->count;
    if (s->view.count != s->index || s->compressed ||
        (space == BF_STORAGE) != (k != NULL) || same(before, after))
        return fail(s, SNOS_HOST_INVARIANT);
    SnosWrite *row = TAKE(s, 1, SnosWrite);
    if (!row) return 0;
    if (!s->view.nwrites++) s->writes = row;
    row->space = space;
    row->address = *a;
    row->key = k ? *k : (Felt){{0}};
    row->before = *before;
    row->after = *after;
    return 1;
}

/* bf_state_compressed_diff walks the same journal in the same order,
 * replacing only addresses and keys. Keep values once. */
static int compressed(void *ctx, BfSpace space, const Felt *a, const Felt *k,
                      const Felt *before, const Felt *after)
{
    Stage *s = ctx;
    if (s->compressed >= s->view.nwrites) return fail(s, SNOS_HOST_INVARIANT);
    SnosWrite *row = s->writes + s->compressed++;
    if (row->space != space || (space == BF_STORAGE) != (k != NULL) ||
        !same(&row->before, before) || !same(&row->after, after))
        return fail(s, SNOS_HOST_INVARIANT);
    row->compressed_address = *a;
    row->compressed_key = k ? *k : (Felt){{0}};
    return 1;
}

SnosHostStatus snos_host_run(BfSession *session, const SnosHostRequest *r,
                             void *arena, size_t capacity, SnosCapture *out,
                             SnosHostError *error)
{
    Stage s = {0};
    if (error) *error = (SnosHostError){BF_INVALID, 0};
    if (!out) return SNOS_HOST_INPUT;
    *out = (SnosCapture){0};
    if (!session || !r || !r->block || !r->read || !r->resolve ||
        !r->workers || r->workers > BF_MAX_WORKERS ||
        (r->count && (!r->inputs || !r->expected)) ||
        (r->block->number >= 10) != (r->old_hash != NULL) ||
        !arena || (uintptr_t)arena % _Alignof(max_align_t) || capacity > PTRDIFF_MAX)
        return SNOS_HOST_INPUT;
    if (!r->version || (strcmp(r->version, "0.14.4") &&
        (r->count || strcmp(r->version, "0.14.3")))) return SNOS_HOST_VERSION;

    s.request = r;
    s.arena = arena;
    s.capacity = capacity;
    s.txs = TAKE(&s, r->count, SnosExecution);
    if (r->keep_witness) s.witnesses = TAKE(&s,r->count,BfWitness);
    if (s.status != SNOS_HOST_OK) return s.status;
    BfHost host = {
        .read = read_parent, .resolve = resolve, .receipt = receipt,
        .diff = diff, .compressed = compressed, .os_reads = os_read, .context = &s
    };
    BfStatus status = bf_session_run_witness(session, &host, r->block, r->old_hash,
        r->config, r->inputs, r->count, r->workers, NULL, diagnostic,
        r->keep_raw_reads ? raw_read : NULL, &s.view.summary, r->keep_witness ? witness : NULL);
    if (error) *error = (SnosHostError){status,
        s.status == SNOS_HOST_OK ? s.view.summary.index : s.index};
    if (s.status != SNOS_HOST_OK) return s.status;
    if (status != BF_INCLUDED) return SNOS_HOST_EXECUTION;
    if (s.view.count != r->count || s.view.summary.index != r->count ||
        (r->keep_witness && s.witness_count != r->count) ||
        s.compressed != s.view.nwrites) return SNOS_HOST_INVARIANT;
    s.view.witnesses = s.witnesses;
    s.view.transactions = s.txs;
    s.view.writes = s.writes;
    *out = s.view;
    return SNOS_HOST_OK;
}
