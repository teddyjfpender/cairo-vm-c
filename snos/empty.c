#include "empty.h"
#include "host_json.h"
#include "patricia.h"
#include <string.h>

enum { LEAVES = 6, ALL = (1U << LEAVES) - 1U };
typedef struct {
    SnosRead rows[LEAVES];
    unsigned seen;
    int missing;
} Parent;

static int equal(const Felt *a, const Felt *b)
{
    return !memcmp(a->limb, b->limb, sizeof a->limb);
}

static int read_parent(void *context, BfSpace space, const Felt *address,
                       const Felt *key, Felt *value)
{
    Parent *p = context;
    for (size_t i = 0; i < LEAVES; ++i) {
        const SnosRead *r = p->rows + i;
        if (r->space != space || !equal(address, &r->address)) continue;
        if (space == BF_STORAGE ? !key || !equal(key, &r->key) : key != NULL) continue;
        p->seen |= 1U << i;
        *value = r->value;
        return 1;
    }
    p->missing = 1;
    return 0;
}

static int no_class(void *context, const Felt *hash, BfClass *out)
{
    (void)hash;
    (void)out;
    ((Parent *)context)->missing = 1;
    return 0;
}

static int same_read(const SnosRead *a, const SnosRead *b)
{
    return a->space == b->space && equal(&a->address, &b->address) &&
           equal(&a->key, &b->key) && equal(&a->value, &b->value);
}

static const char *check_capture(const SnosInput *s, const Parent *p, const SnosCapture *c)
{
    if (c->count || c->transactions || c->summary.index || c->summary.totals.transactions ||
        c->summary.totals.events || c->summary.totals.steps || c->summary.totals.message_words)
        return "unexpected activity during empty block execution";
    if (p->seen != ALL || c->nraw != 1 || !same_read(c->raw_reads, p->rows) ||
        c->nos != LEAVES) return "empty block read set mismatch";
    unsigned matched = 0;
    for (size_t i = 0; i < c->nos; ++i)
        for (size_t j = 0; j < LEAVES; ++j)
            if (same_read(c->os_reads + i, p->rows + j)) matched |= 1U << j;
    if (matched != ALL) return "wrong or duplicate OS leaf in empty block";
    if (c->nwrites != 1) return "expected exactly one buffered block hash";
    const SnosWrite *w = c->writes;
    const SnosRead *r = p->rows;
    if (w->space != BF_STORAGE || !equal(&w->address, &r->address) ||
        !equal(&w->key, &r->key) || !equal(&w->before, &r->value) ||
        !equal(&w->after, &s->historical_hash) ||
        !equal(&w->compressed_address, &r->address) || !equal(&w->compressed_key, &r->key))
        return "unexpected history write or compressed address";
    const char *err = snos_host_check_receipts(s, c, NULL);
    return err ? err : snos_host_check_diff(s, c);
}

static const char *run_empty(const SnosInput *s, const Felt *counter,
                           void *arena, size_t size, SnosCapture *result)
{
    if (!result) return "missing empty block output";
    *result = (SnosCapture){0};
    if (!s || !s->batch || s->height <= 10 || s->count ||
        !felt_valid(&s->historical_hash) || equal(&s->historical_hash, &(Felt){{0}}))
        return "expected a verified empty mainnet input";
    /* A zero alias counter causes initialization, hence another write. */
    if (!counter || (counter->limb[3] >> 59) ||
        (!(counter->limb[3] | counter->limb[2] | counter->limb[1]) && counter->limb[0] < 128))
        return "invalid alias counter for a single-write block";
    Parent parent = {.rows = {
        {.space = BF_STORAGE, .address = {{1}}, .key = {{s->height - 10}}},
        {.space = BF_STORAGE, .address = {{2}}, .value = *counter},
        {.space = BF_CLASS_HASH, .address = {{1}}},
        {.space = BF_NONCE, .address = {{1}}},
        {.space = BF_CLASS_HASH, .address = {{2}}},
        {.space = BF_NONCE, .address = {{2}}}
    }};

    /* No envelopes, payloads or receipt identities. Detach both header
     * values before recycling the same caller storage for the capture. */
    SnosDecoded decoded;
    const char *err = snos_host_decode(s, arena, size, &decoded, NULL);
    if (err) return err;
    SnosHostRequest request = decoded.request;
    if (request.count || request.inputs || request.expected)
        return "nonempty transaction spans";
    BfBlock block = *request.block;
    Felt old_hash = *request.old_hash;
    request.block = &block;
    request.old_hash = &old_hash;
    request.read = read_parent;
    request.resolve = no_class;
    request.context = &parent;
    request.keep_raw_reads = 1;

    CvmEngine *engine = NULL;
    if (cvm_engine_create(CVM_ABI_VERSION, 0, &engine) != CVM_OK)
        return "cannot initialize empty block VM";
    BfSession *session = bf_session_create(engine);
    if (!session) {
        cvm_engine_destroy(engine);
        return "cannot initialize empty block session";
    }
    SnosCapture staged;
    SnosHostStatus status = snos_host_run(session, &request, arena, size, &staged, NULL);
    bf_session_destroy(session);
    cvm_engine_destroy(engine);
    if (parent.missing) return "empty block needs an unproven key or class";
    if (status == SNOS_HOST_SPACE) return "short empty block capture arena";
    if (status != SNOS_HOST_OK) return "empty block execution failed";
    err = check_capture(s, &parent, &staged);
    if (!err) *result = staged;
    return err;
}

const char *snos_checked_empty(const SnosInput *s, void *arena, size_t size,
                               SnosCapture *result)
{
    return snos_checked_empty_with_table(s,arena,size,result,NULL);
}

const char *snos_checked_empty_with_table(const SnosInput *s, void *arena, size_t size,
                                          SnosCapture *result, const CvmPedersenTable *table)
{
    if (!result) return "missing empty block output";
    *result = (SnosCapture){0};
    const char *err = snos_input_empty_with_table(s,table);
    if (err) return err;
    if (!s->alias_proof ||
        !snos_verify_alias_with_table(s->alias_proof,&s->old_root,&s->parent_hash,
                                      &s->alias_counter,table))
        return "invalid parent alias proof";
    return run_empty(s,&s->alias_counter,arena,size,result);
}
