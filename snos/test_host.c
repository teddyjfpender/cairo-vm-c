/* Reuse the serial oracle's independent chronological encoder, as in
 * blockifier/oracle/profile.c. Run from blockifier/ with both CASM fixtures. */
#define main bf_fixture_main
#include "../blockifier/test_parallel.c"
#undef main
#include "host.h"

enum { N = 12, CAP = 1024 * 1024 };
static SnosExpected expected[N];

static void record(void *ctx, size_t index, const BfReceipt *r)
{
    CHECK(index < N);
    expected[index] = (SnosExpected){r->hash, r->bill.fee, r->status};
    receipt(ctx, index, r);
}

static void encode(World *w, const SnosCapture *view, Trace *t)
{
    w->trace = t;
    CHECK(view->count == N && view->nraw && view->nos && view->nwrites);
    for (size_t i = 0; i < view->count; ++i) {
        const SnosExecution *tx = view->transactions + i;
        receipt(w, i, &tx->receipt);
        if (tx->receipt.status == BF_REVERTED) revert(w, i, tx->failure);
        else CHECK(!tx->failure);
    }
    for (size_t i = 0; i < view->nraw; ++i) {
        const SnosRead *v = view->raw_reads + i;
        CHECK(capture(w, v->space, &v->address, v->space == BF_STORAGE ? &v->key : NULL,
                      &v->value, &v->value));
    }
    for (size_t i = 0; i < view->nos; ++i) {
        const SnosRead *v = view->os_reads + i;
        CHECK(reads(w, v->space, &v->address, v->space == BF_STORAGE ? &v->key : NULL,
                    &v->value, &v->value));
    }
    for (size_t i = 0; i < view->nwrites; ++i) {
        const SnosWrite *v = view->writes + i;
        CHECK(diff(w, v->space, &v->address, v->space == BF_STORAGE ? &v->key : NULL,
                   &v->before, &v->after));
    }
    for (size_t i = 0; i < view->nwrites; ++i) {
        const SnosWrite *v = view->writes + i;
        CHECK(compressed(w, v->space, &v->compressed_address,
                         v->space == BF_STORAGE ? &v->compressed_key : NULL,
                         &v->before, &v->after));
    }
}

static void check_empty(const SnosCapture *v)
{
    CHECK(!v->transactions && !v->raw_reads && !v->os_reads && !v->writes);
    CHECK(!v->count && !v->nraw && !v->nos && !v->nwrites && !v->bytes);
}

int main(void)
{
    World w;
    BfInput inputs[N];
    Args args[N];
    BfSummary summary;
    Trace reference = {0}, actual = {0};
    SnosCapture out;
    SnosHostError err;
    void *arena = malloc(CAP);

    setup(&w);
    w.session = bf_session_create(w.engine);
    CHECK(arena && w.session);
    w.trace = &reference;
    w.host.receipt = record;
    prepare(&w, inputs, args, N, SHARED);
    CHECK(bf_session_run_capture(w.session, &w.host, &w.block, &w.old_hash,
          &w.config, inputs, N, 1, NULL, revert, capture, &summary) == BF_INCLUDED);
    CHECK(reference.reverted == 2);
    SnosHostRequest r = {
        .version = "0.14.4", .block = &w.block, .old_hash = &w.old_hash,
        .config = &w.config, .read = parent, .resolve = resolve, .context = &w,
        .inputs = inputs, .expected = expected, .count = N, .workers = 4, .keep_raw_reads = 1
    };
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_OK);
    size_t exact = out.bytes;
    CHECK(exact && exact < CAP);
    CHECK(snos_host_run(w.session, &r, arena, exact - 1, &out, &err) == SNOS_HOST_SPACE);
    CHECK(err.index == N);
    check_empty(&out);
    CHECK(snos_host_run(w.session, &r, arena, 0, &out, NULL) == SNOS_HOST_SPACE);
    check_empty(&out);

    SnosExpected saved = expected[4];
    expected[4].hash.limb[2] ^= 1;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, &err) == SNOS_HOST_RECEIPT);
    CHECK(err.index == 4);
    check_empty(&out);
    expected[4] = saved;
    expected[4].fee.limb[0] ^= 1;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_RECEIPT);
    check_empty(&out);
    expected[4] = saved;
    expected[4].status = BF_INCLUDED;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_RECEIPT);
    check_empty(&out);
    expected[4] = saved;
    w.bad_slot = 155;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, &err) == SNOS_HOST_EXECUTION);
    CHECK(err.execution == BF_LOCAL);
    check_empty(&out);
    w.bad_slot = 0;
    r.version = "0.14.3";
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_VERSION);
    check_empty(&out);
    r.version = "0.14.4";
    r.count = 0;
    r.keep_raw_reads = 0;
    CHECK(snos_host_run(w.session, &r, arena, CAP, &out, NULL) == SNOS_HOST_OK);
    CHECK(!out.transactions && !out.nraw && !out.raw_reads && out.nos && out.nwrites);

    r.count = N;
    r.keep_raw_reads = 1;
    CHECK(snos_host_run(w.session, &r, arena, exact, &out, NULL) == SNOS_HOST_OK);
    /* No transient VM pointers, input references or session lifetime. */
    bf_session_destroy(w.session);
    cvm_class_destroy(w.play);
    cvm_class_destroy(w.account);
    cvm_engine_destroy(w.engine);
    memset(inputs, 0, sizeof inputs);
    memset(args, 0, sizeof args);
    encode(&w, &out, &actual);
    CHECK(!memcmp(&out.summary, &summary, sizeof summary));
    CHECK(reference.len == actual.len && !memcmp(reference.bytes, actual.bytes, actual.len));
    printf("SNOS host matched %zu serial bytes, %zu transactions, %zu reverts, "
           "%zu OS reads, %zu writes, %zu arena bytes\n", actual.len, actual.receipts,
           actual.reverted, out.nos, out.nwrites, out.bytes);
    free(reference.bytes);
    free(actual.bytes);
    free(arena);
    return 0;
}
